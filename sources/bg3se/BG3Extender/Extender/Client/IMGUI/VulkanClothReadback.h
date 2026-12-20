#pragma once

#include <Extender/Client/IMGUI/VulkanClothQueueProbe.h>
#include <Extender/Client/IMGUI/VulkanRigidReadback.h>

namespace bg3se::vulkan_cloth_readback
{
struct BufferHeader
{
    VkBuffer Handle{};
    std::byte Reserved[0x14]{};
    uint32_t Bytes{};
};
static_assert(offsetof(BufferHeader, Bytes) == 0x1c);

inline std::optional<BufferHeader> ReadBuffer(void const* wrapper)
{
    BufferHeader buffer;
    SIZE_T read{};
    if (!wrapper || !ReadProcessMemory(GetCurrentProcess(), wrapper, &buffer, sizeof(buffer), &read)
        || read != sizeof(buffer) || !buffer.Handle) return {};
    return buffer;
}

struct Native
{
    void* (*Allocate)(uint32_t, uint8_t, bool, void const*){};
    bool (*Copy)(void const*, void*){};
    void (*Release)(void**){};
    explicit operator bool() const { return Allocate && Copy && Release; }
};

struct Source
{
    void const* PositionWrapper{};
    VkBuffer Indices{};
};

class Runtime
{
    using Probe = vulkan_cloth_queue_probe::Probe;
    using VisualPin = vulkan_rigid_readback::VisualPin;

    struct Clone
    {
        Clone(void* wrapper, Native native) : Wrapper(wrapper), Release(native.Release) {}
        ~Clone() { if (Wrapper) Release(&Wrapper); }

        void* Wrapper;
        decltype(Native::Release) Release;
        Probe Tracking;
        uint32_t Ticket{};
        bool Matched{};
    };

    struct Job
    {
        Job(uint32_t ticket, std::vector<cloth_readback::Mesh> meshes, std::vector<VisualPin> indexResources)
            : IndexResources(std::move(indexResources)),
              Copy({}, VisualPin{}, cloth_readback::Request{ticket, std::move(meshes)})
        {}

        std::vector<VisualPin> IndexResources;
        std::vector<std::unique_ptr<Clone>> Clones;
        vulkan_rigid_readback::Copy Copy;
        bool Issued{};
        bool Canceled{};
    };

public:
    void Install(Native native, VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t family)
    {
        std::lock_guard lock(mutex_);
        native_ = native;
        physical_ = physical;
        device_ = device;
        queue_ = queue;
        family_ = family;
        ready_ = native && physical && device && queue;
    }

    bool Ready() const { return ready_; }

    std::optional<uint32_t> Request(std::vector<cloth_readback::Mesh> meshes,
        std::vector<Source> sources, std::vector<VisualPin> indexResources)
    {
        if (!ready_ || meshes.empty() || meshes.size() != sources.size()) return {};
        std::unique_lock lock(mutex_);
        if (!ready_ || pending_ || completed_) return {};
        auto native = native_;
        if (++serial_ == 0) ++serial_;
        auto job = std::make_shared<Job>(serial_, std::move(meshes), std::move(indexResources));
        for (size_t i = 0; i < sources.size(); ++i) {
            auto const& item = sources[i];
            auto bytes = job->Copy.request.meshes[i].positions.bytes;
            auto source = ReadBuffer(item.PositionWrapper);
            if (!bytes || bytes > cloth_readback::ByteLimit || !source || source->Bytes != bytes) return {};
            // This is the usage passed by the native StoreClothSystem.
            constexpr uint8_t nativeStoreUsage = 1;
            auto clone = std::make_unique<Clone>(
                native.Allocate(static_cast<uint32_t>(bytes), nativeStoreUsage, false, nullptr), native);
            auto destination = ReadBuffer(clone->Wrapper);
            if (!destination || destination->Bytes != bytes) return {};
            auto ticket = clone->Tracking.Arm({source->Handle, destination->Handle, bytes});
            if (!ticket) return {};
            clone->Ticket = *ticket;
            job->Copy.sources.push_back({destination->Handle, item.Indices});
            job->Clones.push_back(std::move(clone));
        }
        pending_ = job;
        active_ = true;
        lock.unlock();

        // Native copy submission can run inline on a renderer thread. Publish
        // every destination before the first call and avoid holding the mutex.
        bool success = true;
        for (size_t i = 0; i < sources.size(); ++i) {
            if (!native.Copy(sources[i].PositionWrapper, job->Clones[i]->Wrapper)) {
                success = false;
                break;
            }
        }
        lock.lock();
        if (pending_ != job) return {};
        job->Issued = true;
        if (!success) job->Copy.request.failed = true;
        return job->Copy.request.id;
    }

