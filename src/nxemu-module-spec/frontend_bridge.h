// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "base.h"
#include <stddef.h>

// Optional C bridge for in-process frontends. No libretro ABI or frontend-owned
// Vulkan objects cross the emulator's module boundary.
using NxEmuFrontendFrame = void (CALL *)(void* user, const uint8_t* pixels,
    uint32_t width, uint32_t height, uint32_t pitch, bool bgra);
EXPORT void CALL NxEmuSetFrontendVideo(NxEmuFrontendFrame callback, void* user);
EXPORT void CALL NxEmuSetFrontendAudio(bool enabled);
EXPORT size_t CALL NxEmuReadFrontendAudio(int16_t* stereo, size_t frames);
using NxEmuFrontendRumble = void (CALL *)(void* user, uint32_t player, float low, float high);
EXPORT void CALL NxEmuSetFrontendRumble(NxEmuFrontendRumble callback, void* user);
EXPORT void CALL NxEmuSetFrontendPointer(float x, float y, bool pressed);
