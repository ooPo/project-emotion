#include "gs/vulkan/gpu_vram.h"

#include "common/bits.h"
#include "gs/draw_thread.h"
#include "gs/vram.h"
#include "gs/vulkan/gpu_primitive.h"
#include "gs/vulkan/shaders/clut.h"
#include "gs/vulkan/shaders/draw.h"
#include "gs/vulkan/shaders/upload.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {

constexpr std::array all_formats{Psm::Ct32, Psm::Ct24, Psm::Ct16, Psm::Ct16s, Psm::T8,
                                 Psm::T4,   Psm::T8h,  Psm::T4hl, Psm::T4hh,  Psm::Z32,
                                 Psm::Z24,  Psm::Z16,  Psm::Z16s};

// Matches the shader's push constants.
struct UploadConstants {
    u32 psm;
    u32 base;
    u32 pages_per_row;
    u32 left;
    u32 top;
    u32 columns;
    u32 first;
    u32 count;
    u32 table;
    u32 x_mask;
    u32 y_mask;
    u32 x_shift;
    u32 y_shift;
    u32 pixel_base; // Where its pixels start in the pixel arena
};

// Matches the draw shader's push constants.
struct ClutConstants {
    u32 slot;
    u32 psm;
    u32 base;
    u32 width;
    u32 four_bit;
    u32 offset;
    u32 csm2;
    u32 x;
    u32 y;
};

constexpr VkDeviceSize clut_bytes = sizeof(GsClut);

struct DrawConstants {
    u32 primitive_base;
    u32 clut_base;
    u32 tile_base;
    u32 index_base;
    u32 tall;
};

// Matches the draw shader's Format.
struct FormatInfo {
    u32 table;
    u32 x_mask;
    u32 y_mask;
    u32 x_shift;
    u32 y_shift;
    u32 row_shift;
};

constexpr VkBufferUsageFlags storage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                       VK_BUFFER_USAGE_TRANSFER_DST_BIT;
constexpr VkMemoryPropertyFlags host =
    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

enum ArenaKind : std::size_t { pixels = 0, primitives = 1, cluts = 2, tiles = 3, indices = 4 };
constexpr std::array<std::size_t, 5> first_sizes{32 << 20, 16 << 20, 1 << 20, 4 << 20, 16 << 20};

// Where each format's table starts among all of them, in entries.
std::array<u32, 64> table_starts{};

std::vector<u32> all_tables() {
    std::vector<u32> entries;
    for (const Psm psm : all_formats) {
        table_starts[static_cast<u8>(psm)] = static_cast<u32>(entries.size());
        const VramPageTable& table = vram_page_table(psm);
        entries.insert(entries.end(), table.offsets.begin(), table.offsets.end());
    }
    return entries;
}

void barrier(VkCommandBuffer commands) {
    const VkMemoryBarrier memory{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                         VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(commands,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         1, &memory, 0, nullptr, 0, nullptr);
}

} // namespace

