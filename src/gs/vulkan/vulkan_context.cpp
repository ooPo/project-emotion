#include "gs/vulkan/vulkan_context.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string_view>
#include <vector>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#endif

namespace {

// Drivers keep a little of what they allocate while an instance and a device are made, and are
// unloaded by the time the leak checker looks, so it can't be told of them by name. What's
// allocated while one of these lives isn't checked.
struct DriverAllocations {
#if defined(__SANITIZE_ADDRESS__)
    DriverAllocations() { __lsan_disable(); }
    ~DriverAllocations() { __lsan_enable(); }
#else
    DriverAllocations() {} // Declared so that an object of it isn't an unused variable
#endif
    DriverAllocations(const DriverAllocations&) = delete;
    DriverAllocations& operator=(const DriverAllocations&) = delete;
};

// Where compiled pipelines are kept between runs: PS2EMU_PIPELINE_CACHE if it's set, and nowhere
// if it's set to nothing; otherwise ps2emu/pipelines in the user's cache folder.
std::optional<std::filesystem::path> pipeline_folder() {
    if (const char* chosen = std::getenv("PS2EMU_PIPELINE_CACHE")) {
        return *chosen != 0 ? std::optional<std::filesystem::path>{chosen} : std::nullopt;
    }
    if (const char* cache = std::getenv("XDG_CACHE_HOME"); cache != nullptr && *cache != 0) {
        return std::filesystem::path{cache} / "ps2emu/pipelines";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != 0) {
        return std::filesystem::path{home} / ".cache/ps2emu/pipelines";
    }
    return std::nullopt;
}

// The file a shader's compiled pipeline is kept in, named for the shader's own words and for
// the device and the driver that compiled it, so that two devices, such as a GPU and the
// llvmpipe the tests also run on, each keep their own.
std::optional<std::filesystem::path> pipeline_file(std::span<const u32> spirv,
                                                   const VkPhysicalDeviceProperties& device) {
    const auto folder = pipeline_folder();
    if (!folder) {
        return std::nullopt;
    }
    u64 hash = 0xCBF29CE484222325; // FNV-1a
    for (const u32 word : spirv) {
        hash = (hash ^ word) * 0x100000001B3;
    }
    for (const u32 word : {device.vendorID, device.deviceID, device.driverVersion}) {
        hash = (hash ^ word) * 0x100000001B3;
    }
    for (const u8 byte : device.pipelineCacheUUID) {
        hash = (hash ^ byte) * 0x100000001B3;
    }
    char name[32];
    std::snprintf(name, sizeof name, "%016llx.bin", static_cast<unsigned long long>(hash));
    return *folder / name;
}

std::vector<char> read_pipeline(const std::filesystem::path& file) {
    std::ifstream in{file, std::ios::binary};
    if (!in) {
        return {};
    }
    // A file in use keeps a recent date, by which the ones no shader asks for are told apart.
    std::error_code ignored;
    const auto now = std::filesystem::file_time_type::clock::now();
    if (now - std::filesystem::last_write_time(file, ignored) > std::chrono::hours{24}) {
        std::filesystem::last_write_time(file, now, ignored);
    }
    return {std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

// Keeps a compiled pipeline, and drops those of shaders that haven't been used for a month, so
// that the folder holds the shaders in use and not every one there has been. It's written
// beside its name and moved there, as several emulators may start at once. Nothing here fails:
// a pipeline that isn't kept is compiled again next time.
void write_pipeline(const std::filesystem::path& file, std::span<const char> data) {
    std::error_code ignored;
    std::filesystem::create_directories(file.parent_path(), ignored);
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& entry : std::filesystem::directory_iterator{file.parent_path(), ignored}) {
        if (now - entry.last_write_time(ignored) > std::chrono::hours{24 * 30}) {
            std::filesystem::remove(entry.path(), ignored);
        }
    }
    std::filesystem::path partial = file;
    partial += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    {
        std::ofstream out{partial, std::ios::binary};
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            std::filesystem::remove(partial, ignored);
            return;
        }
    }
    std::filesystem::rename(partial, file, ignored);
}

int preference(const VkPhysicalDeviceProperties& properties) {
    switch (properties.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
    default: return 0;
    }
}

// The first queue family that does compute, which can always do transfers too.
std::optional<u32> compute_family(VkPhysicalDevice device) {
    u32 count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    for (u32 i = 0; i < count; ++i) {
        if ((families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
            return i;
        }
    }
    return std::nullopt;
}

} // namespace

std::unique_ptr<VulkanContext> VulkanContext::create() {
    const char* wanted = std::getenv("PS2EMU_VULKAN_DEVICE");
    return create(wanted != nullptr ? wanted : "");
}

std::unique_ptr<VulkanContext> VulkanContext::create(std::string_view wanted) {
    const DriverAllocations unchecked;
    std::unique_ptr<VulkanContext> context{new VulkanContext};

    const char* validation = std::getenv("PS2EMU_VULKAN_VALIDATION");
    const char* layer = "VK_LAYER_KHRONOS_validation";
    const bool validate = validation != nullptr && std::string_view{validation} == "1";

    VkApplicationInfo application{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                                  .pApplicationName = "ps2emu",
                                  .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo instance_info{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                       .pApplicationInfo = &application,
                                       .enabledLayerCount = validate ? 1u : 0u,
                                       .ppEnabledLayerNames = validate ? &layer : nullptr};
    if (vkCreateInstance(&instance_info, nullptr, &context->instance_) != VK_SUCCESS) {
        return nullptr;
    }

    u32 count = 0;
    vkEnumeratePhysicalDevices(context->instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(context->instance_, &count, devices.data());

    int best = -1;
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(device, &properties);
        VkPhysicalDeviceFeatures features;
        vkGetPhysicalDeviceFeatures(device, &features);
        // The drawing shader works in 64-bit integers.
        if (properties.apiVersion < VK_API_VERSION_1_2 || !compute_family(device) ||
            features.shaderInt64 != VK_TRUE) {
            continue;
        }
        const std::string_view name{properties.deviceName};
        if (!wanted.empty() && name.find(wanted) == std::string_view::npos) {
            continue;
        }
        if (preference(properties) > best) {
            best = preference(properties);
            context->physical_device_ = device;
            context->device_name_ = name;
        }
    }
    if (context->physical_device_ == VK_NULL_HANDLE) {
        return nullptr;
    }

    context->queue_family_ = *compute_family(context->physical_device_);
    const float priority = 1.0F;
    VkDeviceQueueCreateInfo queue_info{.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                       .queueFamilyIndex = context->queue_family_,
                                       .queueCount = 1,
                                       .pQueuePriorities = &priority};
    VkPhysicalDeviceFeatures features{};
    features.shaderInt64 = VK_TRUE;
    VkDeviceCreateInfo device_info{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                   .queueCreateInfoCount = 1,
                                   .pQueueCreateInfos = &queue_info,
                                   .pEnabledFeatures = &features};
    check(vkCreateDevice(context->physical_device_, &device_info, nullptr, &context->device_),
          "vkCreateDevice");
    vkGetDeviceQueue(context->device_, context->queue_family_, 0, &context->queue_);
    vkGetPhysicalDeviceMemoryProperties(context->physical_device_, &context->memory_);

    VkCommandPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                      .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                      .queueFamilyIndex = context->queue_family_};
    check(vkCreateCommandPool(context->device_, &pool_info, nullptr, &context->command_pool_),
          "vkCreateCommandPool");
    VkCommandBufferAllocateInfo buffer_info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                            .commandPool = context->command_pool_,
                                            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                            .commandBufferCount = slots};
    check(vkAllocateCommandBuffers(context->device_, &buffer_info, context->buffers_.data()),
          "vkAllocateCommandBuffers");
    VkFenceCreateInfo fence_info{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    for (VkFence& fence : context->fences_) {
        check(vkCreateFence(context->device_, &fence_info, nullptr, &fence), "vkCreateFence");
    }

    const VkDescriptorPoolSize sizes{.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                     .descriptorCount = 256};
    VkDescriptorPoolCreateInfo descriptor_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 64,
        .poolSizeCount = 1,
        .pPoolSizes = &sizes};
    check(vkCreateDescriptorPool(context->device_, &descriptor_info, nullptr,
                                 &context->descriptor_pool_),
          "vkCreateDescriptorPool");
    return context;
}

