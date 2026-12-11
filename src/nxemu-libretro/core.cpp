// SPDX-License-Identifier: GPL-3.0-or-later
// NxEmu in-process libretro frontend. GPU emulation remains Vulkan; the
// post-processed frame is delivered through libretro's portable XRGB8888 API.
#include "api/libretro.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <common/json.h>
#include <nxemu-core/app_init.h>
#include <nxemu-core/notification.h>
#include <nxemu-core/modules/system_modules.h>
#include <nxemu-core/settings/settings.h>
#include <nxemu-core/settings/identifiers.h>
#include <nxemu-core/settings/core_settings.h>
#include <nxemu-core/settings/accuracy_settings.h>
#include <nxemu-module-spec/frontend_bridge.h>
#include <nxemu-module-spec/input.h>
#include <nxemu-module-spec/operating_system.h>
#include <nxemu-module-spec/system_loader.h>
#include <nxemu-module-spec/video.h>
#include <yuzu_common/fs/filesystem_interfaces.h>
#include <yuzu_common/logging/backend.h>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
retro_environment_t environment{};
retro_video_refresh_t video_refresh{};
retro_audio_sample_t sample_callback{};
retro_audio_sample_batch_t batch_callback{};
retro_input_poll_t input_poll{};
retro_input_state_t input_state{};
retro_log_printf_t retro_log{};
retro_rumble_interface rumble_interface{};
std::mutex rumble_mutex;
std::array<std::array<uint16_t,2>,8> rumble_values{};
std::array<std::array<uint16_t,2>,8> sent_rumble{};
struct OptionSpec { const char *key, *label, *category, *id, *section, *path, *kind, *values; };
#include "generated_options.h"
std::deque<std::string> strings;
std::vector<retro_core_option_v2_definition> definitions;
std::vector<retro_variable> old_definitions;
retro_core_option_v2_category categories[] = {
    {"video", "Graphics", "NxEmu GPU emulation and post-processing."},
    {"cpu", "CPU", "CPU accuracy and dynamic recompiler."},
    {"system", "System", "Console configuration."},
    {"audio", "Audio", "Emulated audio. Playback is owned by RetroArch."},
    {"controller", "Controllers", "RetroPad input is mapped to Switch controllers."},
    {"loader", "Content", "Loader and content configuration."},
    {"advanced", "Advanced", "Advanced emulator settings; may require compatible content."},
    {nullptr, nullptr, nullptr}
};
const char* Keep(std::string value) { strings.push_back(std::move(value)); return strings.back().c_str(); }
std::vector<std::string> Split(const std::string& text, char delimiter) {
    std::vector<std::string> out; size_t begin = 0;
    while (begin <= text.size()) {
        const auto end = text.find(delimiter, begin);
        out.push_back(text.substr(begin, end == std::string::npos ? end : end - begin));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    return out;
}
void RegisterOptions() {
    if (!environment) return;
    if (definitions.empty()) {
        const auto add = [](const char* key, const char* label, const char* category,
                            const char* choices, const char* initial, const char* info) {
            retro_core_option_v2_definition def{};
            def.key = key; def.desc = label; def.info = info; def.category_key = category;
            def.default_value = initial;
            size_t i = 0;
            for (const auto& item : Split(choices, '|')) {
                if (i >= RETRO_NUM_CORE_OPTION_VALUES_MAX - 1) break;
                def.values[i].value = Keep(item);
                def.values[i].label = item == "config" ? "Configuration file / emulator default" : nullptr;
                ++i;
            }
            definitions.push_back(def);
            std::string old = std::string(label) + "; " + initial;
            for (const auto& item : Split(choices, '|')) if (item != initial) old += "|" + item;
            old_definitions.push_back({key, Keep(old)});
        };
        add("nxemu_output_size", "Frontend output resolution", "video", "1280x720|640x360|960x540|1920x1080", "1280x720",
            "Size of the final post-processed frame sent to RetroArch. Game GPU resolution is configured separately. Restart content to apply.");
        add("nxemu_ports", "Connected Switch controllers", "controller", "1|2|3|4|5|6|7|8", "1", "RetroPad ports connected to the emulated console. Restart content to apply.");
        add("nxemu_deadzone", "Analog deadzone (%)", "controller", "0|5|10|15|20|25|30", "10", "Applied to both sticks of every RetroPad.");
        for (const auto& item : generated_options) {
            const std::string choices = std::string("config|") + item.values;
            add(item.key, item.label, item.category, choices.c_str(), "config",
                Keep(std::string("NxEmu: ") + item.path + ". Configuration file retains the existing value. Restart content to apply; volume/mute may update immediately."));
        }
        definitions.push_back({}); old_definitions.push_back({});
    }
    unsigned version = 0;
    if (environment(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &version) && version >= 2) {
        retro_core_options_v2 options{categories, definitions.data()};
        environment(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options);
    } else environment(RETRO_ENVIRONMENT_SET_VARIABLES, old_definitions.data());
}
std::string Variable(const char* key, const char* fallback = "config") {
    retro_variable variable{key, nullptr};
    return environment && environment(RETRO_ENVIRONMENT_GET_VARIABLE, &variable) && variable.value
        ? variable.value : fallback;
}
std::string Utf8(const fs::path& path) {
    const auto text = path.u8string(); return {reinterpret_cast<const char*>(text.data()), text.size()};
}
fs::path Path(const char* value) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(value))); }
void Log(const std::string& text, retro_log_level level = RETRO_LOG_INFO) {
    if (retro_log) retro_log(level, "[NxEmu] %s\n", text.c_str());
}
struct Notify final : INotification {
    std::atomic<bool> failed{};
    void DisplayError(const char* message, const char* title) const override { Log(std::string(title) + ": " + message, RETRO_LOG_ERROR); }
    NotificationResponse Query(const char* message, const char*) const override { Log(message); return NotificationResponse::No; }
    void BreakPoint(const char* file, uint32_t line) override {
        Log(std::string("Emulator assertion: ") + file + ":" + std::to_string(line), RETRO_LOG_WARN);
    }
} notify;
struct Window final : IRenderWindow {
    HWND handle{};
    void* RenderSurface() const override { return handle; }
    void* DisplayConnection() const override { return nullptr; }
    RenderWindowSystem WindowSystem() const override { return RenderWindowSystem::Windows; }
    float PixelRatio() const override { return 1.f; }
    void OnFramePresented(void*, uint32_t) override {}
} window;
struct Frame {
    std::vector<uint32_t> pixels;
    uint32_t width{}, height{};
    uint64_t serial{};
};
std::mutex frame_mutex;
std::condition_variable frame_ready;
Frame latest, presented;
std::unique_ptr<SystemModules> modules;
HMODULE video_module{}, os_module{}, input_module{};
using SetVideo = void (CALL *)(NxEmuFrontendFrame, void*);
using SetAudio = void (CALL *)(bool);
using ReadAudio = size_t (CALL *)(int16_t*, size_t);
using SetRumble = void (CALL *)(NxEmuFrontendRumble,void*);
using SetPointer = void (CALL *)(float,float,bool);
SetVideo set_video{};
SetAudio set_audio{};
ReadAudio read_audio{};
SetRumble set_rumble{};
SetPointer set_pointer{};
void CALL ReceiveRumble(void*,uint32_t port,float low,float high) {
    if(port>=rumble_values.size()) return;
    std::scoped_lock lock{rumble_mutex};
    rumble_values[port]={static_cast<uint16_t>(std::clamp(low,0.f,1.f)*65535.f),
        static_cast<uint16_t>(std::clamp(high,0.f,1.f)*65535.f)};
}
std::array<unsigned, 8> devices{RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD,
    RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD, RETRO_DEVICE_JOYPAD};
