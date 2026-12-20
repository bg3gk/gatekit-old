#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace bg3se::vulkan_clip_arena
{
// Writes made while recording a command buffer remain immutable until that
// buffer is begun again. Vulkan requires it to have completed by then.
class UniformArena
{
public:
    struct SurfaceBuffer
    {
        VkBuffer Buffer{};
        VkDeviceMemory Memory{};
        VkDescriptorSet Set{};
    };

    bool Initialize(VkPhysicalDevice physical, VkDevice device)
    {
        device_ = device;
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        if (properties.limits.maxUniformBufferRange < RowBytes) return false;
        maxStorageRange_ = properties.limits.maxStorageBufferRange;
        vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties_);
        auto alignment = (std::max)(VkDeviceSize{1}, properties.limits.minUniformBufferOffsetAlignment);
        stride_ = (RowBytes + alignment - 1) / alignment * alignment;
        if (stride_ * Capacity > std::numeric_limits<uint32_t>::max()) return false;

        std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
            {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}
        }};
        VkDescriptorSetLayoutCreateInfo layout{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        layout.bindingCount = static_cast<uint32_t>(bindings.size());
        layout.pBindings = bindings.data();
        if (vkCreateDescriptorSetLayout(device_, &layout, nullptr, &layout_) != VK_SUCCESS) return false;

        VkBufferCreateInfo buffer{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        buffer.size = stride_ * Capacity;
        buffer.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &buffer, nullptr, &buffer_) != VK_SUCCESS) return false;

        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device_, buffer_, &requirements);
        auto type = HostMemory(requirements.memoryTypeBits);
        if (!type) return false;
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = *type;
        if (vkAllocateMemory(device_, &allocate, nullptr, &memory_) != VK_SUCCESS
            || vkBindBufferMemory(device_, buffer_, memory_, 0) != VK_SUCCESS
            || vkMapMemory(device_, memory_, 0, VK_WHOLE_SIZE, 0, &mapped_) != VK_SUCCESS) return false;

        std::array<VkDescriptorPoolSize, 2> poolSizes{{
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, SurfaceCapacity + 1},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, SurfaceCapacity + 1}
        }};
        VkDescriptorPoolCreateInfo pool{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        pool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
        pool.maxSets = SurfaceCapacity + 1;
        pool.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
        pool.pPoolSizes = poolSizes.data();
        if (vkCreateDescriptorPool(device_, &pool, nullptr, &pool_) != VK_SUCCESS) return false;
        set_ = AllocateSet({}, 0);
        return set_ != VK_NULL_HANDLE;
    }

    std::optional<SurfaceBuffer> CreateSurface(std::span<std::byte const> data)
    {
        if (data.empty() || data.size() > maxStorageRange_) return {};
        SurfaceBuffer result;
        VkBufferCreateInfo buffer{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        buffer.size = data.size();
        buffer.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &buffer, nullptr, &result.Buffer) != VK_SUCCESS) return {};
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device_, result.Buffer, &requirements);
        auto type = HostMemory(requirements.memoryTypeBits);
        if (!type) { DestroySurface(result); return {}; }
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = requirements.size;
        allocate.memoryTypeIndex = *type;
        void* mapped{};
        if (vkAllocateMemory(device_, &allocate, nullptr, &result.Memory) != VK_SUCCESS
            || vkBindBufferMemory(device_, result.Buffer, result.Memory, 0) != VK_SUCCESS
            || vkMapMemory(device_, result.Memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            DestroySurface(result);
            return {};
        }
        std::memcpy(mapped, data.data(), data.size());
        vkUnmapMemory(device_, result.Memory);
        result.Set = AllocateSet(result.Buffer, data.size());
        if (!result.Set) { DestroySurface(result); return {}; }
        return result;
    }

    void DestroySurface(SurfaceBuffer const& surface)
    {
        if (surface.Set) vkFreeDescriptorSets(device_, pool_, 1, &surface.Set);
        if (surface.Buffer) vkDestroyBuffer(device_, surface.Buffer, nullptr);
        if (surface.Memory) vkFreeMemory(device_, surface.Memory, nullptr);
    }

    VkDescriptorSet AllocateSet(VkBuffer surface, VkDeviceSize size)
    {
        VkDescriptorSetAllocateInfo set{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        set.descriptorPool = pool_;
        set.descriptorSetCount = 1;
        set.pSetLayouts = &layout_;
        VkDescriptorSet result{};
        if (vkAllocateDescriptorSets(device_, &set, &result) != VK_SUCCESS) return {};

        VkDescriptorBufferInfo region{ buffer_, 0, RowBytes };
        VkDescriptorBufferInfo surfaceRegion{ surface, 0, size };
        std::array<VkWriteDescriptorSet, 2> writes{{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, result, 0, 0, 1,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &region, nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, result, 1, 0, 1,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &surfaceRegion, nullptr}
        }};
        vkUpdateDescriptorSets(device_, surface ? 2u : 1u, writes.data(), 0, nullptr);
        return result;
    }

    // Caller waits for device use of the allocation to finish.
    void Destroy()
    {
        if (!device_) return;
        if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
        if (mapped_) vkUnmapMemory(device_, memory_);
        if (buffer_) vkDestroyBuffer(device_, buffer_, nullptr);
        if (memory_) vkFreeMemory(device_, memory_, nullptr);
        if (layout_) vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
        *this = {};
    }

    void Begin(VkCommandBuffer command)
    {
        auto entry = allocations_.find(command);
        if (entry == allocations_.end()) return;
        free_.insert(free_.end(), entry->second.begin(), entry->second.end());
        allocations_.erase(entry);
    }

    std::optional<uint32_t> Write(VkCommandBuffer command, std::array<glm::vec4, 8> const& rows)
    {
        static_assert(sizeof(rows) == RowBytes);
        if (!mapped_) return {};
        uint32_t index{};
        if (!free_.empty()) {
            index = free_.back();
            free_.pop_back();
        } else {
            if (next_ >= Capacity) return {};
            index = next_++;
        }
        allocations_[command].push_back(index);
        auto offset = static_cast<uint32_t>(stride_ * index);
        std::memcpy(static_cast<std::byte*>(mapped_) + offset, rows.data(), sizeof(rows));
        return offset;
    }

    VkDescriptorSetLayout Layout() const { return layout_; }
    VkDescriptorSet Set() const { return set_; }
    static constexpr uint32_t SurfaceCapacity = 64;

private:
    std::optional<uint32_t> HostMemory(uint32_t mask) const
    {
        constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        std::optional<uint32_t> fallback;
        for (uint32_t i = 0; i < memoryProperties_.memoryTypeCount; ++i) {
            auto properties = memoryProperties_.memoryTypes[i].propertyFlags;
            if (!(mask & (1u << i)) || (properties & flags) != flags) continue;
            if (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) return i;
            if (!fallback) fallback = i;
        }
        return fallback;
    }

    static constexpr VkDeviceSize RowBytes = 8 * 4 * sizeof(float);
    static constexpr uint32_t Capacity = 32768;
    VkDevice device_{};
    VkBuffer buffer_{};
    VkDeviceMemory memory_{};
    VkDescriptorSetLayout layout_{};
    VkDescriptorPool pool_{};
    VkDescriptorSet set_{};
    void* mapped_{};
    VkDeviceSize stride_{};
    VkDeviceSize maxStorageRange_{};
    VkPhysicalDeviceMemoryProperties memoryProperties_{};
    uint32_t next_{};
    std::vector<uint32_t> free_;
    std::unordered_map<VkCommandBuffer, std::vector<uint32_t>> allocations_;
};
}