GpuVram::GpuVram(VulkanContext& context) : context_{context} {
    vram_ = VulkanBuffer::make(context_, Vram::size, storage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    snapshot_ =
        VulkanBuffer::make(context_, Vram::size, storage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    staging_ = VulkanBuffer::make(context_, Vram::size, storage, host);
    readback_ = VulkanBuffer::make(context_, Vram::size, storage,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_CACHED_BIT);

    const std::vector<u32> entries = all_tables();
    tables_ = VulkanBuffer::make(context_, entries.size() * sizeof(u32), storage, host);
    std::memcpy(tables_.mapped, entries.data(), entries.size() * sizeof(u32));

    std::array<FormatInfo, 64> formats{};
    for (const Psm psm : all_formats) {
        const VramPageTable& table = vram_page_table(psm);
        formats[static_cast<u8>(psm)] = {table_starts[static_cast<u8>(psm)],
                                         table.x_mask,
                                         table.y_mask,
                                         table.x_shift,
                                         table.y_shift,
                                         table.row_shift};
    }
    formats_ = VulkanBuffer::make(context_, sizeof(formats), storage, host);
    std::memcpy(formats_.mapped, formats.data(), sizeof(formats));
    for (std::size_t kind = 0; kind < arenas_.size(); ++kind) {
        arenas_[kind].buffer = VulkanBuffer::make(context_, first_sizes[kind], storage, host);
    }

    const auto allocate_set = [&](const VulkanContext::Pipeline& pipeline) {
        VkDescriptorSetAllocateInfo allocate{.sType =
                                                 VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                             .descriptorPool = context_.descriptor_pool(),
                                             .descriptorSetCount = 1,
                                             .pSetLayouts = &pipeline.set_layout};
        VkDescriptorSet set = VK_NULL_HANDLE;
        check(vkAllocateDescriptorSets(context_.device(), &allocate, &set),
              "vkAllocateDescriptorSets");
        return set;
    };
    upload_pipeline_ = context_.make_pipeline(upload_spirv, 3, sizeof(UploadConstants));
    upload_set_ = allocate_set(upload_pipeline_);
    draw_pipeline_ = context_.make_pipeline(draw_spirv, 8, sizeof(DrawConstants));
    draw_set_ = allocate_set(draw_pipeline_);
    clut_pool_ = VulkanBuffer::make(context_, clut_slots * clut_bytes, storage,
                                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    clut_pipeline_ = context_.make_pipeline(clut_spirv, 4, sizeof(ClutConstants));
    clut_set_ = allocate_set(clut_pipeline_);
    write_descriptors();

    // Starts as zeros, as the CPU's does.
    context_.run([&](VkCommandBuffer commands) {
        vkCmdFillBuffer(commands, vram_.buffer, 0, VK_WHOLE_SIZE, 0);
    });
}

GpuVram::~GpuVram() {
    vkDeviceWaitIdle(context_.device());
    vkFreeDescriptorSets(context_.device(), context_.descriptor_pool(), 1, &upload_set_);
    vkFreeDescriptorSets(context_.device(), context_.descriptor_pool(), 1, &draw_set_);
    vkFreeDescriptorSets(context_.device(), context_.descriptor_pool(), 1, &clut_set_);
    context_.destroy(clut_pipeline_);
    clut_pool_.destroy(context_);
    context_.destroy(upload_pipeline_);
    context_.destroy(draw_pipeline_);
    for (Arena& arena : arenas_) {
        arena.buffer.destroy(context_);
    }
    formats_.destroy(context_);
    tables_.destroy(context_);
    staging_.destroy(context_);
    readback_.destroy(context_);
    for (Read& read : reads_) {
        read.buffer.destroy(context_);
    }
    snapshot_.destroy(context_);
    vram_.destroy(context_);
}

// Both pipelines see the arenas whole; each operation finds its part through push constants, so
// the descriptors stay the same while commands that use them wait to run.
void GpuVram::write_descriptors() {
    const auto whole = [](VkBuffer buffer) {
        return VkDescriptorBufferInfo{buffer, 0, VK_WHOLE_SIZE};
    };
    const std::array<VkDescriptorBufferInfo, 3> upload_buffers{
        {whole(vram_.buffer), whole(arenas_[pixels].buffer.buffer), whole(tables_.buffer)}};
    const std::array<VkDescriptorBufferInfo, 8> draw_buffers{
        {whole(vram_.buffer), whole(arenas_[primitives].buffer.buffer), whole(tables_.buffer),
         whole(formats_.buffer), whole(arenas_[cluts].buffer.buffer),
         whole(arenas_[tiles].buffer.buffer), whole(arenas_[indices].buffer.buffer),
         whole(snapshot_.buffer)}};
    const std::array<VkDescriptorBufferInfo, 4> clut_buffers{
        {whole(vram_.buffer), whole(clut_pool_.buffer), whole(tables_.buffer),
         whole(formats_.buffer)}};
    std::vector<VkWriteDescriptorSet> writes;
    for (u32 i = 0; i < clut_buffers.size(); ++i) {
        writes.push_back({.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                          .dstSet = clut_set_,
                          .dstBinding = i,
                          .descriptorCount = 1,
                          .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                          .pBufferInfo = &clut_buffers[i]});
    }
    for (u32 i = 0; i < upload_buffers.size(); ++i) {
        writes.push_back({.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                          .dstSet = upload_set_,
                          .dstBinding = i,
                          .descriptorCount = 1,
                          .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                          .pBufferInfo = &upload_buffers[i]});
    }
    for (u32 i = 0; i < draw_buffers.size(); ++i) {
        writes.push_back({.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                          .dstSet = draw_set_,
                          .dstBinding = i,
                          .descriptorCount = 1,
                          .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                          .pBufferInfo = &draw_buffers[i]});
    }
    vkUpdateDescriptorSets(context_.device(), static_cast<u32>(writes.size()), writes.data(), 0,
                           nullptr);
}

std::array<std::size_t, 5> GpuVram::take(const std::array<std::size_t, 5>& bytes) {
    // Each part starts on a whole element of its arena, which the shaders index by.
    const std::array<std::size_t, 5> element{sizeof(u32), sizeof(GpuPrimitive), sizeof(u32), 16,
                                             sizeof(u32)};
    const auto start = [&](std::size_t kind) {
        return (arenas_[kind].used + element[kind] - 1) / element[kind] * element[kind];
    };
    const auto fits = [&] {
        for (std::size_t kind = 0; kind < arenas_.size(); ++kind) {
            if (start(kind) + bytes[kind] > arenas_[kind].buffer.size) {
                return false;
            }
        }
        return true;
    };
    if (!fits()) {
        context_.submit();
        for (Arena& arena : arenas_) {
            arena.used = 0;
        }
        bool grown = false;
        for (std::size_t kind = 0; kind < arenas_.size(); ++kind) {
            if (bytes[kind] > arenas_[kind].buffer.size) {
                arenas_[kind].buffer.destroy(context_);
                arenas_[kind].buffer = VulkanBuffer::make(context_, bytes[kind] * 2, storage, host);
                grown = true;
            }
        }
        if (grown) {
            write_descriptors();
        }
    }
    std::array<std::size_t, 5> offsets{};
    for (std::size_t kind = 0; kind < arenas_.size(); ++kind) {
        offsets[kind] = start(kind);
        arenas_[kind].used = offsets[kind] + bytes[kind];
    }
    return offsets;
}

// An upload can write some places more than once: past 2048 rows or columns, past the end of
// VRAM, or, when it's wider than its buffer, where a row runs on into the pages of rows further
// down. The last write must win, as it does on the GS, and invocations of one dispatch run in no
// order, so the pixels go in chunks that can't reach the same place twice, one dispatch after
// another: runs of rows within a quarter of VRAM, or single rows of an upload wider than its
// buffer.
void GpuVram::upload(const GsUpload& upload) {
    if (upload.pixels.empty()) {
        return;
    }
    // A width of 0 lays one pixel to a row, as GsUpload::apply() does (Tekken Tag Tournament
    // sends one).
    const u32 columns = std::max(upload.columns, 1u);
    const VramPageTable& table = vram_page_table(upload.psm);
    const u32 pages_per_row = std::max(1u, upload.width >> table.row_shift);
    const u32 page_rows = table.y_mask + 1;
    const bool wider_than_buffer = columns > std::max(upload.width, 1u) * 64;
    const u32 row_bytes = pages_per_row * 8192 / page_rows;
    const u32 rows =
        wider_than_buffer
            ? 1
            : std::clamp<u32>(Vram::size / 4 / row_bytes / page_rows * page_rows, 1, 1024);
    const std::size_t chunk = columns <= 2048 ? std::size_t{rows} * columns : 2048;
    const std::size_t first = std::size_t{upload.y} * columns + upload.x;

    const std::size_t bytes = upload.pixels.size() * sizeof(u32);
    const std::size_t at = take({bytes, 0, 0, 0, 0})[pixels];
    std::memcpy(static_cast<u8*>(arenas_[pixels].buffer.mapped) + at, upload.pixels.data(), bytes);

    const VkCommandBuffer commands = context_.recording();
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, upload_pipeline_.pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, upload_pipeline_.layout, 0, 1,
                            &upload_set_, 0, nullptr);
    for (std::size_t start = 0; start < upload.pixels.size();) {
        // Chunks end on row boundaries, so that each holds at most `rows` rows.
        const std::size_t position = first + start;
        // More than 2048 columns wrap within a row, so those go at most 2048 at a time.
        const std::size_t to_boundary =
            columns <= 2048
                ? chunk - position % chunk
                : std::min<std::size_t>(2048, columns - position % columns);
        const std::size_t count = std::min(to_boundary, upload.pixels.size() - start);
        const UploadConstants constants{.psm = static_cast<u32>(upload.psm),
                                        .base = upload.base,
                                        .pages_per_row = pages_per_row,
                                        .left = upload.left,
                                        .top = upload.top,
                                        .columns = columns,
                                        .first = static_cast<u32>(position),
                                        .count = static_cast<u32>(count),
                                        .table = table_starts[static_cast<u8>(upload.psm)],
                                        .x_mask = table.x_mask,
                                        .y_mask = table.y_mask,
                                        .x_shift = table.x_shift,
                                        .y_shift = table.y_shift,
                                        .pixel_base = static_cast<u32>(at / sizeof(u32) + start)};
        vkCmdPushConstants(commands, upload_pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(constants), &constants);
        vkCmdDispatch(commands, static_cast<u32>((count + 63) / 64), 1, 1);
        barrier(commands);
        start += count;
    }
}

void GpuVram::draw(std::span<const GpuPrimitive> primitive_list, std::span<const GsClut> clut_list,
                   std::span<const u32> slots) {
    if (primitive_list.empty()) {
        return;
    }

    // Each 16x16 tile lists the primitives that could touch it, in order, so its pixels walk
    // only those. Where Z is folded under a 16-bit frame (z_folded()), rows 16 apart share Z, so
    // tiles are 16x32 and each invocation draws both rows, in order.
    std::vector<u32>& index_list = tile_indices_;
    std::vector<std::array<u32, 4>>& tile_list = tiles_;
    index_list.clear();
    tile_list.clear();
    for (const u32 tile : touched_tiles_) {
        tile_lists_[tile].clear();
    }
    touched_tiles_.clear();
    const bool tall = std::ranges::any_of(primitive_list,
                                          [](const GpuPrimitive& p) { return p.z_folded != 0; });
    const int row_shift = tall ? 5 : 4;
    for (u32 i = 0; i < primitive_list.size(); ++i) {
        const GpuPrimitive& p = primitive_list[i];
        if (p.first_x > p.last_x || p.first_y > p.last_y) {
            continue;
        }
        const s32 left = std::clamp(p.first_x, 0, 2047) >> 4;
        const s32 right = std::clamp(p.last_x, 0, 2047) >> 4;
        const s32 top = std::clamp(p.first_y, 0, 2047) >> row_shift;
        const s32 bottom = std::clamp(p.last_y, 0, 2047) >> row_shift;
        for (s32 ty = top; ty <= bottom; ++ty) {
            for (s32 tx = left; tx <= right; ++tx) {
                const auto tile = static_cast<u32>(ty * 128 + tx);
                if (tile_lists_[tile].empty()) {
                    touched_tiles_.push_back(tile);
                }
                tile_lists_[tile].push_back(i);
            }
        }
    }
    if (touched_tiles_.empty()) {
        return;
    }
    for (const u32 tile : touched_tiles_) {
        const std::vector<u32>& list = tile_lists_[tile];
        tile_list.push_back({(tile % 128) * 16, (tile / 128) << row_shift,
                             static_cast<u32>(index_list.size()), static_cast<u32>(list.size())});
        index_list.insert(index_list.end(), list.begin(), list.end());
    }

    const std::array<std::size_t, 5> at =
        take({0, primitive_list.size_bytes(), clut_list.size_bytes(),
              tile_list.size() * sizeof(tile_list[0]), index_list.size() * sizeof(u32)});
    const auto copy = [&](ArenaKind kind, const void* data, std::size_t bytes) {
        if (bytes != 0) {
            std::memcpy(static_cast<u8*>(arenas_[kind].buffer.mapped) + at[kind], data, bytes);
        }
    };
    copy(primitives, primitive_list.data(), primitive_list.size_bytes());
    copy(cluts, clut_list.data(), clut_list.size_bytes());
    // CLUTs from the pool go into the batch's place for them on the GPU, before it draws.
    std::vector<VkBufferCopy> from_pool;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (slots[i] != no_slot) {
            from_pool.push_back({slots[i] * clut_bytes, at[cluts] + i * clut_bytes, clut_bytes});
        }
    }
    if (!from_pool.empty()) {
        VkCommandBuffer commands = context_.recording();
        vkCmdCopyBuffer(commands, clut_pool_.buffer, arenas_[cluts].buffer.buffer,
                        static_cast<u32>(from_pool.size()), from_pool.data());
        barrier(commands);
    }
    copy(tiles, tile_list.data(), tile_list.size() * sizeof(tile_list[0]));
    copy(indices, index_list.data(), index_list.size() * sizeof(u32));
    const DrawConstants constants{.primitive_base =
                                      static_cast<u32>(at[primitives] / sizeof(GpuPrimitive)),
                                  .clut_base = static_cast<u32>(at[cluts] / sizeof(u32)),
                                  .tile_base = static_cast<u32>(at[tiles] / sizeof(tile_list[0])),
                                  .index_base = static_cast<u32>(at[indices] / sizeof(u32)),
                                  .tall = tall ? 1u : 0u};

    const VkCommandBuffer commands = context_.recording();
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, draw_pipeline_.pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, draw_pipeline_.layout, 0, 1,
                            &draw_set_, 0, nullptr);
    vkCmdPushConstants(commands, draw_pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                       sizeof(constants), &constants);
    vkCmdDispatch(commands, static_cast<u32>(tile_list.size()), 1, 1);
    barrier(commands);
}

