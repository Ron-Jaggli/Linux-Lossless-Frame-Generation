#pragma once

#include <cstdint>

#include <vulkan/vulkan.h>

namespace lsfg {
namespace vk {
class Context;
}

namespace fx {

// Anime4K-style upscale/enhance pass. Copies the incoming frame into a
// sampled image, runs the compute shader into a storage image at the output
// resolution, and hands that back for presentation.
class Upscaler {
public:
    bool init(vk::Context& ctx);
    void destroy(vk::Context& ctx);

    // (Re)allocate for a given source/destination size. Safe to call when the
    // sizes are unchanged (no-op).
    bool resize(vk::Context& ctx, uint32_t src_w, uint32_t src_h,
                uint32_t dst_w, uint32_t dst_h);

    // Runs the pass. `src` must be in TRANSFER_SRC_OPTIMAL. On success the
    // result image (TRANSFER_SRC_OPTIMAL) is returned via out_image.
    bool run(vk::Context& ctx, VkImage src, uint32_t src_w, uint32_t src_h,
             VkImage& out_image, uint32_t& out_w, uint32_t& out_h);

    void setStrength(float s) { strength_ = s; }
    void setSharpness(float s) { sharpness_ = s; }
    bool ready() const { return pipeline_ != VK_NULL_HANDLE; }

private:
    bool createPipeline(vk::Context& ctx);
    void destroySizedResources(vk::Context& ctx);

    VkShaderModule shader_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool_ = VK_NULL_HANDLE;
    VkDescriptorSet desc_set_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;

    // sized resources
    VkImage in_image_ = VK_NULL_HANDLE;
    VkDeviceMemory in_mem_ = VK_NULL_HANDLE;
    VkImageView in_view_ = VK_NULL_HANDLE;
    VkImage out_image_ = VK_NULL_HANDLE;
    VkDeviceMemory out_mem_ = VK_NULL_HANDLE;
    VkImageView out_view_ = VK_NULL_HANDLE;
    uint32_t src_w_ = 0, src_h_ = 0, dst_w_ = 0, dst_h_ = 0;
    bool out_initialized_ = false;

    float strength_ = 0.4f;
    float sharpness_ = 0.35f;
};

} // namespace fx
} // namespace lsfg
