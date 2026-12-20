#pragma once

#include <Extender/Client/IMGUI/DX11DrawTracking.h>
#include <Extender/Client/IMGUI/VulkanClothReadback.h>

namespace bg3se::vulkan_cloth_queue
{
enum class NativeStoreTag {};
enum class NativeCopyTag {};
enum class CopyBufferTag {};
enum class ExecuteCommandsTag {};
enum class SubmitTag {};
enum class Submit2Tag {};

using NativeStoreHook = WrappableFunction<NativeStoreTag, void(void*, void*)>;
using NativeCopyHook = WrappableFunction<NativeCopyTag, bool(void*, void*)>;
using CopyBufferHook = WrappableFunction<CopyBufferTag, decltype(vkCmdCopyBuffer)>;
using ExecuteCommandsHook = WrappableFunction<ExecuteCommandsTag, decltype(vkCmdExecuteCommands)>;
using SubmitHook = WrappableFunction<SubmitTag, decltype(vkQueueSubmit)>;
using Submit2Hook = WrappableFunction<Submit2Tag, decltype(vkQueueSubmit2KHR)>;
}

namespace bg3se
{
inline vulkan_cloth_queue::NativeStoreHook* vulkan_cloth_queue::NativeStoreHook::gHook;
inline vulkan_cloth_queue::NativeCopyHook* vulkan_cloth_queue::NativeCopyHook::gHook;
inline vulkan_cloth_queue::CopyBufferHook* vulkan_cloth_queue::CopyBufferHook::gHook;
inline vulkan_cloth_queue::ExecuteCommandsHook* vulkan_cloth_queue::ExecuteCommandsHook::gHook;
inline vulkan_cloth_queue::SubmitHook* vulkan_cloth_queue::SubmitHook::gHook;
inline vulkan_cloth_queue::Submit2Hook* vulkan_cloth_queue::Submit2Hook::gHook;
}

namespace bg3se::vulkan_cloth_queue
{
class Observation
{
public:
    bool Install(VkDevice device, void* nativeStore, void* nativeCopy)
    {
        if (!device || copy_.IsWrapped()) return false;
        auto copy = reinterpret_cast<void*>(vkGetDeviceProcAddr(device, "vkCmdCopyBuffer"));
        auto execute = reinterpret_cast<void*>(vkGetDeviceProcAddr(device, "vkCmdExecuteCommands"));
        auto submit = reinterpret_cast<void*>(vkGetDeviceProcAddr(device, "vkQueueSubmit"));
        auto submit2 = reinterpret_cast<void*>(vkGetDeviceProcAddr(device, "vkQueueSubmit2KHR"));
        if (!copy || !execute || !submit || !submit2 || submit2 == submit) return false;
        if (nativeStore && nativeCopy) {
            store_.SetWrapper(&Store, this);
            nativeCopy_.SetWrapper(&NativeCopy, this);
        }
        copy_.SetPreHook(&Observation::Copy, this);
        execute_.SetPreHook(&Observation::Execute, this);
        submit_.SetPostHook(&Observation::Submitted, this);
        submit2_.SetPostHook(&Observation::Submitted2, this);
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return false;
        if (nativeStore && nativeCopy) {
            store_.Wrap(nativeStore);
            nativeCopy_.Wrap(nativeCopy);
        }
        copy_.Wrap(copy);
        execute_.Wrap(execute);
        submit_.Wrap(submit);
        submit2_.Wrap(submit2);
        ready_ = transaction.Commit() && copy_.IsWrapped() && execute_.IsWrapped()
            && submit_.IsWrapped() && submit2_.IsWrapped();
        if (!ready_) Uninstall();
        return ready_;
    }

    void Uninstall()
    {
        ready_ = false;
        vulkan_cloth_readback::instance.Reset();
        if (!(store_.IsWrapped() || nativeCopy_.IsWrapped() || copy_.IsWrapped()
            || execute_.IsWrapped() || submit_.IsWrapped() || submit2_.IsWrapped())) return;
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return;
        store_.Unwrap();
        nativeCopy_.Unwrap();
        copy_.Unwrap();
        execute_.Unwrap();
        submit_.Unwrap();
        submit2_.Unwrap();
        if (!transaction.Commit()) return;
        store_.ClearHook();
        nativeCopy_.ClearHook();
        copy_.ClearHook();
        execute_.ClearHook();
        submit_.ClearHook();
        submit2_.ClearHook();
        probe_.Reset();
        ticket_ = 0;
        completed_ = false;
    }

    void Begin(VkCommandBuffer command)
    {
        if (ready_) {
            vulkan_cloth_readback::instance.Begin(command);
            probe_.Begin(command);
        }
    }