void GpuVram::load_clut(u32 slot, u64 tex0, u64 texclut, u32 from, const GsClut& from_cpu) {
    const auto psm = static_cast<Psm>(bits(tex0, 25, 20));
    const bool four_bit = psm == Psm::T4 || psm == Psm::T4hl || psm == Psm::T4hh;
    const bool csm2 = bit(tex0, 55);
    VkCommandBuffer commands = context_.recording();
    // A 4-bit load keeps the other 240 entries of the CLUT it starts from.
    if (four_bit) {
        if (from != no_slot) {
            const VkBufferCopy copy{from * clut_bytes, slot * clut_bytes, clut_bytes};
            vkCmdCopyBuffer(commands, clut_pool_.buffer, clut_pool_.buffer, 1, &copy);
        } else {
            vkCmdUpdateBuffer(commands, clut_pool_.buffer, slot * clut_bytes, clut_bytes,
                              from_cpu.data());
        }
    }
    barrier(commands);
    const ClutConstants constants{.slot = slot,
                                  .psm = static_cast<u32>(bits(tex0, 54, 51)),
                                  .base = static_cast<u32>(bits(tex0, 50, 37)),
                                  .width = csm2 ? static_cast<u32>(bits(texclut, 5, 0)) : 1u,
                                  .four_bit = four_bit ? 1u : 0u,
                                  .offset = static_cast<u32>(bits(tex0, 60, 56)) * 16,
                                  .csm2 = csm2 ? 1u : 0u,
                                  .x = static_cast<u32>(bits(texclut, 11, 6)) * 16,
                                  .y = static_cast<u32>(bits(texclut, 21, 12))};
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, clut_pipeline_.pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, clut_pipeline_.layout, 0, 1,
                            &clut_set_, 0, nullptr);
    vkCmdPushConstants(commands, clut_pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                       sizeof(constants), &constants);
    vkCmdDispatch(commands, 1, 1, 1);
    barrier(commands);
}

