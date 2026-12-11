// SPDX-License-Identifier: GPL-2.0-or-later
#include "yuzu_video_core/vulkan_common/physical_device_selection.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

void Check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
int main() {
    std::array<VkPhysicalDeviceProperties, 4> properties{};
    const char* names[] = {"Radeon RX 470", "NVIDIA GeForce RTX 2060", "Intel UHD", "Microsoft Dozen"};
    const uint32_t vendors[] = {0x1002, 0x10DE, 0x8086, 0x1414};
    for (size_t i = 0; i < properties.size(); ++i) {
        std::strcpy(properties[i].deviceName, names[i]);
        properties[i].vendorID = vendors[i];
        properties[i].deviceType = i < 2 ? VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU : VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    }
    const auto handle = [](size_t i) { return reinterpret_cast<VkPhysicalDevice>(i + 1); };
    const auto props = [&](VkPhysicalDevice device) { return properties[reinterpret_cast<uintptr_t>(device) - 1]; };
    const std::vector<VkPhysicalDevice> native{handle(0), handle(1), handle(2), handle(3)};
    auto ui = native;
    Vulkan::SortPhysicalDevicesForSelection(ui, props);
    Check(ui == std::vector<VkPhysicalDevice>{handle(1), handle(0), handle(2), handle(3)}, "shared vendor ordering");
    auto reordered = native;
    std::reverse(reordered.begin(), reordered.end());
    Vulkan::SortPhysicalDevicesForSelection(reordered, props);
    Check(ui == reordered, "driver/monitor enumeration order must not change canonical indices");
    for (int32_t legacy = 0; legacy < static_cast<int32_t>(native.size()); ++legacy) {
        auto upgraded = native;
        const auto index = Vulkan::ResolvePhysicalDeviceIndex(upgraded, legacy, true, props);
        Check(index && upgraded[*index] == native[legacy], "legacy migration preserves the selected physical GPU");
        const auto again = Vulkan::ResolvePhysicalDeviceIndex(upgraded, *index, false, props);
        Check(again && upgraded[*again] == native[legacy], "canonical config does not migrate twice");
    }
    auto selected = native;
    const auto amd = Vulkan::ResolvePhysicalDeviceIndex(selected, 1, false, props);
    Check(amd && selected[*amd] == handle(0), "an explicitly selected AMD GPU is not replaced by preferred NVIDIA");
    Check(!Vulkan::ResolvePhysicalDeviceIndex(selected, -1, false, props), "negative index is an error");
    Check(!Vulkan::ResolvePhysicalDeviceIndex(selected, 4, false, props), "missing GPU must not fall back to another");
    std::vector<VkPhysicalDevice> empty;
    Check(!Vulkan::ResolvePhysicalDeviceIndex(empty, 0, false, props), "no GPUs");
    std::puts("PASS: shared GPU order, legacy selection migration, explicit AMD choice and invalid indices");
}
