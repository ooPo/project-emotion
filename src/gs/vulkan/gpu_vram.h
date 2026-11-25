#pragma once

#include "common/types.h"
#include "gs/display.h"
#include "gs/gs_renderer.h"
#include "gs/vulkan/vulkan_context.h"

#include <array>
#include <span>
#include <vector>

struct GpuPrimitive;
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

    // Draws primitives, in order, each reading the CLUT its clut_index picks from `cluts`. They
    // must not draw where another of them reads or writes through a different buffer, or where
    // one of them reads as a texture, which batches of the GS's draws never do. Where `slots`
    // has an entry other than no_slot, that CLUT is the one in the pool's slot instead.
    void draw(std::span<const GpuPrimitive> primitives, std::span<const GsClut> cluts = {},
              std::span<const u32> slots = {});

    // CLUTs that live on the GPU, loaded from pages the GPU has drawn without bringing them back.
    // load_clut() fills a slot of the pool, after everything recorded so far, as load_gs_clut()
    // would with TEX0 and TEXCLUT: a 4-bit load's other entries come from slot `from`, or from
    // `from_cpu` if that's no_slot. read_cluts() copies slots back to the CPU, waiting.
    static constexpr u32 clut_slots = 1024;
    static constexpr u32 no_slot = ~u32{0};
    void load_clut(u32 slot, u64 tex0, u64 texclut, u32 from, const GsClut& from_cpu);
    void read_cluts(std::span<const u32> slots, std::span<GsClut* const> into);

    // Copies the whole of VRAM to or from the host, as a snapshot or a readback needs.
    void read(std::span<u8> into);
    void write(std::span<const u8> from);

    // Copies just these pages to the host, into the same places in `into`, or from the host.
    void read_pages(const VramPages& pages, std::span<u8> into);
    void write_pages(const VramPages& pages, std::span<const u8> from);

    VkBuffer buffer() const { return vram_.buffer; }

    // Starts copying these pages back to the host, after everything recorded so far, without
    // waiting, and returns which of the reads in flight it is; there are `reads_in_flight` at
    // most, so one must be taken before another can start. read_landed() says whether it has
    // come back, and take_read() copies its pages into the same places in `into`, waiting for it
    // first if need be, which frees it.
    static constexpr std::size_t reads_in_flight = 4;
    std::size_t start_read(const VramPages& pages);
    bool read_landed(std::size_t read);
    void take_read(std::size_t read, std::span<u8> into);

    // Copies these pages aside, after everything recorded so far, for a primitive that samples
    // its own targets to read its texture from.
    void snapshot(const VramPages& pages);

    // Runs everything recorded so far, and waits. Uploads and draws only record, until this,
    // kick(), or anything that reads or writes VRAM from the host, runs them.
    void submit() { context_.submit(); }

    // Starts everything recorded so far running, without waiting for it.
    void kick() { context_.kick(); }

private:
    // Host memory that recorded commands read, filled from the start after each submit.
    struct Arena {
        VulkanBuffer buffer;
        std::size_t used = 0;
    };

    // Makes room in each arena for an operation: runs what's recorded and starts the arenas over
    // if any lacks it, and grows any that still do. Then takes the room, returning where each
    // part starts.
    std::array<std::size_t, 5> take(const std::array<std::size_t, 5>& bytes);
    void write_descriptors();

    VulkanContext& context_;
    VulkanBuffer vram_;
    VulkanBuffer snapshot_; // The pages a primitive that samples its own targets reads
    VulkanBuffer staging_;  // Host-visible, as large as VRAM, for copies to the GPU
    VulkanBuffer readback_; // The same, cached, for copies back, which the CPU reads
    struct Read {
        VulkanBuffer buffer; // Like readback_, made when first needed
        VramPages pages;
        u64 ticket = 0;
        bool busy = false;
    };
    std::array<Read, reads_in_flight> reads_;
    VulkanBuffer tables_;   // Every format's page table, one after another
    VulkanBuffer formats_;  // Where each format's table starts, and its shape
    // Upload pixels, primitives, CLUTs, tiles and tile lists, in that order.
    std::array<Arena, 5> arenas_;
    VulkanContext::Pipeline upload_pipeline_;
    VkDescriptorSet upload_set_ = VK_NULL_HANDLE;
    VulkanContext::Pipeline draw_pipeline_;
    VkDescriptorSet draw_set_ = VK_NULL_HANDLE;
    VulkanBuffer clut_pool_; // clut_slots CLUTs of 256 entries
    VulkanContext::Pipeline clut_pipeline_;
    VkDescriptorSet clut_set_ = VK_NULL_HANDLE;

    std::vector<std::vector<u32>> tile_lists_ = std::vector<std::vector<u32>>(128 * 128);
    std::vector<u32> touched_tiles_;
    std::vector<u32> tile_indices_;
    std::vector<std::array<u32, 4>> tiles_;
};
