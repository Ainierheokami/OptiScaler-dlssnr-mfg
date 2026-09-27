#pragma once

#include <shaders/Shader_Vk.h>
#include "DlssNr_Common.h"

// Vulkan implementation of strategy B: explicitly resample post-SR depth and motion guides to the
// model/output extent. The two typed pipelines share one descriptor layout and a ring of constant
// and descriptor slots so depth and motion dispatches recorded on the same command buffer cannot
// overwrite one another before the GPU consumes them.
class DlssNr_Guide_Vk : public Shader_Vk
{
    static constexpr uint32_t kDispatchesPerFrame = 2;
    static constexpr uint32_t kFramesInFlight = 3;
    static constexpr uint32_t kSlots = kDispatchesPerFrame * kFramesInFlight;

    VkPipeline _motionPipeline = VK_NULL_HANDLE;
    VkDeviceSize _slotStride = 0;
    uint32_t _slot = 0;

    bool Dispatch(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants, VkImageView source,
                  VkImageView target, VkPipeline pipeline, VkImageLayout sourceLayout);
    void WriteDescriptors(VkDescriptorSet set, VkDeviceSize constantOffset, VkImageView source,
                          VkImageView target, VkImageLayout sourceLayout);

  public:
    DlssNr_Guide_Vk(std::string name, VkDevice device, VkPhysicalDevice physicalDevice);
    ~DlssNr_Guide_Vk() override;

    bool DispatchDepth(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants, VkImageView source,
                       VkImageView target,
                       VkImageLayout sourceLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    bool DispatchMotion(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants, VkImageView source,
                        VkImageView target,
                        VkImageLayout sourceLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
};
