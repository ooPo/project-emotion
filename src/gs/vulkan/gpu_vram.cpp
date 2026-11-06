#include "gs/vulkan/gpu_vram.h"

#include "gs/draw_thread.h"
#include "gs/vram.h"
#include "gs/vulkan/gpu_primitive.h"
#include "gs/vulkan/shaders/draw.h"
#include "gs/vulkan/shaders/upload.h"

#include <algorithm>
#include <array>
#include <cstring>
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
};

// Matches the draw shader's push constants.
struct BatchConstants {
    s32 left;
    s32 top;
    s32 right;
    s32 bottom;
    u32 count;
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
    staging_ = VulkanBuffer::make(context_, Vram::size, storage, host);

    const std::vector<u32> entries = all_tables();
    tables_ = VulkanBuffer::make(context_, entries.size() * sizeof(u32), storage, host);
    std::memcpy(tables_.mapped, entries.data(), entries.size() * sizeof(u32));
    grow_pixels(4096);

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
    primitives_ = VulkanBuffer::make(context_, 256 * sizeof(GpuPrimitive), storage, host);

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
    draw_pipeline_ = context_.make_pipeline(draw_spirv, 5, sizeof(BatchConstants));
    draw_set_ = allocate_set(draw_pipeline_);

    // Starts as zeros, as the CPU's does.
    context_.run([&](VkCommandBuffer commands) {
        vkCmdFillBuffer(commands, vram_.buffer, 0, VK_WHOLE_SIZE, 0);
    });
}

GpuVram::~GpuVram() {
    vkDeviceWaitIdle(context_.device());
    vkFreeDescriptorSets(context_.device(), context_.descriptor_pool(), 1, &upload_set_);
    vkFreeDescriptorSets(context_.device(), context_.descriptor_pool(), 1, &draw_set_);
    context_.destroy(upload_pipeline_);
    context_.destroy(draw_pipeline_);
    primitives_.destroy(context_);
    cluts_.destroy(context_);
    formats_.destroy(context_);
    tables_.destroy(context_);
    pixels_.destroy(context_);
    staging_.destroy(context_);
    vram_.destroy(context_);
}

// The pixel buffer only grows. Each upload points its descriptors at it afresh.
void GpuVram::grow_pixels(std::size_t count) {
    if (pixels_.size >= count * sizeof(u32)) {
        return;
    }
    vkDeviceWaitIdle(context_.device());
    pixels_.destroy(context_);
    pixels_ = VulkanBuffer::make(context_, std::max<std::size_t>(count, 4096) * sizeof(u32),
                                 storage, host);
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
    const VramPageTable& table = vram_page_table(upload.psm);
    const u32 pages_per_row = std::max(1u, upload.width >> table.row_shift);
    const u32 page_rows = table.y_mask + 1;
    const bool wider_than_buffer = upload.columns > std::max(upload.width, 1u) * 64;
    const u32 row_bytes = pages_per_row * 8192 / page_rows;
    const u32 rows =
        wider_than_buffer
            ? 1
            : std::clamp<u32>(Vram::size / 4 / row_bytes / page_rows * page_rows, 1, 1024);
    const std::size_t chunk = upload.columns <= 2048 ? std::size_t{rows} * upload.columns : 2048;
    const std::size_t first = std::size_t{upload.y} * upload.columns + upload.x;

    grow_pixels(std::min(chunk, upload.pixels.size()));
    const std::array<VkDescriptorBufferInfo, 3> buffers{{{vram_.buffer, 0, VK_WHOLE_SIZE},
                                                         {pixels_.buffer, 0, VK_WHOLE_SIZE},
                                                         {tables_.buffer, 0, VK_WHOLE_SIZE}}};
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (u32 i = 0; i < 3; ++i) {
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet = upload_set_,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                     .pBufferInfo = &buffers[i]};
    }
    vkUpdateDescriptorSets(context_.device(), 3, writes.data(), 0, nullptr);

    for (std::size_t start = 0; start < upload.pixels.size();) {
        // Chunks end on row boundaries, so that each holds at most `rows` rows.
        const std::size_t position = first + start;
        // More than 2048 columns wrap within a row, so those go at most 2048 at a time.
        const std::size_t to_boundary =
            upload.columns <= 2048
                ? chunk - position % chunk
                : std::min<std::size_t>(2048, upload.columns - position % upload.columns);
        const std::size_t count = std::min(to_boundary, upload.pixels.size() - start);
        std::memcpy(pixels_.mapped, upload.pixels.data() + start, count * sizeof(u32));
        const UploadConstants constants{.psm = static_cast<u32>(upload.psm),
                                        .base = upload.base,
                                        .pages_per_row = pages_per_row,
                                        .left = upload.left,
                                        .top = upload.top,
                                        .columns = upload.columns,
                                        .first = static_cast<u32>(position),
                                        .count = static_cast<u32>(count),
                                        .table = table_starts[static_cast<u8>(upload.psm)],
                                        .x_mask = table.x_mask,
                                        .y_mask = table.y_mask,
                                        .x_shift = table.x_shift,
                                        .y_shift = table.y_shift};

        context_.run([&](VkCommandBuffer commands) {
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, upload_pipeline_.pipeline);
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE,
                                    upload_pipeline_.layout, 0, 1, &upload_set_, 0, nullptr);
            vkCmdPushConstants(commands, upload_pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                               sizeof(constants), &constants);
            vkCmdDispatch(commands, static_cast<u32>((count + 63) / 64), 1, 1);
            barrier(commands);
        });
        start += count;
    }
}

