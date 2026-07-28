#include "fx/upscaler.hpp"

#include "log.hpp"
#include "vk/context.hpp"

#include <cstring>
#include <vector>

// Generated at build time from shaders/anime4k.comp by glslangValidator.
#include "anime4k_comp_spv.h"

namespace lsfg::fx {

static const char* TAG = "upscale";

struct PushConstants {
    float src_size[2];
    float dst_size[2];
    float strength;
    float sharpness;
};

bool Upscaler::init(vk::Context& ctx) {
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = sizeof(kAnime4kCompSpv);
    smci.pCode = reinterpret_cast<const uint32_t*>(kAnime4kCompSpv);
    if (vkCreateShaderModule(ctx.device, &smci, nullptr, &shader_) != VK_SUCCESS) {
        logError(TAG, "vkCreateShaderModule failed");
        return false;
    }

    VkDescriptorSetLayoutBinding binds[2]{};
    binds[0].binding = 0;
    binds[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binds[0].descriptorCount = 1;
    binds[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    binds[1].binding = 1;
    binds[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    binds[1].descriptorCount = 1;
    binds[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 2;
    dslci.pBindings = binds;
    if (vkCreateDescriptorSetLayout(ctx.device, &dslci, nullptr, &set_layout_) !=
        VK_SUCCESS)
        return false;

    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                            sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo plci{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &set_layout_;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(ctx.device, &plci, nullptr, &pipe_layout_) !=
        VK_SUCCESS)
        return false;

    if (!createPipeline(ctx))
        return false;

    VkDescriptorPoolSize sizes[2]{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo dpci{
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 1;
    dpci.poolSizeCount = 2;
    dpci.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(ctx.device, &dpci, nullptr, &desc_pool_) !=
        VK_SUCCESS)
        return false;
    VkDescriptorSetAllocateInfo dsai{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = desc_pool_;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &set_layout_;
    if (vkAllocateDescriptorSets(ctx.device, &dsai, &desc_set_) != VK_SUCCESS)
        return false;

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(ctx.device, &sci, nullptr, &sampler_) != VK_SUCCESS)
        return false;

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = ctx.queue_family;
    if (vkCreateCommandPool(ctx.device, &cpci, nullptr, &cmd_pool_) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo cbai{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = cmd_pool_;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(ctx.device, &cbai, &cmd_) != VK_SUCCESS)
        return false;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(ctx.device, &fci, nullptr, &fence_) != VK_SUCCESS)
        return false;

    logInfo(TAG, "Anime4K upscaler ready");
    return true;
}

bool Upscaler::createPipeline(vk::Context& ctx) {
    VkPipelineShaderStageCreateInfo stage{
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = shader_;
    stage.pName = "main";
    VkComputePipelineCreateInfo cpci{
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = stage;
    cpci.layout = pipe_layout_;
    if (vkCreateComputePipelines(ctx.device, VK_NULL_HANDLE, 1, &cpci, nullptr,
                                 &pipeline_) != VK_SUCCESS) {
        logError(TAG, "vkCreateComputePipelines failed");
        return false;
    }
    return true;
}

static bool makeImage(vk::Context& ctx, uint32_t w, uint32_t h,
                      VkImageUsageFlags usage, VkImage& img,
                      VkDeviceMemory& mem, VkImageView& view) {
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_R8G8B8A8_UNORM;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx.device, &ici, nullptr, &img) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(ctx.device, img, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex =
        ctx.findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mai.memoryTypeIndex == UINT32_MAX ||
        vkAllocateMemory(ctx.device, &mai, nullptr, &mem) != VK_SUCCESS ||
        vkBindImageMemory(ctx.device, img, mem, 0) != VK_SUCCESS)
        return false;
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = VK_FORMAT_R8G8B8A8_UNORM;
    vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return vkCreateImageView(ctx.device, &vci, nullptr, &view) == VK_SUCCESS;
}

void Upscaler::destroySizedResources(vk::Context& ctx) {
    if (in_view_) vkDestroyImageView(ctx.device, in_view_, nullptr);
    if (in_image_) vkDestroyImage(ctx.device, in_image_, nullptr);
    if (in_mem_) vkFreeMemory(ctx.device, in_mem_, nullptr);
    if (out_view_) vkDestroyImageView(ctx.device, out_view_, nullptr);
    if (out_image_) vkDestroyImage(ctx.device, out_image_, nullptr);
    if (out_mem_) vkFreeMemory(ctx.device, out_mem_, nullptr);
    in_view_ = VK_NULL_HANDLE; in_image_ = VK_NULL_HANDLE; in_mem_ = VK_NULL_HANDLE;
    out_view_ = VK_NULL_HANDLE; out_image_ = VK_NULL_HANDLE; out_mem_ = VK_NULL_HANDLE;
    out_initialized_ = false;
}

bool Upscaler::resize(vk::Context& ctx, uint32_t src_w, uint32_t src_h,
                      uint32_t dst_w, uint32_t dst_h) {
    if (src_w == src_w_ && src_h == src_h_ && dst_w == dst_w_ && dst_h == dst_h_)
        return true;
    vkDeviceWaitIdle(ctx.device);
    destroySizedResources(ctx);

    if (!makeImage(ctx, src_w, src_h,
                   VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                   in_image_, in_mem_, in_view_))
        return false;
    if (!makeImage(ctx, dst_w, dst_h,
                   VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                   out_image_, out_mem_, out_view_))
        return false;

    VkDescriptorImageInfo in_info{sampler_, in_view_,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo out_info{VK_NULL_HANDLE, out_view_,
                                   VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = desc_set_;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &in_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = desc_set_;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &out_info;
    vkUpdateDescriptorSets(ctx.device, 2, writes, 0, nullptr);

    src_w_ = src_w; src_h_ = src_h; dst_w_ = dst_w; dst_h_ = dst_h;
    logInfo(TAG, "upscale %ux%u -> %ux%u", src_w, src_h, dst_w, dst_h);
    return true;
}

bool Upscaler::run(vk::Context& ctx, VkImage src, uint32_t src_w, uint32_t src_h,
                   VkImage& out_image, uint32_t& out_w, uint32_t& out_h) {
    if (!ready() || !in_image_ || src_w != src_w_ || src_h != src_h_)
        return false;

    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_, &bi);

    auto barrier = [&](VkImage img, VkImageLayout from, VkImageLayout to,
                       VkAccessFlags sa, VkAccessFlags da,
                       VkPipelineStageFlags ss, VkPipelineStageFlags ds) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = sa;
        b.dstAccessMask = da;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd_, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    // copy source -> sampled input
    barrier(in_image_, VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    // Blit, not copy: the captured frame is typically B8G8R8A8 while our
    // working images are R8G8B8A8. vkCmdCopyImage moves raw bits (swapping red
    // and blue); vkCmdBlitImage converts between formats correctly.
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {int32_t(src_w), int32_t(src_h), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = {int32_t(src_w), int32_t(src_h), 1};
    vkCmdBlitImage(cmd_, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, in_image_,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                   VK_FILTER_NEAREST);
    barrier(in_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    barrier(out_image_,
            out_initialized_ ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                             : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_COMPUTE, pipe_layout_,
                            0, 1, &desc_set_, 0, nullptr);
    PushConstants pc{};
    pc.src_size[0] = float(src_w_);
    pc.src_size[1] = float(src_h_);
    pc.dst_size[0] = float(dst_w_);
    pc.dst_size[1] = float(dst_h_);
    pc.strength = strength_;
    pc.sharpness = sharpness_;
    vkCmdPushConstants(cmd_, pipe_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                       sizeof(pc), &pc);
    vkCmdDispatch(cmd_, (dst_w_ + 7) / 8, (dst_h_ + 7) / 8, 1);

    barrier(out_image_, VK_IMAGE_LAYOUT_GENERAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT);
    vkEndCommandBuffer(cmd_);

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    {
        std::lock_guard lock(ctx.queue_mutex);
        if (vkQueueSubmit(ctx.queue, 1, &si, fence_) != VK_SUCCESS)
            return false;
    }
    vkWaitForFences(ctx.device, 1, &fence_, VK_TRUE, UINT64_MAX);
    vkResetFences(ctx.device, 1, &fence_);

    out_initialized_ = true;
    out_image = out_image_;
    out_w = dst_w_;
    out_h = dst_h_;
    return true;
}

void Upscaler::destroy(vk::Context& ctx) {
    if (!ctx.device)
        return;
    vkDeviceWaitIdle(ctx.device);
    destroySizedResources(ctx);
    if (fence_) vkDestroyFence(ctx.device, fence_, nullptr);
    if (cmd_pool_) vkDestroyCommandPool(ctx.device, cmd_pool_, nullptr);
    if (sampler_) vkDestroySampler(ctx.device, sampler_, nullptr);
    if (desc_pool_) vkDestroyDescriptorPool(ctx.device, desc_pool_, nullptr);
    if (pipeline_) vkDestroyPipeline(ctx.device, pipeline_, nullptr);
    if (pipe_layout_) vkDestroyPipelineLayout(ctx.device, pipe_layout_, nullptr);
    if (set_layout_)
        vkDestroyDescriptorSetLayout(ctx.device, set_layout_, nullptr);
    if (shader_) vkDestroyShaderModule(ctx.device, shader_, nullptr);
    fence_ = VK_NULL_HANDLE; cmd_pool_ = VK_NULL_HANDLE;
    sampler_ = VK_NULL_HANDLE; desc_pool_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE; pipe_layout_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE; shader_ = VK_NULL_HANDLE;
}

} // namespace lsfg::fx
