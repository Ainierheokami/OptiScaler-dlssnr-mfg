#include "pch.h"

#include "DlssNr_Guide_Vk.h"
#include "precompile/dlssnr_guide_depth_Shader_Vk.h"
#include "precompile/dlssnr_guide_motion_Shader_Vk.h"

#include <algorithm>
#include <cstring>
#include <vector>

DlssNr_Guide_Vk::DlssNr_Guide_Vk(std::string name, VkDevice device, VkPhysicalDevice physicalDevice)
    : Shader_Vk(std::move(name), device, physicalDevice)
{
    if (device == VK_NULL_HANDLE || physicalDevice == VK_NULL_HANDLE)
    {
        LOG_ERROR("DLSS-NR Vulkan guide pass: no device");
        return;
    }

    _maxFramesInFlight = kSlots;
    CreateSampler(VK_FILTER_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);

    VkPhysicalDeviceProperties properties {};
    vkGetPhysicalDeviceProperties(_physicalDevice, &properties);
    const VkDeviceSize alignment = std::max<VkDeviceSize>(properties.limits.minUniformBufferOffsetAlignment, 1);
    _slotStride = ((sizeof(DlssNrGuideUpscaleConstants) + alignment - 1) / alignment) * alignment;

    if (!CreateBufferResource(_device, _physicalDevice, &_constantBuffer, &_constantBufferMemory,
                              _slotStride * kSlots, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
    {
        LOG_ERROR("DLSS-NR Vulkan guide pass: could not allocate the constant ring");
        return;
    }

    if (vkMapMemory(_device, _constantBufferMemory, 0, _slotStride * kSlots, 0, &_mappedConstantBuffer) != VK_SUCCESS)
    {
        LOG_ERROR("DLSS-NR Vulkan guide pass: could not map the constant ring");
        return;
    }

    CreateLayouts({ CreateBinding(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),
                    CreateBinding(1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
                    CreateBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE) });

    CreateDescriptorPool({ { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSlots },
                           { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSlots },
                           { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSlots } },
                         kSlots);
    CreateDescriptorSets(_descriptorSetLayout, _descriptorPool, _descriptorSets);

    if (_descriptorSets.size() < kSlots)
    {
        LOG_ERROR("DLSS-NR Vulkan guide pass: expected {} descriptor sets, got {}", kSlots, _descriptorSets.size());
        return;
    }

    const std::vector<char> depthShader(dlssnr_guide_depth_spv,
                                        dlssnr_guide_depth_spv + sizeof(dlssnr_guide_depth_spv));
    const std::vector<char> motionShader(dlssnr_guide_motion_spv,
                                         dlssnr_guide_motion_spv + sizeof(dlssnr_guide_motion_spv));

    if (!CreateComputePipeline(_device, _pipelineLayout, &_pipeline, depthShader) ||
        !CreateComputePipeline(_device, _pipelineLayout, &_motionPipeline, motionShader))
    {
        LOG_ERROR("DLSS-NR Vulkan guide pass: could not create the compute pipelines");
        return;
    }

    _init = true;
    LOG_INFO("DLSS-NR Vulkan guide pass up: {} constant slots, stride {}", kSlots, (uint64_t) _slotStride);
}

DlssNr_Guide_Vk::~DlssNr_Guide_Vk()
{
    if (_device != VK_NULL_HANDLE && _motionPipeline != VK_NULL_HANDLE)
        vkDestroyPipeline(_device, _motionPipeline, nullptr);
    _motionPipeline = VK_NULL_HANDLE;
}

void DlssNr_Guide_Vk::WriteDescriptors(VkDescriptorSet set, VkDeviceSize constantOffset, VkImageView source,
                                       VkImageView target, VkImageLayout sourceLayout)
{
    VkDescriptorBufferInfo constantInfo { _constantBuffer, constantOffset, sizeof(DlssNrGuideUpscaleConstants) };
    VkDescriptorImageInfo sourceInfo { _textureSampler, source, sourceLayout };
    VkDescriptorImageInfo targetInfo { VK_NULL_HANDLE, target, VK_IMAGE_LAYOUT_GENERAL };

    const VkWriteDescriptorSet writes[] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
          nullptr, &constantInfo, nullptr },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
          &sourceInfo, nullptr, nullptr },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
          &targetInfo, nullptr, nullptr },
    };

    vkUpdateDescriptorSets(_device, static_cast<uint32_t>(std::size(writes)), writes, 0, nullptr);
}

bool DlssNr_Guide_Vk::Dispatch(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants,
                               VkImageView source, VkImageView target, VkPipeline pipeline,
                               VkImageLayout sourceLayout)
{
    if (!CanRender() || pipeline == VK_NULL_HANDLE || cmd == VK_NULL_HANDLE || source == VK_NULL_HANDLE ||
        target == VK_NULL_HANDLE || _mappedConstantBuffer == nullptr || _descriptorSets.size() < kSlots)
        return false;

    const uint32_t slot = _slot;
    _slot = (_slot + 1) % kSlots;
    const VkDeviceSize offset = _slotStride * slot;
    std::memcpy(static_cast<char*>(_mappedConstantBuffer) + offset, &constants, sizeof(constants));
    WriteDescriptors(_descriptorSets[slot], offset, source, target, sourceLayout);

    // The game may have produced the guide as a transfer, attachment, or previous shader write.
    // Make the read dependency explicit before sampling it; the caller owns the image layout.
    VkMemoryBarrier before {};
    before.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    before.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                         &before, 0, nullptr, 0, nullptr);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, _pipelineLayout, 0, 1, &_descriptorSets[slot], 0,
                            nullptr);
    vkCmdDispatch(cmd, (constants.TargetWidth + 7) / 8, (constants.TargetHeight + 7) / 8, 1);

    VkMemoryBarrier barrier {};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
                         &barrier, 0, nullptr, 0, nullptr);
    return true;
}

bool DlssNr_Guide_Vk::DispatchDepth(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants,
                                    VkImageView source, VkImageView target, VkImageLayout sourceLayout)
{
    return Dispatch(cmd, constants, source, target, _pipeline, sourceLayout);
}

bool DlssNr_Guide_Vk::DispatchMotion(VkCommandBuffer cmd, const DlssNrGuideUpscaleConstants& constants,
                                     VkImageView source, VkImageView target, VkImageLayout sourceLayout)
{
    return Dispatch(cmd, constants, source, target, _motionPipeline, sourceLayout);
}