void GpuVram::draw(std::span<const GpuPrimitive> primitives, std::span<const GsClut> cluts) {
    if (primitives.empty()) {
        return;
    }
    if (primitives_.size < primitives.size_bytes()) {
        vkDeviceWaitIdle(context_.device());
        primitives_.destroy(context_);
        primitives_ = VulkanBuffer::make(context_, primitives.size_bytes() * 2, storage, host);
    }
    std::memcpy(primitives_.mapped, primitives.data(), primitives.size_bytes());
    const std::size_t clut_bytes = std::max<std::size_t>(cluts.size_bytes(), sizeof(GsClut));
    if (cluts_.size < clut_bytes) {
        vkDeviceWaitIdle(context_.device());
        cluts_.destroy(context_);
        cluts_ = VulkanBuffer::make(context_, clut_bytes * 2, storage, host);
    }
    if (!cluts.empty()) {
        std::memcpy(cluts_.mapped, cluts.data(), cluts.size_bytes());
    }

    // Every pixel any of them could cover.
    BatchConstants batch{.left = 2048,
                         .top = 2048,
                         .right = -1,
                         .bottom = -1,
                         .count = static_cast<u32>(primitives.size())};
    for (const GpuPrimitive& p : primitives) {
        if (p.first_x <= p.last_x && p.first_y <= p.last_y) {
            batch.left = std::min(batch.left, p.first_x);
            batch.top = std::min(batch.top, p.first_y);
            batch.right = std::max(batch.right, p.last_x);
            batch.bottom = std::max(batch.bottom, p.last_y);
        }
    }
    if (batch.right < batch.left || batch.bottom < batch.top) {
        return;
    }

    const std::array<VkDescriptorBufferInfo, 5> buffers{{{vram_.buffer, 0, VK_WHOLE_SIZE},
                                                         {primitives_.buffer, 0, VK_WHOLE_SIZE},
                                                         {tables_.buffer, 0, VK_WHOLE_SIZE},
                                                         {formats_.buffer, 0, VK_WHOLE_SIZE},
                                                         {cluts_.buffer, 0, VK_WHOLE_SIZE}}};
    std::array<VkWriteDescriptorSet, 5> writes{};
    for (u32 i = 0; i < 5; ++i) {
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstSet = draw_set_,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                     .pBufferInfo = &buffers[i]};
    }
    vkUpdateDescriptorSets(context_.device(), 5, writes.data(), 0, nullptr);

    const auto width = static_cast<u32>(batch.right - batch.left + 1);
    const auto height = static_cast<u32>(batch.bottom - batch.top + 1);
    context_.run([&](VkCommandBuffer commands) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, draw_pipeline_.pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, draw_pipeline_.layout, 0,
                                1, &draw_set_, 0, nullptr);
        vkCmdPushConstants(commands, draw_pipeline_.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                           sizeof(batch), &batch);
        vkCmdDispatch(commands, (width + 7) / 8, (height + 7) / 8, 1);
        barrier(commands);
    });
}

void GpuVram::read(std::span<u8> into) {
    context_.run([&](VkCommandBuffer commands) {
        barrier(commands);
        const VkBufferCopy copy{.size = Vram::size};
        vkCmdCopyBuffer(commands, vram_.buffer, staging_.buffer, 1, &copy);
    });
    std::memcpy(into.data(), staging_.mapped, std::min<std::size_t>(into.size(), Vram::size));
}

void GpuVram::write(std::span<const u8> from) {
    std::memcpy(staging_.mapped, from.data(), std::min<std::size_t>(from.size(), Vram::size));
    context_.run([&](VkCommandBuffer commands) {
        const VkBufferCopy copy{.size = Vram::size};
        vkCmdCopyBuffer(commands, staging_.buffer, vram_.buffer, 1, &copy);
        barrier(commands);
    });
}
