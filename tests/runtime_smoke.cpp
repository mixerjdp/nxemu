// SPDX-License-Identifier: GPL-3.0-or-later
// Exercises the actual DLLs, not copies of the loader's object files.
#include <windows.h>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <cstdlib>
#include <iostream>
#include <process.h>
#include <thread>
#include <nxemu-core/app_init.h>
#include <nxemu-core/notification.h>
#include <nxemu-core/modules/system_modules.h>
#include <nxemu-core/settings/settings.h>
#include <nxemu-core/settings/identifiers.h>
#include <nxemu-module-spec/system_loader.h>
#include <yuzu_common/logging/backend.h>
#include "../src/nxemu/ui/host/ui_presenter.h"

struct Notifications final : INotification {
    void DisplayError(const char* message, const char* title) const override {
        std::cerr << title << ": " << message << std::endl;
    }
    NotificationResponse Query(const char*, const char*) const override { return NotificationResponse::No; }
    void BreakPoint(const char* file, uint32_t line) override {
        std::cerr << "BREAKPOINT: " << file << ':' << line << std::endl;
    }
};
struct Window final : IRenderWindow {
    HWND handle{};
    std::atomic<unsigned> frames{};
    void* RenderSurface() const override { return handle; }
    void* DisplayConnection() const override { return nullptr; }
    RenderWindowSystem WindowSystem() const override { return RenderWindowSystem::Windows; }
    float PixelRatio() const override { return 1.0f; }
    void OnFramePresented(void*, uint32_t) override { ++frames; }
};
int main(int argc, char** argv) {
    if (argc != 4 && argc != 5) { std::cerr << "Usage: runtime_smoke <repo> <isolated-user-dir> <rom> [seconds: 10..600]\n"; return 2; }
    int seconds = 20;
    if (argc == 5) {
        try { seconds = std::stoi(argv[4]); }
        catch (...) { return 2; }
        if (seconds < 10 || seconds > 600) return 2;
    }
    // Emulation can deadlock inside guest services; bound the whole run.
    std::thread([seconds] {
        std::this_thread::sleep_for(std::chrono::seconds(seconds + 90));
        std::cerr << "TIMEOUT: emulation did not complete the smoke window\n";
        TerminateProcess(GetCurrentProcess(), 6);
    }).detach();
    std::cout << std::unitbuf;
    const auto repo = std::filesystem::path(argv[1]);
    std::filesystem::create_directories(argv[2]);
    Notifications notify;
    SetNotification(&notify);
    if (!AppInit((repo / "bin/x64/Release").string().c_str(), argv[2])) return 3;
    auto& settings = SettingsStore::GetInstance();
    settings.SetString(NXCoreSetting::ModuleDirectory, (repo / "modules/x64").string().c_str());
    if (const char* gpu = std::getenv("NXEMU_SMOKE_GPU_INDEX")) {
        JsonValue video = settings.GetSettings("nxemu-video");
        video["video"]["vulkan_device"] = std::stoi(gpu);
        if (const char* order = std::getenv("NXEMU_SMOKE_GPU_ORDER"))
            video["video"]["vulkan_device_order"] = std::stoi(order);
        settings.SetSettings("nxemu-video", video);
    }
    int window_x = 0, window_y = 0;
    const char* requested_display = std::getenv("NXEMU_SMOKE_DISPLAY");
    bool display_found = requested_display == nullptr;
    for (DWORD i = 0;; ++i) {
        DISPLAY_DEVICEA display{}; display.cb = sizeof(display);
        if (!EnumDisplayDevicesA(nullptr, i, &display, 0)) break;
        if (!(display.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEA mode{}; mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsExA(display.DeviceName, ENUM_CURRENT_SETTINGS, &mode, 0)) continue;
        std::cout << "Display=" << display.DeviceName << " Adapter=" << display.DeviceString
                  << " Position=" << mode.dmPosition.x << ',' << mode.dmPosition.y << std::endl;
        if (requested_display && (std::string(display.DeviceName).find(requested_display) != std::string::npos ||
                                  std::string(display.DeviceString).find(requested_display) != std::string::npos)) {
            window_x = mode.dmPosition.x + 10; window_y = mode.dmPosition.y + 10;
            display_found = true;
        }
    }
    if (!display_found) { std::cerr << "Requested test display not found\n"; return 2; }
    const auto instance = GetModuleHandle(nullptr);
    WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = instance; wc.lpszClassName = L"NxEmuXciSmoke";
    RegisterClassW(&wc);
    Window window;
    window.handle = CreateWindowW(wc.lpszClassName, L"NxEmu XCI smoke test", WS_OVERLAPPEDWINDOW,
        window_x, window_y, requested_display ? 320 : 1280, requested_display ? 240 : 720,
        nullptr, nullptr, instance, nullptr); // hidden test surface
    MONITORINFOEXA monitor{}; monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoA(MonitorFromWindow(window.handle, MONITOR_DEFAULTTONEAREST), &monitor))
        std::cout << "WindowDisplay=" << monitor.szDevice << std::endl;
    const JsonValue saved_video = settings.GetSettings("nxemu-video")["video"];
    const int32_t selected_gpu = saved_video["vulkan_device"].isInt() ? static_cast<int32_t>(saved_video["vulkan_device"].asInt64()) : 0;
    const bool legacy_gpu_order = saved_video["vulkan_device"].isInt() && saved_video["vulkan_device_order"].asInt64() < 1;
    UiPresenter presenter;
    if (!presenter.Create(window, selected_gpu, legacy_gpu_order)) {
        std::cerr << "Frontend presenter: " << presenter.Error() << std::endl;
        Common::Log::Stop();
        return 9;
    }
    int result = 4;
    {
        SystemModules modules;
        modules.Setup(window);
        std::cout << "Modules valid=" << modules.IsValid() << std::endl;
        std::cout << "ConfiguredGpu=" << settings.GetInt("nxvideo:VulkanDevice")
                  << " GpuOrder=" << settings.GetInt("nxvideo:VulkanDeviceOrder") << std::endl;
        if (modules.IsValid()) {
            const int gpu = settings.GetInt("nxvideo:VulkanDevice");
            modules.FlushSettings();
            const JsonValue persisted = settings.GetSettings("nxemu-video")["video"];
            const int saved_gpu = persisted["vulkan_device"].isInt()
                ? static_cast<int>(persisted["vulkan_device"].asInt64()) : settings.GetDefaultInt("nxvideo:VulkanDevice");
            if (saved_gpu != gpu || persisted["vulkan_device_order"].asInt64() != 1) {
                std::cerr << "FAIL: GPU selection/order did not survive saving module settings\n";
                Common::Log::Stop();
                TerminateProcess(GetCurrentProcess(), 10);
            }
            std::cout << "PASS: saved GPU selection and ordering marker" << std::endl;
            settings.SetBool("nxloader:CheckForUpdatedFirmware", false);
            if (const char* filter = std::getenv("NXEMU_LOG_FILTER"))
                settings.SetString(NXCoreSetting::LogFilter, filter);
            const bool loaded = modules.Modules().Systemloader().LoadRom(argv[3], 0, 0, -1, ApplicationLaunchType::FrontendInitiated);
            std::cout << "LoadRom=" << loaded << std::endl;
            if (loaded) {
                const auto start = std::chrono::steady_clock::now();
                const auto until = start + std::chrono::seconds(seconds);
                auto next_report = start + std::chrono::seconds(10);
                unsigned previous_frames = 0;
                unsigned recent_frames = 0;
                while (std::chrono::steady_clock::now() < until) {
                    MSG message;
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
                    const auto now = std::chrono::steady_clock::now();
                    if (now >= next_report) {
                        const unsigned current = window.frames.load();
                        recent_frames = current - previous_frames;
                        previous_frames = current;
                        std::cout << "ElapsedSeconds=" << std::chrono::duration_cast<std::chrono::seconds>(now - start).count()
                                  << " PresentedFrames=" << current << " FramesSinceReport=" << recent_frames << std::endl;
                        next_report += std::chrono::seconds(10);
                    }
                    Sleep(10);
                }
                const bool running = settings.GetBool(NXCoreSetting::EmulationRunning);
                const unsigned frames = window.frames.load();
                std::cout << "EmulationRunning=" << running << " PresentedFrames=" << frames << std::endl;
                result = running && frames > 0 && (frames > previous_frames || recent_frames > 0) ? 0 : 7;
            } else result = 5;
            // The verdict is already printed; emulation threads can deadlock while modules
            // shut down, so skip teardown and terminate without DLL detach.
            Common::Log::Stop(); // Flush runtime evidence before bypassing DLL teardown.
            std::cout.flush();
            TerminateProcess(GetCurrentProcess(), result);
        }
    }
    DestroyWindow(window.handle);
    AppCleanup();
    return result;
}