std::jthread pause_watchdog;
std::mutex state_mutex;
std::atomic<bool> loaded{};
std::atomic<int64_t> heartbeat{};
std::string loaded_path;
fs::path core_directory, user_directory, save_directory, modules_directory;
HMODULE self_module{};
fs::path ModulePath(const char* directory,const char* name) {
#ifdef _DEBUG
    return modules_directory / directory / (std::string(name)+"_d.dll");
#else
    return modules_directory / directory / (std::string(name)+".dll");
#endif
}
bool EmbeddedResource(unsigned id, const char*& data, size_t& size) {
    const HRSRC found = FindResourceW(self_module, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10)); // RT_RCDATA
    const HGLOBAL loaded_resource = found ? LoadResource(self_module, found) : nullptr;
    data = loaded_resource ? static_cast<const char*>(LockResource(loaded_resource)) : nullptr;
    size = data ? SizeofResource(self_module, found) : 0;
    return data != nullptr;
}
// The module bundle is embedded in this DLL (resource 1 is the manifest: the bundle id, then
// "<resource id>\t<relative path>" per file). It is unpacked once into <system>/nxemu/modules/<id>,
// the libretro location for core data. Without an embedded bundle the loose tree beside the core is used.
fs::path PrepareModules(const fs::path& system_directory) {
    const char* manifest_data{}; size_t manifest_size{};
    if (!EmbeddedResource(1, manifest_data, manifest_size)) return core_directory / "nxemu-modules";
    auto lines = Split(std::string(manifest_data, manifest_size), '\n');
    for (auto& line : lines) while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (lines.empty() || lines[0].empty()) throw std::runtime_error("The embedded NxEmu module bundle has no manifest.");
    const fs::path root = system_directory / "modules", target = root / lines[0];
    std::error_code error;
    if (!fs::exists(target / ".complete", error)) {
        fs::create_directories(root);
        const fs::path temp = root / (".tmp-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        fs::remove_all(temp, error);
        for (size_t i = 1; i < lines.size(); ++i) {
            const auto tab = lines[i].find('\t');
            if (tab == std::string::npos) continue;
            const char* data{}; size_t size{};
            if (!EmbeddedResource(static_cast<unsigned>(std::stoul(lines[i].substr(0, tab))), data, size))
                throw std::runtime_error("Missing embedded module resource: " + lines[i]);
            const fs::path file = temp / Path(lines[i].c_str() + tab + 1);
            fs::create_directories(file.parent_path());
            std::ofstream out(file, std::ios::binary);
            out.write(data, static_cast<std::streamsize>(size));
            out.close();
            if (!out) { fs::remove_all(temp, error); throw std::runtime_error("Cannot write " + Utf8(file)); }
        }
        std::ofstream(temp / ".complete") << lines[0];
        fs::rename(temp, target, error);
        if (error) {
            const std::string reason = error.message();
            // Another instance may have finished the same bundle first.
            const bool finished = fs::exists(target / ".complete", error);
            fs::remove_all(temp, error);
            if (!finished) throw std::runtime_error("Cannot install the NxEmu module bundle in " + Utf8(root) + ": " + reason);
        } else Log("Unpacked the NxEmu module bundle to " + Utf8(target));
        // Drop bundles of earlier builds; locked files of a running instance are left alone.
        for (const auto& entry : fs::directory_iterator(root, error)) {
            const auto name = entry.path().filename().u8string();
            if (!name.empty() && name[0] != u8'.' && entry.path().filename() != lines[0]) fs::remove_all(entry.path(), error);
        }
    }
    return target;
}
std::vector<HMODULE> dependencies;
std::string previous_keys;
bool installed_keys_override{};
bool initialized{};
unsigned output_width = 1280, output_height = 720, connected_ports = 1;
int64_t Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(); }

