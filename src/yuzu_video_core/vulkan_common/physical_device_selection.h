// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.h>

namespace Vulkan {

// Configuration indices must describe the same devices in the settings dialog,
// frontend presenter, game renderer and default-profile probe. Never order by
// the monitor that happens to contain a window.
template <typename Properties>
void SortPhysicalDevicesForSelection(std::vector<VkPhysicalDevice>& devices, Properties properties) {
    const auto vendor_rank = [](uint32_t vendor) {
        switch (vendor) {
        case 0x10DE: return 0; // NVIDIA
        case 0x1002: return 1; // AMD
        case 0x8086: return 2; // Intel
        default: return 3;
        }
    };
    std::stable_sort(devices.begin(), devices.end(), [&](VkPhysicalDevice lhs, VkPhysicalDevice rhs) {
        const auto a = properties(lhs), b = properties(rhs);
        const std::string_view an{a.deviceName}, bn{b.deviceName};
        const bool am = an.find("Microsoft") != an.npos, bm = bn.find("Microsoft") != bn.npos;
        if (am != bm) return !am;
        const auto av = vendor_rank(a.vendorID), bv = vendor_rank(b.vendorID);
        if (av != bv) return av < bv;
        const bool ad = a.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        const bool bd = b.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        if (ad != bd) return ad;
        return an > bn;
    });
}

// Older frontend settings used the driver's native enumeration order. Resolve
// that choice by handle before sorting so upgrading never changes the chosen GPU.
template <typename Properties>
std::optional<int32_t> ResolvePhysicalDeviceIndex(std::vector<VkPhysicalDevice>& devices,
    int32_t index, bool legacy_native_order, Properties properties) {
    if (index < 0 || static_cast<size_t>(index) >= devices.size()) return std::nullopt;
    const auto chosen = devices[index];
    SortPhysicalDevicesForSelection(devices, properties);
    if (!legacy_native_order) return index;
    return static_cast<int32_t>(std::find(devices.begin(), devices.end(), chosen) - devices.begin());
}
} // namespace Vulkan