void GpuVram::read_cluts(std::span<const u32> slots, std::span<GsClut* const> into) {
    std::vector<VkBufferCopy> regions;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        regions.push_back({slots[i] * clut_bytes, i * clut_bytes, clut_bytes});
    }
    if (regions.empty()) {
        return;
    }
    context_.run([&](VkCommandBuffer commands) {
        barrier(commands);
        vkCmdCopyBuffer(commands, clut_pool_.buffer, readback_.buffer,
                        static_cast<u32>(regions.size()), regions.data());
    });
    readback_.invalidate(context_);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        std::memcpy(into[i]->data(), static_cast<const u8*>(readback_.mapped) + i * clut_bytes,
                    clut_bytes);
    }
}

void GpuVram::read(std::span<u8> into) {
    context_.run([&](VkCommandBuffer commands) {
        barrier(commands);
        const VkBufferCopy copy{.size = Vram::size};
        vkCmdCopyBuffer(commands, vram_.buffer, readback_.buffer, 1, &copy);
    });
    readback_.invalidate(context_);
    std::memcpy(into.data(), readback_.mapped, std::min<std::size_t>(into.size(), Vram::size));
}

void GpuVram::write(std::span<const u8> from) {
    std::memcpy(staging_.mapped, from.data(), std::min<std::size_t>(from.size(), Vram::size));
    context_.run([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{.size = Vram::size};
        vkCmdCopyBuffer(commands, staging_.buffer, vram_.buffer, 1, &copy);
        barrier(commands);
    });
}

