/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "lsfg-vk-integration/presenter.hpp"

#include "lsfg-vk-backend/lsfgvk.hpp"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <vector>

namespace lsfgvk {

namespace {

static constexpr VkFormat LSFG_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;
static constexpr VkFormat LSFG_FORMAT_HDR = VK_FORMAT_R16G16B16A16_SFLOAT;
static constexpr VkImageUsageFlags LSFG_SOURCE_USAGE =
    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
static constexpr VkImageUsageFlags LSFG_DEST_USAGE =
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
static constexpr uint64_t RENDER_FENCE_TIMEOUT_NS = 150ULL * 1000 * 1000; // 150ms

VkImageMemoryBarrier barrierHelper(VkImage image,
        VkAccessFlags srcAccess, VkAccessFlags dstAccess,
        VkImageLayout oldLayout, VkImageLayout newLayout) {
    return VkImageMemoryBarrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
        .srcAccessMask = srcAccess,
        .dstAccessMask = dstAccess,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {
            .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1
        }
    };
}

} // anonymous namespace

class PresentHelper::Impl {
public:
    Impl(backend::Instance& backend_, const Config& cfg)
        : backend(backend_), config(cfg) {
        loadFunctions();
        createResources();
        openContext();
        createCommandResources();
    }

    ~Impl() {
        shutdown();
    }

    void shutdown() {
        if (!active) return;
        active = false;

        if (renderFence != VK_NULL_HANDLE) {
            vkWaitForFences(config.device, 1, &renderFence, VK_TRUE,
                            std::numeric_limits<uint64_t>::max());
        }

        if (context) {
            try {
                backend.closeContext(*context);
            } catch (...) {}
            context = nullptr;
        }

        destroyCommandResources();
        destroyResources();
    }

