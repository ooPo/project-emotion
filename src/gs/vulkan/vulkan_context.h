#pragma once

#include "common/types.h"

#include <array>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vulkan/vulkan.h>

// A Vulkan device with one queue for compute and transfers, which the GPU GS draws through. It
// talks to the loader directly. PS2EMU_VULKAN_DEVICE picks a device whose name contains it,
// such as "llvmpipe" for Mesa's lavapipe, which runs on the CPU; otherwise a discrete GPU comes
// first, then an integrated one, then anything else. PS2EMU_VULKAN_VALIDATION=1 turns on the
// validation layers.
class VulkanContext {
public:
    // A context on the chosen device, or nothing when there's no Vulkan device to use.
    static std::unique_ptr<VulkanContext> create();
    // The same, on a device whose name contains `wanted`, or the preferred one if it's empty.
    static std::unique_ptr<VulkanContext> create(std::string_view wanted);
    ~VulkanContext();

    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;

    VkDevice device() const { return device_; }
    VkPhysicalDevice physical_device() const { return physical_device_; }
    const std::string& device_name() const { return device_name_; }

    // A memory type with these properties among those `type_bits` allows.
    u32 memory_type(u32 type_bits, VkMemoryPropertyFlags properties) const;

    // The command buffer being recorded, begun if it isn't yet. Nothing in it runs until it's
    // kicked off or submitted.
    VkCommandBuffer recording();

    // Starts what's recorded running, without waiting for it, so the GPU works while the host
    // goes on. Commands run in the order recorded, whichever buffer they're in.
    void kick();

    // Runs everything recorded, and waits for all of it to finish.
    void submit();

    // Starts what's recorded running, as kick() does, and returns a ticket for it: finished()
    // says whether that and everything before it has finished, and wait() waits for it.
    u64 kick_with_ticket();
    bool finished(u64 ticket);
    void wait(u64 ticket);

    // Records more commands, then runs everything recorded and waits.
    template <typename Record> void run(Record&& record) {
        record(recording());
        submit();
    }

    // A compute pipeline from SPIR-V, with storage buffers at bindings 0 to `buffers - 1` and
    // `push_bytes` of push constants. What the driver compiles is kept in the user's cache
    // folder, in ps2emu/pipelines, and used again by the next context on the same device and
    // driver; PS2EMU_PIPELINE_CACHE names another folder, or none if it's empty.
    struct Pipeline {
        VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        VkPipeline pipeline = VK_NULL_HANDLE;
    };
    Pipeline make_pipeline(std::span<const u32> spirv, u32 buffers, u32 push_bytes) const;
    void destroy(Pipeline& pipeline) const;

    VkDescriptorPool descriptor_pool() const { return descriptor_pool_; }

private:
    VulkanContext() = default;
    void wait_for(std::size_t slot);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    u32 queue_family_ = 0;
    VkCommandPool command_pool_ = VK_NULL_HANDLE;
    // Command buffers in turn, each with a fence: one recording, others running, the rest free.
    static constexpr std::size_t slots = 16;
    std::array<VkCommandBuffer, slots> buffers_{};
    std::array<VkFence, slots> fences_{};
    std::array<bool, slots> running_{};
    std::size_t next_ = 0;               // The slot to record into next, in turn
    u64 kicks_ = 0;                      // Buffers started so far, which number the tickets
    std::array<u64, slots> ticket_of_{}; // Which kick each slot last ran
    bool recording_ = false;
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_{};
    std::string device_name_;
};

// Thrown when a Vulkan call fails.
class VulkanError : public std::runtime_error {
public:
    VulkanError(const char* what, VkResult result)
        : std::runtime_error{std::string{what} + " failed: " + std::to_string(result)} {}
};

inline void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        throw VulkanError{what, result};
    }
}

// A buffer with its own memory.
struct VulkanBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
    void* mapped = nullptr; // Set for host-visible buffers

    static VulkanBuffer make(const VulkanContext& context, VkDeviceSize size,
                             VkBufferUsageFlags usage, VkMemoryPropertyFlags properties);
    void destroy(const VulkanContext& context);

    // For host memory that may not be coherent: makes what the GPU wrote visible to reads.
    void invalidate(const VulkanContext& context) const;
};