    void Present(VkQueue renderQueue)
    {
        vulkan_cloth_readback::instance.Present();
        auto ticket = ticket_.load(std::memory_order_acquire);
        if (!ticket) return;
        if (auto match = probe_.Take(ticket)) {
            completed_ = true;
            ticket_ = 0;
            INFO("Vulkan cloth clone submitted: graphics queue %u, secondary command %u, native fence %u; copies %u, matching handles %u, exact copies %u, submits %u, submits2 %u",
                unsigned(match->Queue == renderQueue), unsigned(match->Primary != match->CopyCommand),
                unsigned(match->Fence != VK_NULL_HANDLE), copyCalls_.load(), pairCalls_.load(),
                exactCopies_.load(), submitCalls_.load(), submit2Calls_.load());
        } else if (frames_.fetch_add(1, std::memory_order_relaxed) >= 120 && probe_.Cancel(ticket)) {
            ticket_ = 0;
            INFO("Vulkan cloth clone not observed within 120 frames: copies %u, matching handles %u, exact copies %u, submits %u, submits2 %u",
                copyCalls_.load(), pairCalls_.load(), exactCopies_.load(), submitCalls_.load(), submit2Calls_.load());
        }
    }

private:
    static void Store(Observation*, NativeStoreHook::BaseFuncType* next, void* system, void* view)
    {
        struct Scope
        {
            Scope() { ++storeDepth_; }
            ~Scope() { --storeDepth_; }
        } scope;
        next(system, view);
    }

    static bool NativeCopy(Observation* self, NativeCopyHook::BaseFuncType* next, void* source, void* destination)
    {
        uint32_t ticket{};
        if (storeDepth_ && self->ready_ && !self->completed_ && !self->ticket_) {
            auto read = vulkan_cloth_readback::ReadBuffer(source);
            auto write = vulkan_cloth_readback::ReadBuffer(destination);
            if (read && write && read->Bytes && read->Bytes == write->Bytes && read->Bytes % 20 == 0) {
                auto armed = self->probe_.Arm({read->Handle, write->Handle, read->Bytes});
                if (armed) {
                    ticket = *armed;
                    self->frames_ = 0;
                    self->copyCalls_ = 0;
                    self->pairCalls_ = 0;
                    self->exactCopies_ = 0;
                    self->submitCalls_ = 0;
                    self->submit2Calls_ = 0;
                    self->source_ = read->Handle;
                    self->destination_ = write->Handle;
                    self->ticket_.store(ticket, std::memory_order_release);
                    INFO("Vulkan native cloth clone requested: %u vertices", read->Bytes / 20);
                }
            }
        }
        auto copied = next(source, destination);
        if (!copied && ticket && self->probe_.Cancel(ticket)) self->ticket_ = 0;
        return copied;
    }

    void Copy(VkCommandBuffer command, VkBuffer source, VkBuffer destination, uint32_t count, VkBufferCopy const* regions)
    {
        if (!ready_) return;
        vulkan_cloth_readback::instance.Copy(command, source, destination, count, regions);
        if (!ticket_) return;
        ++copyCalls_;
        if (source_ == source && destination_ == destination) ++pairCalls_;
        if (probe_.RecordCopy(command, source, destination, count, regions)) ++exactCopies_;
    }

    void Execute(VkCommandBuffer command, uint32_t count, VkCommandBuffer const* secondaries)
    {
        if (!ready_) return;
        vulkan_cloth_readback::instance.Execute(command, count, secondaries);
        probe_.Execute(command, count, secondaries);
    }

    void Submitted(VkQueue queue, uint32_t count, VkSubmitInfo const* submits, VkFence fence, VkResult result)
    {
        if (!ready_ || result != VK_SUCCESS) return;
        vulkan_cloth_readback::instance.Submitted(queue, count, submits, fence);
        if (!ticket_) return;
        ++submitCalls_;
        probe_.Submitted(queue, count, submits, fence);
    }

    void Submitted2(VkQueue queue, uint32_t count, VkSubmitInfo2KHR const* submits, VkFence fence, VkResult result)
    {
        if (!ready_ || result != VK_SUCCESS) return;
        vulkan_cloth_readback::instance.Submitted(queue, count, submits, fence);
        if (!ticket_) return;
        ++submit2Calls_;
        probe_.Submitted(queue, count, submits, fence);
    }

    static inline thread_local unsigned storeDepth_{};
    vulkan_cloth_queue_probe::Probe probe_;
    std::atomic_bool ready_{false};
    std::atomic_bool completed_{false};
    std::atomic<uint32_t> ticket_{};
    std::atomic<unsigned> frames_{};
    std::atomic<VkBuffer> source_{};
    std::atomic<VkBuffer> destination_{};
    std::atomic<unsigned> copyCalls_{};
    std::atomic<unsigned> pairCalls_{};
    std::atomic<unsigned> exactCopies_{};
    std::atomic<unsigned> submitCalls_{};
    std::atomic<unsigned> submit2Calls_{};
    NativeStoreHook store_;
    NativeCopyHook nativeCopy_;
    CopyBufferHook copy_;
    ExecuteCommandsHook execute_;
    SubmitHook submit_;
    Submit2Hook submit2_;
};
}
