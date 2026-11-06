#pragma once

#include "common/types.h"
#include "gs/vulkan/vulkan_context.h"

#include <span>

struct GsUpload;

// The GS's 4 MB of local memory on the GPU, in its own page, block and column arrangement, so
// that shaders read and write it as the GS does and every format's view of it agrees.
class GpuVram {
public:
    explicit GpuVram(VulkanContext& context);
    ~GpuVram();

    GpuVram(const GpuVram&) = delete;
    GpuVram& operator=(const GpuVram&) = delete;

    // Writes an upload's pixels, swizzled on the GPU.
    void upload(const GsUpload& upload);

    // Copies the whole of VRAM to or from the host, as a snapshot or a readback needs.
    void read(std::span<u8> into);
    void write(std::span<const u8> from);

    VkBuffer buffer() const { return vram_.buffer; }

private:
    void grow_pixels(std::size_t count);

    VulkanContext& context_;
    VulkanBuffer vram_;
    VulkanBuffer staging_; // Host-visible, as large as VRAM, for whole copies
    VulkanBuffer pixels_;  // Host-visible, an upload's pixels
    VulkanBuffer tables_;  // Every format's page table, one after another
    VulkanContext::Pipeline upload_pipeline_;
    VkDescriptorSet upload_set_ = VK_NULL_HANDLE;
};