void CALL ReceiveFrame(void*, const uint8_t* data, uint32_t width, uint32_t height, uint32_t pitch, bool bgra) {
    if (!data || !width || !height || width > 3840 || height > 2160) return;
    std::scoped_lock lock{frame_mutex};
    latest.pixels.resize(static_cast<size_t>(width) * height);
    for (uint32_t y = 0; y < height; ++y) {
        const auto* row = data + static_cast<size_t>(y) * pitch;
        auto* dst = latest.pixels.data() + static_cast<size_t>(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
            const auto* p = row + x * 4;
            dst[x] = bgra ? (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | p[0]
                          : (uint32_t(p[0]) << 16) | (uint32_t(p[1]) << 8) | p[2];
        }
    }
    latest.width = width; latest.height = height; ++latest.serial; frame_ready.notify_one();
}
void ApplyOptions() {
    auto& store = SettingsStore::GetInstance();
    store.SetDebugSettingsEnabled(true);
    for (const auto& item : generated_options) {
        const auto choice = Variable(item.key);
        if (choice == "config") continue;
        try {
            JsonValue value;
            if (!std::strcmp(item.kind, "bool")) value = choice == "true";
            else if (!std::strcmp(item.kind, "int")) value = static_cast<int64_t>(std::stoll(choice));
            else if (!std::strcmp(item.kind, "float")) value = std::stod(choice);
            else value = choice;
            std::string native_path = item.path;
            std::replace(native_path.begin(),native_path.end(),'/','\\');
            store.SetCliOverride(item.section, native_path.c_str(), value);
            // Core-option GPU indices use the corrected shared device order.
            if (!std::strcmp(item.path, "video/vulkan_device")) store.SetCliOverride(item.section,"video\\vulkan_device_order",1);
            if (!std::strcmp(item.section, "Core")) {
                const auto languages = Split(item.values, '|');
                const auto found = std::find(languages.begin(), languages.end(), choice);
                if (found != languages.end()) store.SetInt(item.id, static_cast<int>(found - languages.begin()));
            } else if (!std::strcmp(item.section, "accuracy")) {
                if (!std::strcmp(item.kind, "bool")) store.SetInt(item.id, choice == "true" ? 1 : 0);
                else if (!std::strcmp(item.kind, "int")) store.SetInt(item.id, std::stoi(choice));
                else {
                    // Native GPU preset indices: Normal, High, Extreme, Automatic, Custom.
                    const auto presets = Split("Normal|High|Extreme|Automatic|Custom", '|');
                    const auto found = std::find(presets.begin(), presets.end(), choice);
                    if (found != presets.end()) store.SetInt(item.id, static_cast<int>(found-presets.begin()));
                }
            }
        } catch (...) { Log(std::string("Invalid option: ") + item.key, RETRO_LOG_WARN); }
    }
    const auto size = Split(Variable("nxemu_output_size", "1280x720"), 'x');
    if (size.size() == 2) { output_width = std::stoul(size[0]); output_height = std::stoul(size[1]); }
    connected_ports = std::clamp(static_cast<unsigned>(std::stoul(Variable("nxemu_ports", "1"))), 1U, 8U);
    JsonValue input = store.GetSettings("nxemu-input");
    for (unsigned p = 0; p < 8; ++p) {
        auto& player = input["controller"]["player_" + std::to_string(p)];
        player["Connected"] = p < connected_ports;
        if (player["ControllerType"].isNull()) player["ControllerType"] = "ProController";
    }
    store.SetSettings("nxemu-input", input);
}
void Input() {
    if (input_poll) input_poll();
    if (!input_state || !modules) return;
    auto& host = modules->Modules().Input().Host();
    constexpr std::array<unsigned, 16> map{
        RETRO_DEVICE_ID_JOYPAD_A, RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_X, RETRO_DEVICE_ID_JOYPAD_Y,
        RETRO_DEVICE_ID_JOYPAD_L3, RETRO_DEVICE_ID_JOYPAD_R3, RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
        RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2, RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT,
        RETRO_DEVICE_ID_JOYPAD_LEFT, RETRO_DEVICE_ID_JOYPAD_UP, RETRO_DEVICE_ID_JOYPAD_RIGHT, RETRO_DEVICE_ID_JOYPAD_DOWN};
    const float deadzone = std::stof(Variable("nxemu_deadzone", "10")) / 100.f;
    for (unsigned p = 0; p < 8; ++p) {
        const bool active = p < connected_ports && devices[p] != RETRO_DEVICE_NONE;
        for (unsigned b = 0; b < map.size(); ++b)
            host.SetVirtualButtonState(p, b, active && input_state(p, RETRO_DEVICE_JOYPAD, 0, map[b]) != 0);
        for (unsigned s = 0; s < 2; ++s) {
            float x = active ? input_state(p, RETRO_DEVICE_ANALOG, s, RETRO_DEVICE_ID_ANALOG_X) / 32768.f : 0.f;
            float y = active ? -input_state(p, RETRO_DEVICE_ANALOG, s, RETRO_DEVICE_ID_ANALOG_Y) / 32768.f : 0.f;
            const float length = std::sqrt(x*x + y*y);
            if (length <= deadzone) x = y = 0;
            else { const float scale = std::min(1.f, (length-deadzone)/(1.f-deadzone))/length; x *= scale; y *= scale; }
            host.SetVirtualAnalogState(p, s, x, y);
        }
    }
    if(set_pointer) {
        const float x=(static_cast<float>(input_state(0,RETRO_DEVICE_POINTER,0,RETRO_DEVICE_ID_POINTER_X))+32768.f)/65535.f;
        const float y=(static_cast<float>(input_state(0,RETRO_DEVICE_POINTER,0,RETRO_DEVICE_ID_POINTER_Y))+32768.f)/65535.f;
        set_pointer(x,y,input_state(0,RETRO_DEVICE_POINTER,0,RETRO_DEVICE_ID_POINTER_PRESSED)!=0);
    }
}
void RETRO_CALLCONV Keyboard(bool down,unsigned key,uint32_t,uint16_t modifiers) {
    if(!loaded || !modules) return;
    int index=0;
    if(key>=RETROK_a && key<=RETROK_z) index=4+key-RETROK_a;
    else if(key>=RETROK_1 && key<=RETROK_9) index=30+key-RETROK_1;
    else if(key>=RETROK_F1 && key<=RETROK_F12) index=58+key-RETROK_F1;
    else switch(key) {
    case RETROK_0:index=39;break; case RETROK_RETURN:index=40;break; case RETROK_ESCAPE:index=41;break;
    case RETROK_BACKSPACE:index=42;break; case RETROK_TAB:index=43;break; case RETROK_SPACE:index=44;break;
    case RETROK_MINUS:index=45;break; case RETROK_EQUALS:index=46;break;
    case RETROK_LEFTBRACKET:index=47;break; case RETROK_RIGHTBRACKET:index=48;break; case RETROK_BACKSLASH:index=49;break;
    case RETROK_SEMICOLON:index=51;break; case RETROK_QUOTE:index=52;break; case RETROK_BACKQUOTE:index=53;break;
    case RETROK_COMMA:index=54;break; case RETROK_PERIOD:index=55;break; case RETROK_SLASH:index=56;break;
    case RETROK_RIGHT:index=79;break; case RETROK_LEFT:index=80;break; case RETROK_DOWN:index=81;break; case RETROK_UP:index=82;break;
    case RETROK_LCTRL:index=224;break; case RETROK_LSHIFT:index=225;break; case RETROK_LALT:index=226;break;
    case RETROK_RCTRL:index=228;break; case RETROK_RSHIFT:index=229;break; case RETROK_RALT:index=230;break;
    default: break;
    }
    const int mods=((modifiers&RETROKMOD_CTRL)?1:0)|((modifiers&RETROKMOD_SHIFT)?2:0)|
        ((modifiers&RETROKMOD_ALT)?4:0)|((modifiers&RETROKMOD_META)?8:0);
    if(down) modules->Modules().Input().Host().KeyboardKeyPress(mods,index,0);
    else modules->Modules().Input().Host().KeyboardKeyRelease(mods,index,0);
}
// Multi-program packages (e.g. Deathsmiles I-II) ask the console to start another program of the
// same file. The guest threads only queue the request; retro_run relaunches on the frontend thread.
using UserChannel = std::vector<std::vector<uint8_t>>;
struct LaunchRequest {
    int32_t program_index{0}, previous_program_index{-1};
    ApplicationLaunchType launch_type{ApplicationLaunchType::FrontendInitiated};
    UserChannel user_channel;
};
struct ProgramEvent { bool execute{}; uint32_t index{}; UserChannel user_channel; };
std::mutex program_mutex;
std::deque<ProgramEvent> program_events;
std::atomic<bool> closing{};
int32_t current_program_index{0}, previous_program_index{-1};
void CALL CollectUserChannel(const uint8_t* data, uint32_t size, void* user) {
    auto& channel = *static_cast<UserChannel*>(user);
    if (data && size) channel.emplace_back(data, data + size); else channel.emplace_back();
}
void CALL ExecuteProgramRequested(uint32_t index, void*) {
    if (closing || !modules) return;
    ProgramEvent event{true, index, {}};
    modules->Modules().OperatingSystem().ExportUserChannel(CollectUserChannel, &event.user_channel);
    std::scoped_lock lock{program_mutex}; program_events.push_back(std::move(event));
}
void CALL ExitRequested(void*) {
    if (closing) return;
    std::scoped_lock lock{program_mutex}; program_events.push_back({});
}
void ReleaseGame() {
    closing = true;
    loaded = false;
    pause_watchdog.request_stop();
    if (pause_watchdog.joinable()) pause_watchdog.join();
    if (modules) {
        modules->Modules().OperatingSystem().SetEmulationPaused(false);
        if (set_video) set_video(nullptr, nullptr);
        if (set_rumble) set_rumble(nullptr,nullptr);
        // Draining teardown is required: callbacks cannot outlive a libretro DLL.
        modules->Modules().StopEmulation(true);
        modules->FlushSettings();
        modules->ShutDown(); modules.reset();
    }
    if (set_audio) set_audio(false);
    if (video_module) FreeLibrary(video_module);
    if (os_module) FreeLibrary(os_module);
    if (input_module) FreeLibrary(input_module);
    video_module = os_module = input_module = nullptr; set_video = nullptr; set_audio = nullptr; read_audio = nullptr; set_rumble=nullptr; set_pointer=nullptr;
    if(rumble_interface.set_rumble_state) for(unsigned p=0;p<8;++p) for(unsigned e=0;e<2;++e)
        rumble_interface.set_rumble_state(p,static_cast<retro_rumble_effect>(e),0);
    { std::scoped_lock lock{rumble_mutex}; rumble_values={}; sent_rumble={}; }
    if (window.handle) DestroyWindow(window.handle);
    window.handle = nullptr;
    { std::scoped_lock lock{frame_mutex}; latest = {}; presented = {}; }
    if (initialized) { SettingsStore::GetInstance().Save(); AppCleanup(); initialized = false; }
    for (auto it = dependencies.rbegin(); it != dependencies.rend(); ++it) FreeLibrary(*it);
    dependencies.clear();
    if (installed_keys_override) { _putenv_s("NXEMU_KEYS_DIR", previous_keys.c_str()); installed_keys_override = false; }
}
bool Launch(std::string path, LaunchRequest request) {
    if (path.empty()) return false;
    ReleaseGame();
    { std::scoped_lock lock{program_mutex}; program_events.clear(); }
    closing = false;
    const char *system = nullptr, *save = nullptr;
    environment(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &system);
    environment(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &save);
    if (!system || !*system) { Log("Set RetroArch's system directory before loading content.", RETRO_LOG_ERROR); return false; }
    const fs::path system_directory = Path(system) / "nxemu";
    save_directory = save && *save ? Path(save) / "nxemu" : system_directory / "saves";
    user_directory = save_directory;
    fs::create_directories(user_directory / "config"); fs::create_directories(save_directory);
    fs::create_directories(system_directory / "keys");
    if (!std::getenv("NXEMU_KEYS_DIR")) {
        previous_keys.clear(); _putenv_s("NXEMU_KEYS_DIR", Utf8(system_directory / "keys").c_str());
        installed_keys_override = true;
    }
    // Load dependencies by absolute path without changing RetroArch's process-
    // wide DLL search directory. The module bundle remains self-contained.
    modules_directory = PrepareModules(system_directory);
    const fs::path deps = modules_directory / "deps";
    if (fs::is_directory(deps)) for (const auto& entry : fs::directory_iterator(deps)) {
        if (entry.path().extension() != ".dll") continue;
        HMODULE library = LoadLibraryExW(entry.path().c_str(), nullptr,
            LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!library) throw std::runtime_error("Cannot load core dependency: " + Utf8(entry.path()));
        dependencies.push_back(library);
    }
    SetNotification(&notify);
    if (!AppInit(Utf8(core_directory).c_str(), Utf8(user_directory).c_str(),
            Utf8(system_directory / "NxEmu.config").c_str())) { ReleaseGame(); return false; }
    initialized = true;
    auto& store = SettingsStore::GetInstance();
    store.SetString(NXCoreSetting::ModuleDirectory, Utf8(modules_directory).c_str());
    store.SetString(NXCoreSetting::GameDefaultsFile, Utf8(modules_directory / "game_defaults.json").c_str());
    ApplyOptions();
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"NxEmuLibretroSurface";
    RegisterClassW(&wc);
    RECT rect{0,0,static_cast<LONG>(output_width),static_cast<LONG>(output_height)};
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    window.handle = CreateWindowW(wc.lpszClassName, L"NxEmu libretro render surface", WS_OVERLAPPEDWINDOW,
        0,0,rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,wc.hInstance,nullptr);
    if (!window.handle) { ReleaseGame(); return false; }
    modules = std::make_unique<SystemModules>(); modules->Setup(window);
    if (!modules->IsValid()) { Log("Missing or incompatible nxemu-modules bundle.", RETRO_LOG_ERROR); modules.reset(); ReleaseGame(); return false; }
    video_module = LoadLibraryW(ModulePath("video","nxemu-video").c_str());
    os_module = LoadLibraryW(ModulePath("operating_system","nxemu-os").c_str());
    input_module = LoadLibraryW(ModulePath("input","nxemu-input").c_str());
    if(input_module) set_rumble=reinterpret_cast<SetRumble>(GetProcAddress(input_module,"NxEmuSetFrontendRumble"));
    if(input_module) set_pointer=reinterpret_cast<SetPointer>(GetProcAddress(input_module,"NxEmuSetFrontendPointer"));
    if (video_module) set_video = reinterpret_cast<SetVideo>(GetProcAddress(video_module, "NxEmuSetFrontendVideo"));
    if (os_module) {
        set_audio = reinterpret_cast<SetAudio>(GetProcAddress(os_module, "NxEmuSetFrontendAudio"));
        read_audio = reinterpret_cast<ReadAudio>(GetProcAddress(os_module, "NxEmuReadFrontendAudio"));
    }
    if (!set_video || !set_audio || !read_audio) { Log("Module bundle lacks the frontend bridge.", RETRO_LOG_ERROR); ReleaseGame(); return false; }
    set_video(ReceiveFrame, nullptr); set_audio(true);
    if(set_rumble) set_rumble(ReceiveRumble,nullptr);
    modules->Modules().Video().UpdateFramebufferLayout(output_width, output_height);
    loaded_path = path;
    uint64_t program_id = 0;
    {
        // LoadRom applies the program index to the ID, so resolve the base program first.
        IRomInfoPtr info(modules->Modules().Systemloader().RomInfo(loaded_path.c_str(), 0, 0));
        if (info) info->ReadProgramId(program_id);
    }
    auto& os = modules->Modules().OperatingSystem();
    os.RegisterExecuteProgramCallback(ExecuteProgramRequested, nullptr);
    os.RegisterExitCallback(ExitRequested, nullptr);
    for (const auto& entry : request.user_channel) os.PushUserChannelEntry(entry.data(), static_cast<uint32_t>(entry.size()));
    Log("Starting program index " + std::to_string(request.program_index) +
        (request.launch_type == ApplicationLaunchType::ApplicationInitiated ? " (requested by the application)." : "."));
    if (!modules->Modules().Systemloader().LoadRom(loaded_path.c_str(), program_id, request.program_index, request.previous_program_index, request.launch_type)) {
        Log("Unable to load content; see save-directory/nxemu/log/nxemu_log.txt.", RETRO_LOG_ERROR); ReleaseGame(); return false;
    }
    current_program_index = request.program_index; previous_program_index = request.previous_program_index;
    loaded = true; heartbeat = Now();
    pause_watchdog = std::jthread([](std::stop_token stop) {
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            std::scoped_lock lock{state_mutex};
            if (loaded && modules && Now() - heartbeat.load() > 300 &&
                !modules->Modules().OperatingSystem().IsEmulationPaused())
                modules->Modules().OperatingSystem().SetEmulationPaused(true);
        }
    });
    retro_game_geometry geometry{output_width, output_height, 1920, 1080, 16.f/9.f};
    environment(RETRO_ENVIRONMENT_SET_GEOMETRY, &geometry);
    Log("Content loaded in-process; Vulkan rendering, libretro XRGB8888 video and stereo audio.");
    return true;
}
bool Load(const retro_game_info* game) {
    return game && game->path && *game->path && Launch(game->path, {});
}
void ProcessProgramEvents() {
    std::deque<ProgramEvent> events;
    { std::scoped_lock lock{program_mutex}; events.swap(program_events); }
    if (events.empty()) return;
    // One request is acted on per frame; the program that follows replaces the rest.
    const ProgramEvent event = std::move(events.front());
    const std::string path = loaded_path;
    LaunchRequest request;
    request.launch_type = ApplicationLaunchType::ApplicationInitiated;
    request.previous_program_index = current_program_index;
    if (event.execute) {
        request.program_index = static_cast<int32_t>(event.index);
        request.user_channel = event.user_channel;
        Log("The application requested program index " + std::to_string(event.index) + ".");
    } else if (current_program_index != 0) {
        request.program_index = previous_program_index >= 0 ? previous_program_index : 0;
        Log("The program exited; returning to program index " + std::to_string(request.program_index) + ".");
    } else {
        Log("The application exited.");
        if (environment) environment(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
        return;
    }
    if (!Launch(path, std::move(request))) {
        Log("Could not start the requested program.", RETRO_LOG_ERROR);
        if (environment) environment(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
    }
}
}

extern "C" {
RETRO_API unsigned retro_api_version() { return RETRO_API_VERSION; }
RETRO_API void retro_set_environment(retro_environment_t callback) { environment = callback; RegisterOptions(); }
RETRO_API void retro_set_video_refresh(retro_video_refresh_t callback) { video_refresh = callback; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t callback) { sample_callback = callback; }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t callback) { batch_callback = callback; }
RETRO_API void retro_set_input_poll(retro_input_poll_t callback) { input_poll = callback; }
RETRO_API void retro_set_input_state(retro_input_state_t callback) { input_state = callback; }
RETRO_API void retro_get_system_info(retro_system_info* info) {
    *info = {"NxEmu", "0.1.0", "xci|nsp|dxci|dnsp|nca|nro|nx", true, true};
}
RETRO_API void retro_get_system_av_info(retro_system_av_info* info) {
    *info = {{output_width,output_height,1920,1080,16.f/9.f},{60.,48000.}};
}
RETRO_API void retro_init() {
    retro_log_callback logging{};
    if (environment && environment(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging)) retro_log = logging.log;
    if(environment) environment(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE,&rumble_interface);
    retro_keyboard_callback keyboard{Keyboard};
    if(environment) environment(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK,&keyboard);
    HMODULE self{}; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&retro_init), &self);
    std::wstring path(32768, L'\0'); path.resize(GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size())));
    self_module = self;
    core_directory = fs::path(path).parent_path();
    retro_pixel_format format = RETRO_PIXEL_FORMAT_XRGB8888;
    if (environment) environment(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &format);
    static const retro_controller_description controller_types[] = {{"Switch controller (RetroPad)", RETRO_DEVICE_JOYPAD}};
    static retro_controller_info controllers[9]{};
    for (unsigned p = 0; p < 8; ++p) controllers[p] = {controller_types,1};
    if (environment) environment(RETRO_ENVIRONMENT_SET_CONTROLLER_INFO,controllers);
    Log("NxEmu libretro initialized (options=" + std::to_string(std::size(generated_options)) + ").");
}
RETRO_API void retro_deinit() { ReleaseGame(); SetNotification(nullptr); }
RETRO_API bool retro_load_game(const retro_game_info* game) {
    try { return Load(game); } catch (const std::exception& error) { Log(error.what(), RETRO_LOG_ERROR); ReleaseGame(); return false; }
}
RETRO_API void retro_unload_game() { ReleaseGame(); loaded_path.clear(); }
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info*, size_t) { return false; }
RETRO_API void retro_set_controller_port_device(unsigned port, unsigned device) { if (port < devices.size()) devices[port] = device; }
RETRO_API void retro_reset() {
    if (!loaded_path.empty()) { const std::string path = loaded_path; retro_game_info game{path.c_str(),nullptr,0,nullptr}; retro_load_game(&game); }
}
RETRO_API void retro_run() {
    try {
        if (loaded && modules) ProcessProgramEvents();
        if (!loaded || !modules) { if (video_refresh) video_refresh(nullptr, output_width, output_height, 0); return; }
        {
            std::scoped_lock lock{state_mutex}; heartbeat = Now();
            if (modules->Modules().OperatingSystem().IsEmulationPaused()) modules->Modules().OperatingSystem().SetEmulationPaused(false);
        }
        Input();
        if(rumble_interface.set_rumble_state) {
            std::array<std::array<uint16_t,2>,8> values;
            { std::scoped_lock lock{rumble_mutex}; values=rumble_values; }
            for(unsigned p=0;p<8;++p) for(unsigned e=0;e<2;++e) if(values[p][e]!=sent_rumble[p][e]) {
                rumble_interface.set_rumble_state(p,static_cast<retro_rumble_effect>(e),values[p][e]);
                sent_rumble[p][e]=values[p][e];
            }
        }
        MSG msg; while (PeekMessageW(&msg, window.handle, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        {
            std::unique_lock lock{frame_mutex};
            frame_ready.wait_for(lock, std::chrono::milliseconds(1), [] { return latest.serial != presented.serial; });
            if (latest.serial != presented.serial) presented = latest;
        }
        if (video_refresh) video_refresh(presented.pixels.empty() ? nullptr : presented.pixels.data(),
            presented.width ? presented.width : output_width, presented.height ? presented.height : output_height,
            presented.width * sizeof(uint32_t));
        std::array<int16_t, 2048 * 2> samples{};
        const size_t frames = read_audio ? read_audio(samples.data(), 2048) : 0;
        if (batch_callback && frames) batch_callback(samples.data(), frames);
        else if (sample_callback) for (size_t i = 0; i < frames; ++i) sample_callback(samples[i*2], samples[i*2+1]);
        bool changed = false;
        if (environment(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &changed) && changed) {
            for (const auto& option : generated_options) {
                const auto value = Variable(option.key);
                if (!std::strcmp(option.id, "nxos:AudioVolume") && value != "config")
                    SettingsStore::GetInstance().SetInt(option.id, std::stoi(value));
                if (!std::strcmp(option.id, "nxos:AudioMuted") && value != "config")
                    SettingsStore::GetInstance().SetBool(option.id, value == "true");
            }
            Log("Core options changed; restart content to apply CPU/GPU/system changes.");
        }
    } catch (const std::exception& error) { Log(error.what(), RETRO_LOG_ERROR); }
}
RETRO_API unsigned retro_get_region() { return RETRO_REGION_NTSC; }
RETRO_API size_t retro_serialize_size() { return 0; }
RETRO_API bool retro_serialize(void*, size_t) { return false; }
RETRO_API bool retro_unserialize(const void*, size_t) { return false; }
RETRO_API void retro_cheat_reset() {}
RETRO_API void retro_cheat_set(unsigned, bool, const char*) {}
RETRO_API void* retro_get_memory_data(unsigned) { return nullptr; }
RETRO_API size_t retro_get_memory_size(unsigned) { return 0; }
}
