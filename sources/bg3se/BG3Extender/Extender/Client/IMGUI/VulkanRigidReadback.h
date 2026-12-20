#pragma once

#include <Extender/Client/IMGUI/ClothReadback.h>
#include <GameDefinitions/Resources.h>
#include <vulkan/vulkan.h>
#include <memory>

BEGIN_SE()

namespace vulkan_rigid_readback
{
struct Source
{
    VkBuffer vertices{ VK_NULL_HANDLE };
    VkBuffer indices{ VK_NULL_HANDLE };
};

struct ReleaseVisual
{
    ResourceManager* manager{};

    void operator ()(resource::VisualResource* resource) const
    {
        resource->ReleaseRef(manager);
    }
};

using VisualPin = std::unique_ptr<resource::VisualResource, ReleaseVisual>;

struct Copy
{
    Copy(std::vector<Source> meshSources, VisualPin heldResource, cloth_readback::Request queuedRequest)
        : sources(std::move(meshSources)), resource(std::move(heldResource)), request(std::move(queuedRequest))
    {}

    std::vector<Source> sources;
    VisualPin resource;
    cloth_readback::Request request;
    VkDevice device{ VK_NULL_HANDLE };
    VkCommandPool pool{ VK_NULL_HANDLE };
    VkFence fence{ VK_NULL_HANDLE };
    VkBuffer staging{ VK_NULL_HANDLE };
    VkDeviceMemory memory{ VK_NULL_HANDLE };
    bool submitted{ false };

    ~Copy()
    {
        ReleaseGpuResources();
    }

    void ReleaseGpuResources()
    {
        if (device == VK_NULL_HANDLE) return;
        if (submitted) vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (fence != VK_NULL_HANDLE) vkDestroyFence(device, fence, nullptr);
        if (pool != VK_NULL_HANDLE) vkDestroyCommandPool(device, pool, nullptr);
        if (staging != VK_NULL_HANDLE) vkDestroyBuffer(device, staging, nullptr);
        if (memory != VK_NULL_HANDLE) vkFreeMemory(device, memory, nullptr);
        device = VK_NULL_HANDLE;
    }
};

inline std::mutex mutex;
inline std::unique_ptr<Copy> current;
inline std::optional<cloth_readback::Request> completed;
inline std::atomic_bool ready{ false };
inline std::atomic_bool active{ false };
inline uint32_t serial{ 0 };

inline std::optional<uint32_t> Submit(VisualPin resource, std::vector<cloth_readback::Mesh> meshes,
    std::vector<Source> sources)
{
    std::lock_guard lock(mutex);
    if (!ready || current || !resource || meshes.empty() || meshes.size() != sources.size()) return {};
    serial = serial == UINT32_MAX ? 1 : serial + 1;
    current = std::make_unique<Copy>(std::move(sources), std::move(resource),
        cloth_readback::Request{serial, std::move(meshes)});
    active = true;
    return serial;
}

inline std::optional<cloth_readback::Request> Take(uint32_t ticket)
{
    std::lock_guard lock(mutex);
    if (!completed || completed->id != ticket) return {};
    auto result = std::move(completed);
    completed.reset();
    active = current != nullptr;
    return result;
}

inline void Reset()
{
    std::unique_ptr<Copy> abandoned;
    {
        std::lock_guard lock(mutex);
        abandoned = std::move(current);
        completed.reset();
        ready = false;
        active = false;
    }
}

inline bool Record(Copy& copy, VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, uint32_t family)
{
    copy.device = device;
    VkDeviceSize size = 0;
    for (auto const& mesh : copy.request.meshes)
        size += mesh.positions.bytes + mesh.indices.bytes;
    if (size == 0 || size > cloth_readback::ByteLimit) return false;

    VkBufferCreateInfo buffer{};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = size;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &buffer, nullptr, &copy.staging) != VK_SUCCESS) return false;
    VkMemoryRequirements memory{};
    vkGetBufferMemoryRequirements(device, copy.staging, &memory);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &properties);
    uint32_t type = 0;
    for (; type < properties.memoryTypeCount; ++type) {
        if ((memory.memoryTypeBits & (1u << type)) != 0
            && (properties.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0)
            break;
    }
    if (type == properties.memoryTypeCount) return false;

    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = memory.size;
    allocation.memoryTypeIndex = type;
    if (vkAllocateMemory(device, &allocation, nullptr, &copy.memory) != VK_SUCCESS
        || vkBindBufferMemory(device, copy.staging, copy.memory, 0) != VK_SUCCESS) return false;

    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = family;
    if (vkCreateCommandPool(device, &pool, nullptr, &copy.pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commands.commandPool = copy.pool;
    commands.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commands.commandBufferCount = 1;
    VkCommandBuffer command{ VK_NULL_HANDLE };
    if (vkAllocateCommandBuffers(device, &commands, &command) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) return false;

    VkMemoryBarrier access{};
    access.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    access.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    access.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 1, &access, 0, nullptr, 0, nullptr);

    VkDeviceSize offset = 0;
    for (size_t i = 0; i < copy.sources.size(); ++i) {
        auto const& mesh = copy.request.meshes[i];
        for (auto const& region : {std::pair{copy.sources[i].vertices, mesh.positions.bytes},
                                    std::pair{copy.sources[i].indices, mesh.indices.bytes}}) {
            if (!region.second) continue;
            VkBufferCopy range{0, offset, region.second};
            vkCmdCopyBuffer(command, region.first, copy.staging, 1, &range);
            offset += region.second;
        }
    }

    access.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    access.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &access, 0, nullptr, 0, nullptr);
    if (vkEndCommandBuffer(command) != VK_SUCCESS) return false;

    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device, &fence, nullptr, &copy.fence) != VK_SUCCESS) return false;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    copy.submitted = vkQueueSubmit(queue, 1, &submit, copy.fence) == VK_SUCCESS;
    return copy.submitted;
}

