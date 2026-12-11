// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nxemu-module-spec/frontend_bridge.h"
#include <atomic>
#include <mutex>

namespace VideoCore::FrontendBridge {
inline std::mutex mutex;
inline std::atomic<bool> enabled{};
inline NxEmuFrontendFrame callback{};
inline void* user{};
inline void Set(NxEmuFrontendFrame next, void* context) {
    std::scoped_lock lock{mutex};
    callback = next; user = context;
    enabled.store(next != nullptr, std::memory_order_release);
}
inline void Submit(const uint8_t* pixels, uint32_t width, uint32_t height, bool bgra) {
    std::scoped_lock lock{mutex};
    if (callback) callback(user, pixels, width, height, width * 4, bgra);
}
}