VulkanContext::~VulkanContext() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        vkDestroyDescriptorPool(device_, descriptor_pool_, nullptr);
        for (VkFence fence : fences_) {
            vkDestroyFence(device_, fence, nullptr);
        }
        vkDestroyCommandPool(device_, command_pool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
}

u32 VulkanContext::memory_type(u32 type_bits, VkMemoryPropertyFlags properties) const {
    for (u32 i = 0; i < memory_.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) != 0 &&
            (memory_.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    // Cached host memory is only a preference.
    if ((properties & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0) {
        return memory_type(type_bits, properties & ~VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    }
    throw VulkanError{"finding a memory type", VK_ERROR_OUT_OF_DEVICE_MEMORY};
}

void VulkanContext::wait_for(std::size_t slot) {
    if (running_[slot]) {
        check(vkWaitForFences(device_, 1, &fences_[slot], VK_TRUE, UINT64_MAX), "vkWaitForFences");
        check(vkResetFences(device_, 1, &fences_[slot]), "vkResetFences");
        running_[slot] = false;
    }
}

VkCommandBuffer VulkanContext::recording() {
    if (!recording_) {
        // The slot may still be running from its last turn.
        wait_for(next_);
        check(vkResetCommandBuffer(buffers_[next_], 0), "vkResetCommandBuffer");
        VkCommandBufferBeginInfo info{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                      .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        check(vkBeginCommandBuffer(buffers_[next_], &info), "vkBeginCommandBuffer");
        recording_ = true;
    }
    return buffers_[next_];
}

void VulkanContext::kick() {
    if (!recording_) {
        return;
    }
    recording_ = false;
    check(vkEndCommandBuffer(buffers_[next_]), "vkEndCommandBuffer");
    VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                        .commandBufferCount = 1,
                        .pCommandBuffers = &buffers_[next_]};
    check(vkQueueSubmit(queue_, 1, &submit, fences_[next_]), "vkQueueSubmit");
    running_[next_] = true;
    ticket_of_[next_] = ++kicks_;
    next_ = (next_ + 1) % slots;
}

u64 VulkanContext::kick_with_ticket() {
    kick();
    return kicks_;
}

// A ticket's buffer is done once its fence is; a slot that has run a later kick since waited for
// it before reuse.
bool VulkanContext::finished(u64 ticket) {
    const std::size_t slot = (ticket + slots - 1) % slots;
    if (ticket == 0 || ticket_of_[slot] != ticket || !running_[slot]) {
        return true;
    }
    return vkGetFenceStatus(device_, fences_[slot]) == VK_SUCCESS;
}

void VulkanContext::wait(u64 ticket) {
    const std::size_t slot = (ticket + slots - 1) % slots;
    if (ticket != 0 && ticket_of_[slot] == ticket) {
        wait_for(slot);
    }
}

void VulkanContext::submit() {
    kick();
    for (std::size_t slot = 0; slot < slots; ++slot) {
        wait_for(slot);
    }
}

VulkanContext::Pipeline VulkanContext::make_pipeline(std::span<const u32> spirv, u32 buffers,
                                                     u32 push_bytes) const {
    Pipeline result;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (u32 i = 0; i < buffers; ++i) {
        bindings.push_back({.binding = i,
                            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                            .descriptorCount = 1,
                            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT});
    }
    VkDescriptorSetLayoutCreateInfo set_info{
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = buffers,
        .pBindings = bindings.data()};
    check(vkCreateDescriptorSetLayout(device_, &set_info, nullptr, &result.set_layout),
          "vkCreateDescriptorSetLayout");

    const VkPushConstantRange push{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .offset = 0, .size = push_bytes};
    VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                           .setLayoutCount = 1,
                                           .pSetLayouts = &result.set_layout,
                                           .pushConstantRangeCount = push_bytes != 0 ? 1u : 0u,
                                           .pPushConstantRanges = &push};
    check(vkCreatePipelineLayout(device_, &layout_info, nullptr, &result.layout),
          "vkCreatePipelineLayout");

    VkShaderModuleCreateInfo module_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                         .codeSize = spirv.size_bytes(),
                                         .pCode = spirv.data()};
    VkShaderModule module = VK_NULL_HANDLE;
    check(vkCreateShaderModule(device_, &module_info, nullptr, &module), "vkCreateShaderModule");
    VkComputePipelineCreateInfo pipeline_info{
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = module,
                  .pName = "main"},
        .layout = result.layout};
    // Compiling the drawing shader takes a driver some twenty seconds, so what it compiles is
    // kept in a file and given back to it the next time. A driver keeps its own too, but
    // NVIDIA's stops taking more once it holds a gigabyte, and then compiled at every start.
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &properties);
    const auto file = pipeline_file(spirv, properties);
    const std::vector<char> kept = file ? read_pipeline(*file) : std::vector<char>{};
    VkPipelineCacheCreateInfo cache_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
                                         .initialDataSize = kept.size(),
                                         .pInitialData = kept.data()};
    VkPipelineCache cache = VK_NULL_HANDLE;
    if (vkCreatePipelineCache(device_, &cache_info, nullptr, &cache) != VK_SUCCESS) {
        cache = VK_NULL_HANDLE; // The pipeline is made without one
    }
    const VkResult made =
        vkCreateComputePipelines(device_, cache, 1, &pipeline_info, nullptr, &result.pipeline);
    vkDestroyShaderModule(device_, module, nullptr);
    if (cache != VK_NULL_HANDLE) {
        std::size_t size = 0;
        if (made == VK_SUCCESS && file && kept.empty() &&
            vkGetPipelineCacheData(device_, cache, &size, nullptr) == VK_SUCCESS &&
            size > sizeof(VkPipelineCacheHeaderVersionOne)) { // More than the header alone
            std::vector<char> data(size);
            if (vkGetPipelineCacheData(device_, cache, &size, data.data()) == VK_SUCCESS) {
                write_pipeline(*file, std::span{data}.first(size));
            }
        }
        vkDestroyPipelineCache(device_, cache, nullptr);
    }
    check(made, "vkCreateComputePipelines");
    return result;
}