inline bool Download(Copy& copy)
{
    for (auto& mesh : copy.request.meshes) {
        mesh.positions.data.resize(mesh.positions.bytes);
        mesh.indices.data.resize(mesh.indices.bytes);
    }
    void* mapped{};
    if (vkMapMemory(copy.device, copy.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return false;

    VkMappedMemoryRange range{};
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = copy.memory;
    range.size = VK_WHOLE_SIZE;
    auto result = vkInvalidateMappedMemoryRanges(copy.device, 1, &range);
    if (result == VK_SUCCESS) {
        auto data = static_cast<std::byte const*>(mapped);
        for (auto& mesh : copy.request.meshes) {
            std::memcpy(mesh.positions.data.data(), data, mesh.positions.bytes);
            data += mesh.positions.bytes;
            if (mesh.indices.bytes) {
                std::memcpy(mesh.indices.data.data(), data, mesh.indices.bytes);
                data += mesh.indices.bytes;
            }
        }
    }
    vkUnmapMemory(copy.device, copy.memory);
    return result == VK_SUCCESS;
}

inline void Present(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue, uint32_t family)
{
    if (!physicalDevice || !device || !queue) return;
    ready = true;
    if (!active.load(std::memory_order_acquire)) return;

    std::unique_ptr<Copy> finished;
    {
        std::lock_guard lock(mutex);
        if (completed && ++completed->frames > 120) completed.reset();
        if (!current) {
            active = completed.has_value();
            return;
        }
        auto& copy = *current;
        if (!copy.submitted) {
            if (Record(copy, physicalDevice, device, queue, family)) return;
        } else {
            auto status = vkGetFenceStatus(device, copy.fence);
            if (status == VK_NOT_READY) return;
            copy.submitted = false;
            copy.request.complete = status == VK_SUCCESS && Download(copy);
        }
        copy.request.failed = !copy.request.complete;
        // A completed but unread ticket does not retain the source buffers or
        // prevent a new read. Keep just the latest result for polling.
        completed = std::move(copy.request);
        finished = std::move(current);
    }
}
}

END_SE()