void GpuVram::read_pages(const VramPages& pages, std::span<u8> into) {
    constexpr VkDeviceSize page_bytes = 8192;
    std::vector<VkBufferCopy> regions;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page)) {
            regions.push_back({page * page_bytes, page * page_bytes, page_bytes});
        }
    }
    if (regions.empty()) {
        return;
    }
    context_.run([&](VkCommandBuffer commands) {
        barrier(commands);
        vkCmdCopyBuffer(commands, vram_.buffer, readback_.buffer, static_cast<u32>(regions.size()),
                        regions.data());
    });
    readback_.invalidate(context_);
    for (const VkBufferCopy& region : regions) {
        std::memcpy(into.data() + region.dstOffset,
                    static_cast<const u8*>(readback_.mapped) + region.dstOffset, region.size);
    }
}

std::size_t GpuVram::start_read(const VramPages& pages) {
    constexpr VkDeviceSize page_bytes = 8192;
    const auto free = std::ranges::find_if(reads_, [](const Read& read) { return !read.busy; });
    if (free == reads_.end()) {
        throw std::logic_error{"every read back is in flight"};
    }
    Read& read = *free;
    if (read.buffer.buffer == VK_NULL_HANDLE) {
        read.buffer = VulkanBuffer::make(context_, Vram::size, storage,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                             VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    }
    std::vector<VkBufferCopy> regions;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page)) {
            regions.push_back({page * page_bytes, page * page_bytes, page_bytes});
        }
    }
    VkCommandBuffer commands = context_.recording();
    barrier(commands);
    if (!regions.empty()) {
        vkCmdCopyBuffer(commands, vram_.buffer, read.buffer.buffer,
                        static_cast<u32>(regions.size()), regions.data());
    }
    read.pages = pages;
    read.ticket = context_.kick_with_ticket();
    read.busy = true;
    return static_cast<std::size_t>(free - reads_.begin());
}