void VulkanContext::destroy(Pipeline& pipeline) const {
    vkDestroyPipeline(device_, pipeline.pipeline, nullptr);
    vkDestroyPipelineLayout(device_, pipeline.layout, nullptr);
    vkDestroyDescriptorSetLayout(device_, pipeline.set_layout, nullptr);
    pipeline = {};
}

VulkanBuffer VulkanBuffer::make(const VulkanContext& context, VkDeviceSize size,
                                VkBufferUsageFlags usage, VkMemoryPropertyFlags properties) {
    VulkanBuffer result;
    result.size = size;
    VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                            .size = size,
                            .usage = usage,
                            .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
    check(vkCreateBuffer(context.device(), &info, nullptr, &result.buffer), "vkCreateBuffer");
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(context.device(), result.buffer, &requirements);
    VkMemoryAllocateInfo allocate{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                  .allocationSize = requirements.size,
                                  .memoryTypeIndex =
                                      context.memory_type(requirements.memoryTypeBits, properties)};
    check(vkAllocateMemory(context.device(), &allocate, nullptr, &result.memory),
          "vkAllocateMemory");
    check(vkBindBufferMemory(context.device(), result.buffer, result.memory, 0),
          "vkBindBufferMemory");
    if ((properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0) {
        check(vkMapMemory(context.device(), result.memory, 0, size, 0, &result.mapped),
              "vkMapMemory");
    }
    return result;
}

void VulkanBuffer::destroy(const VulkanContext& context) {
    if (buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(context.device(), buffer, nullptr);
        vkFreeMemory(context.device(), memory, nullptr);
    }
    *this = {};
}

void VulkanBuffer::invalidate(const VulkanContext& context) const {
    const VkMappedMemoryRange range{.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                                    .memory = memory,
                                    .offset = 0,
                                    .size = VK_WHOLE_SIZE};
    check(vkInvalidateMappedMemoryRanges(context.device(), 1, &range),
          "vkInvalidateMappedMemoryRanges");
}
