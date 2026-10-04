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
    // Eight, not three. A descriptor set rewritten while a submitted (or recorded, not yet
    // submitted) command buffer still uses it is undefined behaviour and on NVIDIA can lose the
    // device. Streamline, Reflex and engine render-ahead can keep more than three frames in
    // flight; a Vulkan device loss about a second after NR started was the symptom.
    static constexpr uint32_t kFramesInFlight = 8;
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
