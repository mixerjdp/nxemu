// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <nxemu-module-spec/frontend_bridge.h>
#include <nxemu-module-spec/input.h>
#include <atomic>
#include <array>
#include <algorithm>
#include <mutex>
namespace InputModule::FrontendBridge {
inline std::mutex mutex;
inline std::atomic<bool> enabled{};
inline NxEmuFrontendRumble callback{};
inline void* user{};
inline InputTouchFinger pointer{};
inline std::array<std::array<std::array<float,2>,3>,8> vibrations{};
inline void Set(NxEmuFrontendRumble next, void* context) {
    std::scoped_lock lock{mutex}; callback=next; user=context; enabled=next!=nullptr; pointer={}; vibrations={};
}
inline void Rumble(uint32_t player,uint32_t device,float low,float high) {
    if(player>=vibrations.size() || device>=3) return;
    std::scoped_lock lock{mutex};
    auto& ports=vibrations[player]; ports[device]={low,high};
    if(callback) callback(user,player,std::max({ports[0][0],ports[1][0],ports[2][0]}),
        std::max({ports[0][1],ports[1][1],ports[2][1]}));
}
}
