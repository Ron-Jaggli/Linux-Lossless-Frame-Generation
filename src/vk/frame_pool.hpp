#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>

#include <vulkan/vulkan.h>

namespace lsfg::vk {

class Context;

// Triple-buffered pool of GPU images that decouples the capture thread
// (writer) from the render thread (reader). Published images are always in
// TRANSFER_SRC_OPTIMAL layout. Later milestones hang duplicate detection and
// frame interpolation off this same pool.
class FramePool {
public:
    struct ReadLease {
        int index = -1;
        VkImage image = VK_NULL_HANDLE;
        uint32_t width = 0, height = 0;
        uint64_t seq = 0;
        double t_capture = 0.0;
        bool scene_cut = false; // frame differs drastically from the previous
    };

    bool create(Context& ctx, VkFormat format, uint32_t width, uint32_t height);
    // Recreate for a new source size/format. Blocks until the reader has
    // released its lease. Writer-thread only.
    bool recreate(VkFormat format, uint32_t width, uint32_t height);
    void destroy();

    // Writer side (capture thread). acquireWrite never blocks: with three
    // slots there is always one that is neither published nor being read.
    int acquireWrite();
    VkImage image(int index) const { return slots_[index].image; }
    void publish(int index, uint64_t seq, double t_capture, bool scene_cut);

    // Reader side (render thread). Returns the latest published frame, or
    // an empty lease (index == -1) when nothing has been published yet.
    ReadLease acquireRead();
    void releaseRead(const ReadLease& lease);

    VkFormat format() const { return format_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    uint64_t latestSeq();
    bool valid() const { return width_ > 0; }

private:
    struct Slot {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint64_t seq = 0;
        double t_capture = 0.0;
        bool scene_cut = false;
    };

    void destroySlotsLocked();
    bool createSlotsLocked(VkFormat format, uint32_t width, uint32_t height);

    Context* ctx_ = nullptr;
    Slot slots_[3];
    int latest_ = -1;
    int reading_ = -1;
    std::mutex mutex_;
    std::condition_variable reader_done_;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    uint32_t width_ = 0, height_ = 0;
};

} // namespace lsfg::vk
