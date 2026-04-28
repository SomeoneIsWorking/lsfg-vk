/* SPDX-License-Identifier: GPL-3.0-or-later */

#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <vector>

namespace lsfgvk::backend {
class Instance;
} // namespace lsfgvk::backend

namespace lsfgvk {

/// Compute the minimum swapchain image count required for LSFG.
[[nodiscard]] inline uint32_t requiredSwapchainImageCount(uint32_t baseImageCount,
                                                           uint32_t multiplier) {
    return baseImageCount + multiplier + 1;
}

/// The present mode LSFG requires.
[[nodiscard]] inline VkPresentModeKHR requiredPresentMode() {
    return VK_PRESENT_MODE_FIFO_KHR;
}

/// Synchronous LSFG present helper.
///
/// This class replicates the behavior of the LSFG-VK layer's Swapchain::present()
/// so applications that are not Vulkan layers can integrate LSFG with minimal code.
///
/// Usage:
///   1. Create a PresentHelper with the backend instance and config.
///   2. Instead of calling vkQueuePresentKHR directly, call PresentHelper::Present()
///      with the swapchain image index the application just rendered to.
///   3. The helper copies the swapchain image into the LSFG backend, schedules frame
///      generation, and presents both generated frames and the original frame.
class PresentHelper {
public:
    struct Config {
        VkDevice device = VK_NULL_HANDLE;
        VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
        VkQueue graphicsQueue = VK_NULL_HANDLE;
        VkQueue presentQueue = VK_NULL_HANDLE;
        uint32_t queueFamilyIndex = 0;
        PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
        PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
        VkInstance instance = VK_NULL_HANDLE;

        VkSwapchainKHR swapchain = VK_NULL_HANDLE;
        std::vector<VkImage> swapchainImages;
        VkExtent2D extent = {};
        VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;

        uint32_t multiplier = 2;
        bool hdr = false;
        float flowScale = 1.0f;
        bool performanceMode = true;
    };

    /// Create a present helper.
    PresentHelper(backend::Instance& backend, const Config& config);
    ~PresentHelper();

    /// Present a frame through LSFG.
    ///
    /// @param queue          The presentation queue.
    /// @param imageIndex     The swapchain image index the application rendered to.
    /// @param waitSemaphores Semaphores to wait on before copying into LSFG source.
    /// @param presentNextChain Optional pNext chain for the first present (e.g. VK_EXT_swapchain_maintenance1).
    /// @return VK_SUCCESS on success, or a Vulkan error code.
    VkResult Present(VkQueue queue, uint32_t imageIndex,
                     const std::vector<VkSemaphore>& waitSemaphores,
                     void* presentNextChain = nullptr);

    /// True when initialized and the backend is ready.
    [[nodiscard]] bool IsActive() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace lsfgvk
