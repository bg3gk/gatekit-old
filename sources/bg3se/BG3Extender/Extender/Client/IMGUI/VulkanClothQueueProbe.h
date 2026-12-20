#pragma once

#include <vulkan/vulkan.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace bg3se::vulkan_cloth_queue_probe
{
// Identifies the queue and command buffer that submit a native cloth clone.
// The owner retains both buffers throughout the observation.
struct Copy
{
    VkBuffer Source{};
    VkBuffer Destination{};
    VkDeviceSize Size{};
};

struct Submission
{
    VkQueue Queue{};
    VkCommandBuffer Primary{};
    VkCommandBuffer CopyCommand{};
    VkFence Fence{};
};

class Probe
{
public:
    std::optional<uint32_t> Arm(Copy copy)
    {
        if (!copy.Source || !copy.Destination || copy.Source == copy.Destination || !copy.Size) return {};
        std::lock_guard lock(mutex_);
        if (active_) return {};
        if (++serial_ == 0) ++serial_;
        copy_ = copy;
        active_.store(true, std::memory_order_release);
        return serial_;
    }

    void Begin(VkCommandBuffer command)
    {
        if (!active_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mutex_);
        std::erase_if(commands_, [command](auto const& entry) {
            return entry.first == command || entry.second == command;
        });
    }

    bool RecordCopy(VkCommandBuffer command, VkBuffer source, VkBuffer destination,
        uint32_t count, VkBufferCopy const* regions)
    {
        if (!active_.load(std::memory_order_acquire)) return false;
        std::lock_guard lock(mutex_);
        if (!active_ || observed_ || copy_.Source != source || copy_.Destination != destination) return false;
        if (count != 1 || !regions || regions[0].srcOffset != 0
            || regions[0].dstOffset != 0 || regions[0].size != copy_.Size) return false;
        Remember(command, command);
        return true;
    }

    void Execute(VkCommandBuffer primary, uint32_t count, VkCommandBuffer const* secondary)
    {
        if (!active_.load(std::memory_order_acquire) || !secondary) return;
        std::lock_guard lock(mutex_);
        if (!active_ || observed_) return;
        for (uint32_t i = 0; i < count; ++i) {
            auto copy = commands_.find(secondary[i]);
            if (copy != commands_.end()) {
                Remember(primary, copy->second);
                return;
            }
        }
    }

    void Submitted(VkQueue queue, uint32_t count, VkSubmitInfo const* submits, VkFence fence)
    {
        if (!active_.load(std::memory_order_acquire) || !submits) return;
        std::lock_guard lock(mutex_);
        if (!active_ || observed_) return;
        for (uint32_t i = 0; i < count; ++i) {
            auto const& submit = submits[i];
            for (uint32_t j = 0; j < submit.commandBufferCount; ++j) {
                if (Observe(queue, submit.pCommandBuffers[j], fence)) return;
            }
        }
    }

    void Submitted(VkQueue queue, uint32_t count, VkSubmitInfo2KHR const* submits, VkFence fence)
    {
        if (!active_.load(std::memory_order_acquire) || !submits) return;
        std::lock_guard lock(mutex_);
        if (!active_ || observed_) return;
        for (uint32_t i = 0; i < count; ++i) {
            auto const& submit = submits[i];
            for (uint32_t j = 0; j < submit.commandBufferInfoCount; ++j) {
                if (Observe(queue, submit.pCommandBufferInfos[j].commandBuffer, fence)) return;
            }
        }
    }

    std::optional<Submission> Take(uint32_t ticket)
    {
        std::lock_guard lock(mutex_);
        if (!active_ || ticket != serial_ || !observed_) return {};
        auto result = observed_;
        ResetLocked();
        return result;
    }

    bool Cancel(uint32_t ticket)
    {
        std::lock_guard lock(mutex_);
        if (!active_ || ticket != serial_) return false;
        ResetLocked();
        return true;
    }

    void Reset()
    {
        std::lock_guard lock(mutex_);
        ResetLocked();
    }

private:
    bool Observe(VkQueue queue, VkCommandBuffer command, VkFence fence)
    {
        auto copy = commands_.find(command);
        if (copy == commands_.end()) return false;
        observed_ = Submission{queue, command, copy->second, fence};
        commands_.clear();
        return true;
    }

    void Remember(VkCommandBuffer command, VkCommandBuffer copyCommand)
    {
        // One native copy normally records once. Bound bookkeeping if the
        // engine records repeated copies or reuses secondary command buffers.
        if (commands_.size() < 32) commands_.try_emplace(command, copyCommand);
    }

    void ResetLocked()
    {
        active_.store(false, std::memory_order_release);
        copy_ = {};
        observed_.reset();
        commands_.clear();
    }

    std::mutex mutex_;
    std::atomic_bool active_{false};
    uint32_t serial_{};
    Copy copy_;
    std::unordered_map<VkCommandBuffer, VkCommandBuffer> commands_;
    std::optional<Submission> observed_;
};
}