    VkResult Present(VkQueue queue, uint32_t imageIndex,
                     const std::vector<VkSemaphore>& waitSemaphores,
                     void* presentNextChain) {
        if (!active || !context) {
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        const VkImage swapchainImage = config.swapchainImages.at(imageIndex);
        const VkImage sourceImage = sourceImages[fidx % 2].image;

        // Schedule frame generation (operates on previous frame's source image).
        try {
            backend.scheduleFrames(*context);
        } catch (const std::exception&) {
            // Ignore scheduling errors — proceed with presentation.
        }

        // Wait for completion of previous frame.
        if (fidx > 0) {
            const VkResult waitRes = vkWaitForFences(config.device, 1, &renderFence, VK_TRUE,
                                                      RENDER_FENCE_TIMEOUT_NS);
            if (waitRes == VK_TIMEOUT) {
                return VK_TIMEOUT;
            }
        }
        vkResetFences(config.device, 1, &renderFence);

        // Copy swapchain image into backend source image.
        {
            VkCommandBufferBeginInfo beginInfo{
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
            };
            vkBeginCommandBuffer(renderCmdbuf, &beginInfo);

            const std::array preBarriers{
                barrierHelper(swapchainImage,
                    VK_ACCESS_NONE,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                ),
                barrierHelper(sourceImage,
                    VK_ACCESS_NONE,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                ),
            };
            vkCmdPipelineBarrier(renderCmdbuf,
                VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr,
                static_cast<uint32_t>(preBarriers.size()), preBarriers.data()
            );

            const VkImageBlit region{
                .srcSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
                .srcOffsets = {
                    {0, 0, 0},
                    {static_cast<int32_t>(config.extent.width),
                     static_cast<int32_t>(config.extent.height), 1}
                },
                .dstSubresource = {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
                .dstOffsets = {
                    {0, 0, 0},
                    {static_cast<int32_t>(config.extent.width),
                     static_cast<int32_t>(config.extent.height), 1}
                }
            };
            vkCmdBlitImage(renderCmdbuf,
                swapchainImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                sourceImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1, &region, VK_FILTER_NEAREST
            );

            const std::array postBarriers{
                barrierHelper(swapchainImage,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    VK_ACCESS_MEMORY_READ_BIT,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                ),
            };
            vkCmdPipelineBarrier(renderCmdbuf,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                0, 0, nullptr, 0, nullptr,
                static_cast<uint32_t>(postBarriers.size()), postBarriers.data()
            );

            vkEndCommandBuffer(renderCmdbuf);

            // Build submit with timeline semaphore signal.
            const uint64_t signalValue = idx;
            const VkTimelineSemaphoreSubmitInfo timelineInfo{
                .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                .signalSemaphoreValueCount = 1,
                .pSignalSemaphoreValues = &signalValue,
            };

            std::vector<VkSemaphore> signalSems{syncSemaphore};
            std::vector<VkPipelineStageFlags> waitStages(waitSemaphores.size(),
                VK_PIPELINE_STAGE_TRANSFER_BIT);

            const VkSubmitInfo submitInfo{
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .pNext = &timelineInfo,
                .waitSemaphoreCount = static_cast<uint32_t>(waitSemaphores.size()),
                .pWaitSemaphores = waitSemaphores.empty() ? nullptr : waitSemaphores.data(),
                .pWaitDstStageMask = waitStages.empty() ? nullptr : waitStages.data(),
                .commandBufferCount = 1,
                .pCommandBuffers = &renderCmdbuf,
                .signalSemaphoreCount = static_cast<uint32_t>(signalSems.size()),
                .pSignalSemaphores = signalSems.data(),
            };
            VkResult res = vkQueueSubmit(config.graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
            if (res != VK_SUCCESS) return res;
            idx++;
        }

        // Present generated frames.
        for (size_t i = 0; i < destinationImages.size(); i++) {
            auto& pcs = postCopySemaphores.at(idx % postCopySemaphores.size());
            auto& destImage = destinationImages.at(i);
            auto& pass = renderPasses.at(i);

            // Acquire swapchain image for generated frame.
            uint32_t aqImageIdx = 0;
            VkResult res = vkAcquireNextImageKHR(config.device, config.swapchain,
                std::numeric_limits<uint64_t>::max(), pass.acquireSemaphore,
                VK_NULL_HANDLE, &aqImageIdx);
            if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
                return res;
            }
            const VkImage acquiredSwapchainImage = config.swapchainImages.at(aqImageIdx);

            // Blit destination image into acquired swapchain image.
            {
                VkCommandBufferBeginInfo beginInfo{
                    .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                    .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
                };
                vkBeginCommandBuffer(pass.commandBuffer, &beginInfo);

                const std::array preBarriers{
                    barrierHelper(destImage.image,
                        VK_ACCESS_NONE,
                        VK_ACCESS_TRANSFER_READ_BIT,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                    ),
                    barrierHelper(acquiredSwapchainImage,
                        VK_ACCESS_NONE,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                    ),
                };
                vkCmdPipelineBarrier(pass.commandBuffer,
                    VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0, 0, nullptr, 0, nullptr,
                    static_cast<uint32_t>(preBarriers.size()), preBarriers.data()
                );

                const VkImageBlit region{
                    .srcSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .srcOffsets = {
                        {0, 0, 0},
                        {static_cast<int32_t>(config.extent.width),
                         static_cast<int32_t>(config.extent.height), 1}
                    },
                    .dstSubresource = {
                        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                        .mipLevel = 0,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                    .dstOffsets = {
                        {0, 0, 0},
                        {static_cast<int32_t>(config.extent.width),
                         static_cast<int32_t>(config.extent.height), 1}
                    }
                };
                vkCmdBlitImage(pass.commandBuffer,
                    destImage.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    acquiredSwapchainImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1, &region, VK_FILTER_NEAREST
                );

                const std::array postBarriers{
                    barrierHelper(acquiredSwapchainImage,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_ACCESS_MEMORY_READ_BIT,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                    ),
                };
                vkCmdPipelineBarrier(pass.commandBuffer,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                    0, 0, nullptr, 0, nullptr,
                    static_cast<uint32_t>(postBarriers.size()), postBarriers.data()
                );

                vkEndCommandBuffer(pass.commandBuffer);
            }

            // Build waits: acquire semaphore + previous pass semaphore (non-first) + timeline.
            std::vector<VkSemaphore> passWaitSems{pass.acquireSemaphore};
            if (i > 0) {
                const auto& prevPCS = postCopySemaphores.at((idx - 1) % postCopySemaphores.size());
                passWaitSems.push_back(prevPCS.second);
            }

            std::vector<VkSemaphore> passSignalSems{pcs.first, pcs.second};
            std::vector<VkPipelineStageFlags> passWaitStages(passWaitSems.size(),
                VK_PIPELINE_STAGE_TRANSFER_BIT);

            const uint64_t waitValue = idx;
            const uint64_t signalValues[2] = {0, 0};
            const VkTimelineSemaphoreSubmitInfo passTimelineInfo{
                .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
                .waitSemaphoreValueCount = static_cast<uint32_t>(passWaitSems.size() + 1),
                .pWaitSemaphoreValues = nullptr, // filled below
                .signalSemaphoreValueCount = static_cast<uint32_t>(passSignalSems.size()),
                .pSignalSemaphoreValues = signalValues,
            };

            // Timeline wait value array: zeros for binary semaphores, idx for timeline.
            std::vector<uint64_t> waitValues(passWaitSems.size() + 1, 0);
            waitValues.back() = waitValue;

            // Append timeline semaphore to wait list.
            passWaitSems.push_back(syncSemaphore);
            passWaitStages.push_back(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);

            const VkSubmitInfo passSubmitInfo{
                .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                .pNext = &passTimelineInfo,
                .waitSemaphoreCount = static_cast<uint32_t>(passWaitSems.size()),
                .pWaitSemaphores = passWaitSems.data(),
                .pWaitDstStageMask = passWaitStages.data(),
                .commandBufferCount = 1,
                .pCommandBuffers = &pass.commandBuffer,
                .signalSemaphoreCount = static_cast<uint32_t>(passSignalSems.size()),
                .pSignalSemaphores = passSignalSems.data(),
            };

            // We need a mutable pointer for pWaitSemaphoreValues because
            // VkTimelineSemaphoreSubmitInfo expects non-const.
            VkTimelineSemaphoreSubmitInfo mutableTimelineInfo = passTimelineInfo;
            mutableTimelineInfo.pWaitSemaphoreValues = waitValues.data();
            VkSubmitInfo mutableSubmitInfo = passSubmitInfo;
            mutableSubmitInfo.pNext = &mutableTimelineInfo;

            VkFence passFence = (i == destinationImages.size() - 1) ? renderFence : VK_NULL_HANDLE;
            res = vkQueueSubmit(config.graphicsQueue, 1, &mutableSubmitInfo, passFence);
            if (res != VK_SUCCESS) return res;

            // Present generated frame.
            const VkPresentInfoKHR presentInfo{
                .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                .pNext = (i == 0) ? presentNextChain : nullptr,
                .waitSemaphoreCount = 1,
                .pWaitSemaphores = &pcs.first,
                .swapchainCount = 1,
                .pSwapchains = &config.swapchain,
                .pImageIndices = &aqImageIdx,
            };
            res = vkQueuePresentKHR(queue, &presentInfo);
            if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
                return res;
            }

            idx++;
        }

        // Present original swapchain image.
        {
            auto& lastPCS = postCopySemaphores.at((idx - 1) % postCopySemaphores.size());
            const VkPresentInfoKHR presentInfo{
                .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                .waitSemaphoreCount = 1,
                .pWaitSemaphores = &lastPCS.second,
                .swapchainCount = 1,
                .pSwapchains = &config.swapchain,
                .pImageIndices = &imageIndex,
            };
            VkResult res = vkQueuePresentKHR(queue, &presentInfo);
            if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
                return res;
            }
        }

        fidx++;
        return VK_SUCCESS;
    }

    bool IsActive() const {
        return active && context != nullptr;
    }

private:
    struct ExportableImage {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        int fd = -1;
    };

    struct RenderPass {
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkSemaphore acquireSemaphore = VK_NULL_HANDLE;
    };

    struct PostCopySemaphore {
        VkSemaphore first = VK_NULL_HANDLE;
        VkSemaphore second = VK_NULL_HANDLE;
    };

    void loadFunctions() {
        auto dpa = [this](const char* name) -> PFN_vkVoidFunction {
            auto fn = config.getDeviceProcAddr(config.device, name);
            if (!fn) throw std::runtime_error(std::string("failed to load ") + name);
            return fn;
        };

        vkCreateImage = reinterpret_cast<PFN_vkCreateImage>(dpa("vkCreateImage"));
        vkDestroyImage = reinterpret_cast<PFN_vkDestroyImage>(dpa("vkDestroyImage"));
        vkGetImageMemoryRequirements = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(dpa("vkGetImageMemoryRequirements"));
        vkAllocateMemory = reinterpret_cast<PFN_vkAllocateMemory>(dpa("vkAllocateMemory"));
        vkFreeMemory = reinterpret_cast<PFN_vkFreeMemory>(dpa("vkFreeMemory"));
        vkBindImageMemory = reinterpret_cast<PFN_vkBindImageMemory>(dpa("vkBindImageMemory"));
        vkCreateCommandPool = reinterpret_cast<PFN_vkCreateCommandPool>(dpa("vkCreateCommandPool"));
        vkDestroyCommandPool = reinterpret_cast<PFN_vkDestroyCommandPool>(dpa("vkDestroyCommandPool"));
        vkAllocateCommandBuffers = reinterpret_cast<PFN_vkAllocateCommandBuffers>(dpa("vkAllocateCommandBuffers"));
        vkFreeCommandBuffers = reinterpret_cast<PFN_vkFreeCommandBuffers>(dpa("vkFreeCommandBuffers"));
        vkBeginCommandBuffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(dpa("vkBeginCommandBuffer"));
        vkEndCommandBuffer = reinterpret_cast<PFN_vkEndCommandBuffer>(dpa("vkEndCommandBuffer"));
        vkCmdPipelineBarrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(dpa("vkCmdPipelineBarrier"));
        vkCmdBlitImage = reinterpret_cast<PFN_vkCmdBlitImage>(dpa("vkCmdBlitImage"));
        vkQueueSubmit = reinterpret_cast<PFN_vkQueueSubmit>(dpa("vkQueueSubmit"));
        vkQueuePresentKHR = reinterpret_cast<PFN_vkQueuePresentKHR>(dpa("vkQueuePresentKHR"));
        vkCreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(dpa("vkCreateSemaphore"));
        vkDestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(dpa("vkDestroySemaphore"));
        vkCreateFence = reinterpret_cast<PFN_vkCreateFence>(dpa("vkCreateFence"));
        vkDestroyFence = reinterpret_cast<PFN_vkDestroyFence>(dpa("vkDestroyFence"));
        vkResetFences = reinterpret_cast<PFN_vkResetFences>(dpa("vkResetFences"));
        vkWaitForFences = reinterpret_cast<PFN_vkWaitForFences>(dpa("vkWaitForFences"));
        vkGetMemoryFdKHR = reinterpret_cast<PFN_vkGetMemoryFdKHR>(dpa("vkGetMemoryFdKHR"));
        vkGetSemaphoreFdKHR = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(dpa("vkGetSemaphoreFdKHR"));
        vkAcquireNextImageKHR = reinterpret_cast<PFN_vkAcquireNextImageKHR>(dpa("vkAcquireNextImageKHR"));
        if (config.getInstanceProcAddr) {
            vkGetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
                config.getInstanceProcAddr(config.instance, "vkGetPhysicalDeviceMemoryProperties"));
        }
    }