    std::optional<cloth_readback::Request> Take(uint32_t ticket)
    {
        std::lock_guard lock(mutex_);
        if (!completed_ || completed_->id != ticket) return {};
        auto result = std::move(completed_);
        completed_.reset();
        active_ = pending_ != nullptr;
        return result;
    }

    bool Cancel(uint32_t ticket)
    {
        std::lock_guard lock(mutex_);
        if (completed_ && completed_->id == ticket) {
            completed_.reset();
            active_ = pending_ != nullptr;
            return true;
        }
        if (!pending_ || pending_->Copy.request.id != ticket || pending_->Canceled) return false;
        pending_->Canceled = true;
        return true;
    }

    void Reset()
    {
        std::shared_ptr<Job> job;
        {
            std::lock_guard lock(mutex_);
            ready_ = false;
            active_ = false;
            job = std::move(pending_);
            completed_.reset();
        }
    }

    void Begin(VkCommandBuffer command)
    {
        Track([&](Probe& probe) { probe.Begin(command); });
    }

    void Copy(VkCommandBuffer command, VkBuffer source, VkBuffer destination, uint32_t count,
        VkBufferCopy const* regions)
    {
        Track([&](Probe& probe) { probe.RecordCopy(command, source, destination, count, regions); });
    }

    void Execute(VkCommandBuffer command, uint32_t count, VkCommandBuffer const* secondaries)
    {
        Track([&](Probe& probe) { probe.Execute(command, count, secondaries); });
    }

    template<class VkSubmission>
    void Submitted(VkQueue queue, uint32_t count, VkSubmission const* submissions, VkFence fence)
    {
        if (writingStaging_ || !active_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mutex_);
        auto job = pending_.get();
        if (!job || job->Copy.submitted || job->Copy.request.failed || job->Canceled) return;
        bool allOnGraphics = true;
        for (auto& clone : job->Clones) {
            if (!clone->Matched) {
                clone->Tracking.Submitted(queue, count, submissions, fence);
                if (auto match = clone->Tracking.Take(clone->Ticket)) {
                    if (match->Queue != queue_) {
                        job->Copy.request.failed = true;
                        return;
                    }
                    clone->Matched = true;
                }
            }
            allOnGraphics &= clone->Matched;
        }
        if (!job->Issued || !allOnGraphics || queue != queue_) return;
        struct Scope
        {
            Scope() { writingStaging_ = true; }
            ~Scope() { writingStaging_ = false; }
        } scope;
        // Execute from the original submitting thread, immediately after
        // the engine releases the queue from the matching submit call.
        if (!vulkan_rigid_readback::Record(job->Copy, physical_, device_, queue_, family_))
            job->Copy.request.failed = true;
    }

    void Present()
    {
        if (!active_.load(std::memory_order_acquire)) return;
        std::shared_ptr<Job> finished;
        {
            std::lock_guard lock(mutex_);
            if (completed_ && ++completed_->frames > 120) {
                completed_.reset();
                active_ = pending_ != nullptr;
            }
            auto job = pending_.get();
            if (!job || !job->Issued) return;
            auto& copy = job->Copy;
            if (copy.submitted) {
                auto status = vkGetFenceStatus(device_, copy.fence);
                if (status == VK_NOT_READY) return;
                copy.submitted = false;
                copy.request.complete = !job->Canceled && status == VK_SUCCESS
                    && vulkan_rigid_readback::Download(copy);
            } else if (!job->Canceled && !copy.request.failed && ++copy.request.frames <= 120) {
                return;
            }
            if (!job->Canceled) {
                copy.request.failed = !copy.request.complete;
                completed_ = std::move(copy.request);
                completed_->frames = 0;
            }
            finished = std::move(pending_);
            active_ = completed_.has_value();
        }
    }

private:
    template<class Observer>
    void Track(Observer observer)
    {
        if (writingStaging_ || !active_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mutex_);
        if (!pending_ || pending_->Copy.submitted || pending_->Canceled) return;
        for (auto& clone : pending_->Clones) {
            if (!clone->Matched) observer(clone->Tracking);
        }
    }

    static inline thread_local bool writingStaging_{};
    std::mutex mutex_;
    std::atomic_bool ready_{false};
    std::atomic_bool active_{false};
    Native native_;
    VkPhysicalDevice physical_{};
    VkDevice device_{};
    VkQueue queue_{};
    uint32_t family_{};
    uint32_t serial_{};
    std::shared_ptr<Job> pending_;
    std::optional<cloth_readback::Request> completed_;
};

inline Runtime instance;
}
