#pragma once

#include <Extender/Client/IMGUI/Screenshot.inl>
#include <vulkan/vulkan.h>
#include <cstring>

BEGIN_NS(extui)

class VulkanScreenshot
{
public:
    VulkanScreenshot() = default;
    VulkanScreenshot(VulkanScreenshot const&) = delete;
    VulkanScreenshot& operator=(VulkanScreenshot const&) = delete;
    ~VulkanScreenshot() { Drain(); }

    static bool Supports(VkFormat format)
    {
        return format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB
            || format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    }

    bool Request(StringView path, bool withOverlay) { return writer_.Request(path, withOverlay); }
    bool Pending() const { return writer_.Pending(); }

    // The swapchain image must have TRANSFER_SRC usage and belong to the
    // submitting queue. Call outside a render pass. This restores its layout.
    // Poll before the borrowed fence is reset; call Submitted with the actual
    // queue submission result if Record returns true.
    bool Record(VkPhysicalDevice physicalDevice, VkDevice device, VkCommandBuffer commands,
        VkFence fence, VkImage image, VkExtent2D extent, VkFormat format, VkImageLayout layout,
        bool afterOverlay)
    {
        if (copy_) return false;
        auto path = writer_.Take(afterOverlay);
        if (!path) return false;
        auto bytes = static_cast<uint64_t>(extent.width) * extent.height;
        constexpr uint64_t MaxPixels = 64 * 1024 * 1024;
        if (!Supports(format) || !bytes || bytes > MaxPixels || !fence || !image
            || (layout != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)) {
            writer_.Abandon();
            return false;
        }

        copy_.emplace(device, fence, extent, format, bytes * 4, std::move(*path));
        auto& copy = *copy_;
        if (!CreateStaging(physicalDevice, copy)) {
            Abandon();
            return false;
        }

        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = layout;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &barrier);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, copy.Buffer, 1, &region);

        barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.dstAccessMask = layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? 0
            : VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        std::swap(barrier.oldLayout, barrier.newLayout);
        VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        host.buffer = copy.Buffer;
        host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
            | VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 1, &barrier);
        return true;
    }

    void Submitted(VkResult result)
    {
        if (!copy_) return;
        if (result == VK_SUCCESS) copy_->Submitted = true;
        else Abandon();
    }

    void Poll()
    {
        if (!copy_ || !copy_->Submitted) return;
        auto status = vkGetFenceStatus(copy_->Device, copy_->Fence);
        if (status == VK_SUCCESS) Finish();
        else if (status != VK_NOT_READY) Abandon();
    }

    // Call before releasing swapchain resources, especially the borrowed fence.
    void Drain()
    {
        if (!copy_) {
            if (writer_.Take(false) || writer_.Take(true)) writer_.Abandon();
            return;
        }
        if (copy_->Submitted && vkWaitForFences(copy_->Device, 1, &copy_->Fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS) {
            Finish();
        } else {
            Abandon();
        }
    }

private:
    struct Copy
    {
        VkDevice Device;
        VkFence Fence;
        VkExtent2D Extent;
        VkFormat Format;
        VkDeviceSize Bytes;
        STDString Path;
        VkBuffer Buffer{};
        VkDeviceMemory Memory{};
        bool Coherent{};
        bool Submitted{};

        ~Copy()
        {
            if (Buffer) vkDestroyBuffer(Device, Buffer, nullptr);
            if (Memory) vkFreeMemory(Device, Memory, nullptr);
        }
    };

    static bool CreateStaging(VkPhysicalDevice physicalDevice, Copy& copy)
    {
        VkBufferCreateInfo desc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        desc.size = copy.Bytes;
        desc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        desc.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(copy.Device, &desc, nullptr, &copy.Buffer) != VK_SUCCESS) return false;

        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(copy.Device, copy.Buffer, &requirements);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memory);
        std::optional<uint32_t> hostType;
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            auto flags = memory.memoryTypes[i].propertyFlags;
            if (!(requirements.memoryTypeBits & (1u << i)) || !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) continue;
            if (!hostType) hostType = i;
            if (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) {
                hostType = i;
                copy.Coherent = true;
                break;
            }
        }
        if (!hostType) return false;
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = *hostType;
        return vkAllocateMemory(copy.Device, &allocation, nullptr, &copy.Memory) == VK_SUCCESS
            && vkBindBufferMemory(copy.Device, copy.Buffer, copy.Memory, 0) == VK_SUCCESS;
    }

    void Abandon()
    {
        copy_.reset();
        writer_.Abandon();
    }

    void Finish()
    {
        auto& copy = *copy_;
        std::vector<uint8_t> bytes(static_cast<size_t>(copy.Bytes));
        void* mapped{};
        if (vkMapMemory(copy.Device, copy.Memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            Abandon();
            return;
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = copy.Memory;
        range.size = VK_WHOLE_SIZE;
        bool ready = copy.Coherent || vkInvalidateMappedMemoryRanges(copy.Device, 1, &range) == VK_SUCCESS;
        if (ready) std::memcpy(bytes.data(), mapped, bytes.size());
        vkUnmapMemory(copy.Device, copy.Memory);
        if (!ready) {
            Abandon();
            return;
        }
        auto bgra = copy.Format == VK_FORMAT_B8G8R8A8_UNORM || copy.Format == VK_FORMAT_B8G8R8A8_SRGB;
        writer_.Finish(std::move(copy.Path), copy.Extent.width, copy.Extent.height, std::move(bytes),
            [bgra](auto const& raw, auto& rgba) {
                rgba = raw;
                for (size_t i = 0; i < rgba.size(); i += 4) {
                    if (bgra) std::swap(rgba[i], rgba[i + 2]);
                    rgba[i + 3] = 255;
                }
                return true;
            });
        copy_.reset();
    }

    ScreenshotWriter writer_;
    std::optional<Copy> copy_;
};

END_NS()