    void createResources() {
        const VkFormat format = config.hdr ? LSFG_FORMAT_HDR : LSFG_FORMAT;

        sourceImages[0] = createExportableImage(config.extent, format, LSFG_SOURCE_USAGE);
        sourceImages[1] = createExportableImage(config.extent, format, LSFG_SOURCE_USAGE);

        const size_t destCount = config.multiplier > 1 ? config.multiplier - 1 : 1;
        destinationImages.resize(destCount);
        for (size_t i = 0; i < destCount; ++i) {
            destinationImages[i] = createExportableImage(config.extent, format, LSFG_DEST_USAGE);
        }

        createTimelineSemaphore();
    }

    ExportableImage createExportableImage(VkExtent2D extent, VkFormat format,
                                          VkImageUsageFlags usage) {
        ExportableImage out{};

        const VkExternalMemoryImageCreateInfo externalInfo{
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
        };

        const VkImageCreateInfo imageInfo{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = &externalInfo,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = format,
            .extent = {extent.width, extent.height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = usage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };

        VkResult res = vkCreateImage(config.device, &imageInfo, nullptr, &out.image);
        if (res != VK_SUCCESS) throw std::runtime_error("vkCreateImage failed");

        VkMemoryRequirements reqs{};
        vkGetImageMemoryRequirements(config.device, out.image, &reqs);

        uint32_t memTypeIndex = 0;
        {
            VkPhysicalDeviceMemoryProperties props{};
            vkGetPhysicalDeviceMemoryProperties(config.physicalDevice, &props);
            for (uint32_t i = 0; i < props.memoryTypeCount; ++i) {
                if ((reqs.memoryTypeBits & (1u << i)) &&
                    (props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                    memTypeIndex = i;
                    break;
                }
            }
        }

        const VkMemoryDedicatedAllocateInfo dedicatedInfo{
            .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
            .image = out.image,
        };
        const VkExportMemoryAllocateInfo exportInfo{
            .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
            .pNext = &dedicatedInfo,
            .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
        };
        const VkMemoryAllocateInfo allocInfo{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &exportInfo,
            .allocationSize = reqs.size,
            .memoryTypeIndex = memTypeIndex,
        };

        res = vkAllocateMemory(config.device, &allocInfo, nullptr, &out.memory);
        if (res != VK_SUCCESS) throw std::runtime_error("vkAllocateMemory failed");

        res = vkBindImageMemory(config.device, out.image, out.memory, 0);
        if (res != VK_SUCCESS) throw std::runtime_error("vkBindImageMemory failed");

        const VkMemoryGetFdInfoKHR fdInfo{
            .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
            .memory = out.memory,
            .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
        };
        res = vkGetMemoryFdKHR(config.device, &fdInfo, &out.fd);
        if (res != VK_SUCCESS || out.fd < 0) throw std::runtime_error("vkGetMemoryFdKHR failed");

        return out;
    }

    void destroyExportableImage(ExportableImage& img) {
        if (img.image != VK_NULL_HANDLE) {
            vkDestroyImage(config.device, img.image, nullptr);
            img.image = VK_NULL_HANDLE;
        }
        if (img.memory != VK_NULL_HANDLE) {
            vkFreeMemory(config.device, img.memory, nullptr);
            img.memory = VK_NULL_HANDLE;
        }
        if (img.fd >= 0) {
            close(img.fd);
            img.fd = -1;
        }
    }

    void createTimelineSemaphore() {
        const VkSemaphoreTypeCreateInfo typeInfo{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0,
        };
        const VkSemaphoreCreateInfo semInfo{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &typeInfo,
        };
        VkResult res = vkCreateSemaphore(config.device, &semInfo, nullptr, &syncSemaphore);
        if (res != VK_SUCCESS) throw std::runtime_error("vkCreateSemaphore (timeline) failed");

        const VkSemaphoreGetFdInfoKHR fdInfo{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
            .semaphore = syncSemaphore,
            .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
        };
        res = vkGetSemaphoreFdKHR(config.device, &fdInfo, &syncFd);
        if (res != VK_SUCCESS || syncFd < 0) throw std::runtime_error("vkGetSemaphoreFdKHR failed");
    }

    void destroyTimelineSemaphore() {
        if (syncSemaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(config.device, syncSemaphore, nullptr);
            syncSemaphore = VK_NULL_HANDLE;
        }
        if (syncFd >= 0) {
            close(syncFd);
            syncFd = -1;
        }
    }

    void openContext() {
        std::vector<int> destFds;
        for (const auto& img : destinationImages) {
            destFds.push_back(img.fd);
        }

        try {
            context = &backend.openContext(
                {sourceImages[0].fd, sourceImages[1].fd},
                destFds,
                syncFd,
                config.extent.width, config.extent.height,
                config.hdr,
                1.0f / config.flowScale,
                config.performanceMode
            );
            backend::makeLeaking();
        } catch (const std::exception& e) {
            throw std::runtime_error(std::string("openContext failed: ") + e.what());
        }
    }

    void createCommandResources() {
        // Command pool
        const VkCommandPoolCreateInfo poolInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            .queueFamilyIndex = config.queueFamilyIndex,
        };
        VkResult res = vkCreateCommandPool(config.device, &poolInfo, nullptr, &cmdPool);
        if (res != VK_SUCCESS) throw std::runtime_error("vkCreateCommandPool failed");

        // Render command buffer
        const VkCommandBufferAllocateInfo allocInfo{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = cmdPool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        res = vkAllocateCommandBuffers(config.device, &allocInfo, &renderCmdbuf);
        if (res != VK_SUCCESS) throw std::runtime_error("vkAllocateCommandBuffers failed");

        // Render fence
        const VkFenceCreateInfo fenceInfo{
            .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        };
        res = vkCreateFence(config.device, &fenceInfo, nullptr, &renderFence);
        if (res != VK_SUCCESS) throw std::runtime_error("vkCreateFence failed");

        // Render passes (one per destination image)
        renderPasses.resize(destinationImages.size());
        for (size_t i = 0; i < renderPasses.size(); ++i) {
            VkCommandBufferAllocateInfo cbAllocInfo{
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                .commandPool = cmdPool,
                .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                .commandBufferCount = 1,
            };
            res = vkAllocateCommandBuffers(config.device, &cbAllocInfo, &renderPasses[i].commandBuffer);
            if (res != VK_SUCCESS) throw std::runtime_error("vkAllocateCommandBuffers (pass) failed");

            VkSemaphoreCreateInfo semInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            res = vkCreateSemaphore(config.device, &semInfo, nullptr, &renderPasses[i].acquireSemaphore);
            if (res != VK_SUCCESS) throw std::runtime_error("vkCreateSemaphore (acquire) failed");
        }

        // Post-copy semaphores
        const size_t frames = std::max(config.swapchainImages.size(), destinationImages.size() + 2);
        postCopySemaphores.resize(frames);
        for (size_t i = 0; i < frames; ++i) {
            VkSemaphoreCreateInfo semInfo{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            res = vkCreateSemaphore(config.device, &semInfo, nullptr, &postCopySemaphores[i].first);
            if (res != VK_SUCCESS) throw std::runtime_error("vkCreateSemaphore (pcs first) failed");
            res = vkCreateSemaphore(config.device, &semInfo, nullptr, &postCopySemaphores[i].second);
            if (res != VK_SUCCESS) throw std::runtime_error("vkCreateSemaphore (pcs second) failed");
        }
    }

    void destroyCommandResources() {
        for (auto& pcs : postCopySemaphores) {
            if (pcs.first != VK_NULL_HANDLE) {
                vkDestroySemaphore(config.device, pcs.first, nullptr);
                pcs.first = VK_NULL_HANDLE;
            }
            if (pcs.second != VK_NULL_HANDLE) {
                vkDestroySemaphore(config.device, pcs.second, nullptr);
                pcs.second = VK_NULL_HANDLE;
            }
        }
        postCopySemaphores.clear();

        for (auto& pass : renderPasses) {
            if (pass.acquireSemaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(config.device, pass.acquireSemaphore, nullptr);
                pass.acquireSemaphore = VK_NULL_HANDLE;
            }
        }
        renderPasses.clear();

        if (renderFence != VK_NULL_HANDLE) {
            vkDestroyFence(config.device, renderFence, nullptr);
            renderFence = VK_NULL_HANDLE;
        }

        if (renderCmdbuf != VK_NULL_HANDLE && cmdPool != VK_NULL_HANDLE) {
            vkFreeCommandBuffers(config.device, cmdPool, 1, &renderCmdbuf);
            renderCmdbuf = VK_NULL_HANDLE;
        }

        if (cmdPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(config.device, cmdPool, nullptr);
            cmdPool = VK_NULL_HANDLE;
        }
    }

    void destroyResources() {
        for (auto& img : destinationImages) {
            destroyExportableImage(img);
        }
        destinationImages.clear();
        destroyExportableImage(sourceImages[0]);
        destroyExportableImage(sourceImages[1]);
        destroyTimelineSemaphore();
    }

    backend::Instance& backend;
    Config config;
    bool active = true;

    backend::Context* context = nullptr;

    std::array<ExportableImage, 2> sourceImages;
    std::vector<ExportableImage> destinationImages;

    VkSemaphore syncSemaphore = VK_NULL_HANDLE;
    int syncFd = -1;

    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkCommandBuffer renderCmdbuf = VK_NULL_HANDLE;
    VkFence renderFence = VK_NULL_HANDLE;
    std::vector<RenderPass> renderPasses;
    std::vector<PostCopySemaphore> postCopySemaphores;

    uint64_t idx = 1;
    uint64_t fidx = 0;

    // Function pointers
    PFN_vkCreateImage vkCreateImage = nullptr;
    PFN_vkDestroyImage vkDestroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements = nullptr;
    PFN_vkAllocateMemory vkAllocateMemory = nullptr;
    PFN_vkFreeMemory vkFreeMemory = nullptr;
    PFN_vkBindImageMemory vkBindImageMemory = nullptr;
    PFN_vkCreateCommandPool vkCreateCommandPool = nullptr;
    PFN_vkDestroyCommandPool vkDestroyCommandPool = nullptr;
    PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers = nullptr;
    PFN_vkFreeCommandBuffers vkFreeCommandBuffers = nullptr;
    PFN_vkBeginCommandBuffer vkBeginCommandBuffer = nullptr;
    PFN_vkEndCommandBuffer vkEndCommandBuffer = nullptr;
    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier = nullptr;
    PFN_vkCmdBlitImage vkCmdBlitImage = nullptr;
    PFN_vkQueueSubmit vkQueueSubmit = nullptr;
    PFN_vkQueuePresentKHR vkQueuePresentKHR = nullptr;
    PFN_vkCreateSemaphore vkCreateSemaphore = nullptr;
    PFN_vkDestroySemaphore vkDestroySemaphore = nullptr;
    PFN_vkCreateFence vkCreateFence = nullptr;
    PFN_vkDestroyFence vkDestroyFence = nullptr;
    PFN_vkResetFences vkResetFences = nullptr;
    PFN_vkWaitForFences vkWaitForFences = nullptr;
    PFN_vkGetMemoryFdKHR vkGetMemoryFdKHR = nullptr;
    PFN_vkGetSemaphoreFdKHR vkGetSemaphoreFdKHR = nullptr;
    PFN_vkAcquireNextImageKHR vkAcquireNextImageKHR = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties = nullptr;
};

// ---------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------

PresentHelper::PresentHelper(backend::Instance& backend, const Config& config)
    : impl(std::make_unique<Impl>(backend, config)) {}

PresentHelper::~PresentHelper() = default;

VkResult PresentHelper::Present(VkQueue queue, uint32_t imageIndex,
                                const std::vector<VkSemaphore>& waitSemaphores,
                                void* presentNextChain) {
    return impl->Present(queue, imageIndex, waitSemaphores, presentNextChain);
}

bool PresentHelper::IsActive() const {
    return impl->IsActive();
}

} // namespace lsfgvk