bool GpuVram::read_landed(std::size_t read) {
    return context_.finished(reads_[read].ticket);
}

void GpuVram::take_read(std::size_t index, std::span<u8> into) {
    constexpr std::size_t page_bytes = 8192;
    Read& read = reads_[index];
    context_.wait(read.ticket);
    read.buffer.invalidate(context_);
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (read.pages.pages.test(page)) {
            std::memcpy(into.data() + page * page_bytes,
                        static_cast<const u8*>(read.buffer.mapped) + page * page_bytes, page_bytes);
        }
    }
    read.busy = false;
}

void GpuVram::write_pages(const VramPages& pages, std::span<const u8> from) {
    constexpr VkDeviceSize page_bytes = 8192;
    std::vector<VkBufferCopy> regions;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page)) {
            regions.push_back({page * page_bytes, page * page_bytes, page_bytes});
            std::memcpy(static_cast<u8*>(staging_.mapped) + page * page_bytes,
                        from.data() + page * page_bytes, page_bytes);
        }
    }
    if (regions.empty()) {
        return;
    }
    context_.run([&](VkCommandBuffer commands) {
        vkCmdCopyBuffer(commands, staging_.buffer, vram_.buffer, static_cast<u32>(regions.size()),
                        regions.data());
        barrier(commands);
    });
}

void GpuVram::snapshot(const VramPages& pages) {
    constexpr VkDeviceSize page_bytes = 8192;
    std::vector<VkBufferCopy> regions;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page)) {
            regions.push_back({page * page_bytes, page * page_bytes, page_bytes});
        }
    }
    if (regions.empty()) {
        return;
    }
    const VkCommandBuffer commands = context_.recording();
    vkCmdCopyBuffer(commands, vram_.buffer, snapshot_.buffer, static_cast<u32>(regions.size()),
                    regions.data());
    barrier(commands);
}
