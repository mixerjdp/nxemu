// In-process libretro ABI test. No dependency on RetroArch or emulator internals.
#include "nxemu-libretro/api/libretro.h"
#include <windows.h>
#include <chrono>
#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <thread>
#include <vector>
namespace {
std::map<std::string,std::string> options;
std::string system_dir, save_dir, image_path;
unsigned ticks{}, videos{}, nonblack{}, audio_frames{}, nonzero_audio{};
bool shutdown_requested{};
const auto main_thread = std::this_thread::get_id();
bool wrong_thread{};
void RETRO_CALLCONV Logger(retro_log_level, const char* format, ...) {
    va_list args; va_start(args,format); vfprintf(stdout,format,args); va_end(args); fflush(stdout);
}
bool RETRO_CALLCONV Environment(unsigned command, void* data) {
    switch (command) {
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: *static_cast<unsigned*>(data)=2; return true;
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: {
        auto* opts=static_cast<retro_core_options_v2*>(data);
        for(auto* d=opts->definitions;d->key;++d) options.try_emplace(d->key,d->default_value); return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        auto* v=static_cast<retro_variable*>(data); auto it=options.find(v->key);
        v->value=it==options.end()?nullptr:it->second.c_str(); return v->value!=nullptr;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *static_cast<bool*>(data)=false; return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *static_cast<const char**>(data)=system_dir.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *static_cast<const char**>(data)=save_dir.c_str(); return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: static_cast<retro_log_callback*>(data)->log=Logger; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: return *static_cast<retro_pixel_format*>(data)==RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_SET_GEOMETRY: return true;
    case RETRO_ENVIRONMENT_SHUTDOWN: shutdown_requested=true; return true;
    default: return false;
    }
}
void RETRO_CALLCONV Video(const void* data,unsigned w,unsigned h,size_t pitch) {
    wrong_thread |= std::this_thread::get_id()!=main_thread;
    if(!data) return; ++videos;
    bool any=false;
    for(unsigned y=0;y<h;y+=8) for(unsigned x=0;x<w;x+=8)
        any|=(*reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(data)+y*pitch+x*4)&0xffffff)!=0;
    nonblack+=any;
    if(any && ticks%300==0) {
        FILE* f{}; const auto frame_path=save_dir+"/frame-"+std::to_string(ticks)+".ppm"; fopen_s(&f,frame_path.c_str(),"wb");
        if(f) { fprintf(f,"P6\n%u %u\n255\n",w,h);
            for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
                auto p=*reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(data)+y*pitch+x*4);
                unsigned char rgb[]{static_cast<unsigned char>(p>>16),static_cast<unsigned char>(p>>8),static_cast<unsigned char>(p)};
                fwrite(rgb,1,3,f);
            } fclose(f);
        }
    }
}
size_t RETRO_CALLCONV Audio(const int16_t* data,size_t frames) {
    wrong_thread |= std::this_thread::get_id()!=main_thread;
    audio_frames+=static_cast<unsigned>(frames);
    for(size_t i=0;i<frames*2;++i) nonzero_audio+=data[i]!=0; return frames;
}
void RETRO_CALLCONV Poll() {}
int16_t RETRO_CALLCONV Input(unsigned port,unsigned device,unsigned,unsigned id) {
    return port==0 && device==RETRO_DEVICE_JOYPAD &&
        (id==RETRO_DEVICE_ID_JOYPAD_A || id==RETRO_DEVICE_ID_JOYPAD_L || id==RETRO_DEVICE_ID_JOYPAD_R) && ticks%180<8 ? 1:0;
}
}
int main(int argc,char** argv) {
    if(argc<5) { fprintf(stderr,"Usage: libretro_smoke core.dll content system-dir save-dir [seconds] [reload]\n"); return 2; }
    setvbuf(stdout,nullptr,_IONBF,0); system_dir=argv[3]; save_dir=argv[4]; image_path=save_dir+"/frame.ppm";
    std::filesystem::create_directories(save_dir);
    options["nxemu_output_size"]="640x360";
    options["nxemu_video_video_vulkan_device"]="0";
    options["nxemu_language"]="SpanishLatin";
    auto library=LoadLibraryA(argv[1]); if(!library) { printf("LoadLibrary failed %lu\n",GetLastError()); return 3; }
#define API(name) auto name=reinterpret_cast<decltype(&::name)>(GetProcAddress(library,#name)); if(!name) return 4
    API(retro_api_version); API(retro_set_environment); API(retro_set_video_refresh);
    API(retro_set_audio_sample_batch); API(retro_set_input_poll); API(retro_set_input_state);
    API(retro_init); API(retro_load_game); API(retro_run); API(retro_unload_game); API(retro_deinit); API(retro_reset);
    retro_set_environment(Environment); retro_set_video_refresh(Video); retro_set_audio_sample_batch(Audio);
    retro_set_input_poll(Poll); retro_set_input_state(Input); retro_init();
    retro_game_info game{argv[2],nullptr,0,nullptr};
    const bool test_reset=argc>6 && !std::strcmp(argv[6],"reset");
    const int rounds=argc>6 && !test_reset?2:1;
    for(int round=0;round<rounds;++round) {
        const unsigned previous_videos=nonblack,previous_audio=nonzero_audio;
        unsigned reset_videos{},reset_audio{};
        printf("Loading round=%d\n",round);
        if(!retro_load_game(&game)) { retro_deinit(); FreeLibrary(library); return 5; }
        const unsigned seconds=argc>5?atoi(argv[5]):20;
        auto next=std::chrono::steady_clock::now();
        for(ticks=0;ticks<seconds*60 && !shutdown_requested;++ticks) {
            if(test_reset && ticks==600) {
                puts("Testing reset"); reset_videos=nonblack; reset_audio=nonzero_audio; retro_reset();
                next=std::chrono::steady_clock::now();
            }
            if(ticks==180) { puts("Testing pause/resume"); std::this_thread::sleep_for(std::chrono::milliseconds(500)); next=std::chrono::steady_clock::now(); }
            retro_run(); next+=std::chrono::microseconds(16667); std::this_thread::sleep_until(next);
            if(ticks%120==0) printf("tick=%u video=%u nonblack=%u audio=%u audible=%u\n",ticks,videos,nonblack,audio_frames,nonzero_audio);
        }
        printf("Unloading round=%d\n",round); retro_unload_game(); puts("Unloaded cleanly");
        if(nonblack==previous_videos || nonzero_audio==previous_audio ||
            (test_reset && (nonblack==reset_videos || nonzero_audio==reset_audio))) {
            puts("FAIL: this load did not produce video and audio"); retro_deinit(); FreeLibrary(library); return 6;
        }
    }
    puts("Deinit"); retro_deinit(); FreeLibrary(library);
    printf("PASS? video=%u nonblack=%u audio=%u audible=%u options=%zu\n",videos,nonblack,audio_frames,nonzero_audio,options.size());
    return videos && nonblack && nonzero_audio && !wrong_thread ? 0:6;
}
