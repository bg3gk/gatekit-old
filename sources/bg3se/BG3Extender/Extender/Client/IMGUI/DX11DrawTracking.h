#pragma once

#include <CoreLib/Wrappers.h>
#include <Extender/Client/IMGUI/AttachmentClip.h>
#include <Extender/Client/IMGUI/InstanceCullBatch.h>
#include <GameDefinitions/Render.h>
#include <TlHelp32.h>
#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

BEGIN_SE()

enum class TrackRenderableTag {};
enum class TrackDrawTag {};
enum class TrackDrawInstancedTag {};
enum class TrackPacketTag {};
enum class TrackDispatchTag {};
enum class TrackCullSetTag {};

using TrackRenderable = WrappableFunction<TrackRenderableTag, void(void*, RenderableObject* const*, void const*, void const*)>;
using TrackDraw = WrappableFunction<TrackDrawTag, void(BasicModel*, void*)>;
using TrackDrawInstanced = WrappableFunction<TrackDrawInstancedTag, void(BasicModel*, void*, uint32_t)>;
using TrackPacket = WrappableFunction<TrackPacketTag, void*(void*, size_t, size_t)>;
using TrackDispatch = WrappableFunction<TrackDispatchTag, size_t(void*, uint8_t, void const*)>;
using TrackCullSet = WrappableFunction<TrackCullSetTag, void(void*, void const*, int, int, void*)>;

TrackRenderable* TrackRenderable::gHook;
TrackDraw* TrackDraw::gHook;
TrackDrawInstanced* TrackDrawInstanced::gHook;
TrackPacket* TrackPacket::gHook;
TrackDispatch* TrackDispatch::gHook;
TrackCullSet* TrackCullSet::gHook;

namespace dx11_draw_tracking
{
    class Transaction
    {
    public:
        Transaction()
        {
            auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
            if (snapshot != INVALID_HANDLE_VALUE) {
                THREADENTRY32 entry{};
                entry.dwSize = sizeof(entry);
                if (Thread32First(snapshot, &entry)) {
                    do {
                        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
                        auto thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, entry.th32ThreadID);
                        if (thread) threads_.push_back(thread);
                    } while (Thread32Next(snapshot, &entry));
                }
                CloseHandle(snapshot);
            }
            open_ = DetourTransactionBegin() == NO_ERROR;
            if (open_) {
                DetourUpdateThread(GetCurrentThread());
                for (auto thread : threads_) DetourUpdateThread(thread);
            }
        }

        ~Transaction()
        {
            if (open_) DetourTransactionAbort();
            for (auto thread : threads_) CloseHandle(thread);
        }

        explicit operator bool() const { return open_; }

        bool Commit()
        {
            if (!open_) return false;
            open_ = false;
            return DetourTransactionCommit() == NO_ERROR;
        }

    private:
        bool open_{};
        std::vector<HANDLE> threads_;
    };

    struct ConvexPlanes : attachment_clip::Shape
    {
        uint32_t Pass{};
        uint16_t ShaderFlag{};

        bool IsShadow() const { return Pass == 2 && ShaderFlag == 0x20; }
    };

    struct Symbols
    {
        void* Render{};
        void* Draw{};
        void* DrawInstanced{};
        void* AddCommand{};
        void* Dispatch{};
        void* CullSet{};
    };

    struct InstanceMask
    {
        uint32_t Index;
        ConvexPlanes Planes;
    };

    struct MixedBatch
    {
        uint32_t Count;
        std::vector<InstanceMask> Masks;
    };

    class Tracker
    {
    public:
        using Select = std::optional<ConvexPlanes>(*)(RenderableObject const&, void const* renderContext);
        using Observe = void(*)(uint8_t opcode, void const* packet);

        bool Install(Symbols const& symbols, Select select, Observe observe)
        {
            if (!symbols.Render || !symbols.Draw || !symbols.DrawInstanced || !symbols.AddCommand || !symbols.Dispatch || !select)
                return false;
            if (render_.IsWrapped()) return true;

            select_ = select;
            observe_ = observe;
            render_.SetWrapper(&Render, this);
            draw_.SetWrapper(&Draw, this);
            drawInstanced_.SetWrapper(&DrawInstanced, this);
            addCommand_.SetWrapper(&AddCommand, this);
            dispatch_.SetWrapper(&Dispatch, this);
            cullSet_.SetWrapper(&CullSet, this);
            Transaction transaction;
            if (!transaction) return false;
            render_.Wrap(symbols.Render);
            draw_.Wrap(symbols.Draw);
            drawInstanced_.Wrap(symbols.DrawInstanced);
            addCommand_.Wrap(symbols.AddCommand);
            dispatch_.Wrap(symbols.Dispatch);
            if (symbols.CullSet) cullSet_.Wrap(symbols.CullSet);
            if (!transaction.Commit()) return false;
            if (render_.IsWrapped() && draw_.IsWrapped() && drawInstanced_.IsWrapped()
                && addCommand_.IsWrapped() && dispatch_.IsWrapped()) return true;
            Uninstall();
            return false;
        }

        void Uninstall()
        {
            if (!(render_.IsWrapped() || draw_.IsWrapped() || drawInstanced_.IsWrapped()
                || addCommand_.IsWrapped() || dispatch_.IsWrapped() || cullSet_.IsWrapped())) return;
            Transaction transaction;
            if (!transaction) return;
            dispatch_.Unwrap();
            cullSet_.Unwrap();
            addCommand_.Unwrap();
            drawInstanced_.Unwrap();
            draw_.Unwrap();
            render_.Unwrap();
            transaction.Commit();
            render_.ClearHook();
            draw_.ClearHook();
            drawInstanced_.ClearHook();
            addCommand_.ClearHook();
            dispatch_.ClearHook();
            cullSet_.ClearHook();
            std::lock_guard lock(mutex_);
            packets_.clear();
            hasPackets_.store(false, std::memory_order_relaxed);
        }

        static ConvexPlanes const* Current() { return current_; }
        static MixedBatch const* CurrentBatch() { return currentBatch_; }

    private:
        static void CullSet(Tracker*, TrackCullSet::BaseFuncType* next,
            void* set, void const* context, int first, int count, void* instanceBuffer)
        {
            auto previous = cullRange_;
            cullRange_ = instance_cull_batch::Range(set, context, first, count);
            next(set, context, first, count, instanceBuffer);
            cullRange_ = previous;
        }

        std::optional<ConvexPlanes> SelectPlanes(RenderableObject const& drawable, void const* context)
        {
            auto planes = select_(drawable, context);
            if (planes) {
                planes->Pass = instance_cull_batch::Read<uint32_t>(context, 0x08);
                planes->ShaderFlag = instance_cull_batch::Read<uint16_t>(context, 0x0c);
            }
            return planes;
        }

        static void Render(Tracker* self, TrackRenderable::BaseFuncType* next, void* object,
            RenderableObject* const* drawData, void const* context, void const* instancing)
        {
            auto* drawable = drawData ? *drawData : nullptr;
            auto previous = scope_;
            scope_ = {};
            if (drawable && context) {
                scope_.Model = drawable->Model;
                scope_.Buffer = *static_cast<void* const*>(context);
                if (object == drawable && instancing && instance_cull_batch::Read<uint32_t>(instancing, 0x14) > 1) {
                    if (auto batch = cullRange_.Resolve(drawData, context, instancing)) {
                        MixedBatch masks{batch->Count, {}};
                        for (uint32_t i = 0; i < batch->Count; ++i) {
                            auto member = batch->Drawable(i);
                            if (!member || member->Model != scope_.Model) {
                                masks.Masks.clear();
                                break;
                            }
                            if (auto planes = self->SelectPlanes(*member, context)) {
                                masks.Masks.push_back({i, std::move(*planes)});
                            }
                        }
                        if (!masks.Masks.empty()) scope_.Batch = std::make_shared<MixedBatch const>(std::move(masks));
                    }
                } else {
                    scope_.Planes = self->SelectPlanes(*drawable, context);
                }
            }
            next(object, drawData, context, instancing);
            scope_ = previous;
        }

        static void Draw(Tracker* self, TrackDraw::BaseFuncType* next, BasicModel* model, void* buffer)
        {
            self->Record(model, buffer, 0x28, 1, [&] { next(model, buffer); });
        }

        static void DrawInstanced(Tracker* self, TrackDrawInstanced::BaseFuncType* next,
            BasicModel* model, void* buffer, uint32_t count)
        {
            self->Record(model, buffer, 0x29, count, [&] { next(model, buffer, count); });
        }

        template<class Function>
        void Record(BasicModel* model, void* buffer, uint32_t opcode, uint32_t count, Function next)
        {
            auto previous = allocation_;
            auto eligible = count == 1 ? scope_.Planes.has_value() : scope_.Batch && scope_.Batch->Count == count;
            allocation_ = eligible && scope_.Model == model && scope_.Buffer == buffer
                ? Allocation{ static_cast<std::byte*>(buffer) + sizeof(void*), nullptr, opcode } : Allocation{};
            next();
            if (allocation_.Packet && *static_cast<uint8_t*>(allocation_.Packet) == opcode) {
                std::lock_guard lock(mutex_);
                if (packets_.size() < 8192)
                    packets_.insert_or_assign(allocation_.Packet, Packet{buffer, opcode, scope_.Planes, scope_.Batch});
                hasPackets_.store(!packets_.empty(), std::memory_order_relaxed);
            }
            allocation_ = previous;
        }

        static void* AddCommand(Tracker* self, TrackPacket::BaseFuncType* next, void* allocator, size_t bytes, size_t alignment)
        {
            auto packet = next(allocator, bytes, alignment);
            if (!packet) return packet;
            if (self->hasPackets_.load(std::memory_order_relaxed)) {
                // A page can be reused when the engine drops a command list.
                std::lock_guard lock(self->mutex_);
                self->packets_.erase(packet);
                self->hasPackets_.store(!self->packets_.empty(), std::memory_order_relaxed);
            }
            size_t expected = allocation_.Opcode == 0x28 ? 0x10 : 0x18;
            if (allocator == allocation_.Allocator && bytes == expected && alignment == 4)
                allocation_.Packet = packet;
            return packet;
        }

        static size_t Dispatch(Tracker* self, TrackDispatch::BaseFuncType* next,
            void* buffer, uint8_t opcode, void const* address)
        {
            if (opcode == 5 && self->observe_) self->observe_(static_cast<uint8_t>(opcode), address);
            std::optional<Packet> packet;
            if ((opcode == 0x28 || opcode == 0x29) && self->hasPackets_.load(std::memory_order_relaxed)) {
                std::lock_guard lock(self->mutex_);
                auto it = self->packets_.find(address);
                if (it != self->packets_.end()) {
                    if (it->second.Buffer == buffer && it->second.Opcode == opcode)
                        packet = std::move(it->second);
                    self->packets_.erase(it);
                    self->hasPackets_.store(!self->packets_.empty(), std::memory_order_relaxed);
                }
            }
            auto previous = current_;
            auto previousBatch = currentBatch_;
            current_ = packet && packet->Planes ? &*packet->Planes : nullptr;
            currentBatch_ = packet ? packet->Batch.get() : nullptr;
            auto consumed = next(buffer, opcode, address);
            current_ = previous;
            currentBatch_ = previousBatch;
            return consumed;
        }

        struct Scope
        {
            BasicModel* Model{};
            void* Buffer{};
            std::optional<ConvexPlanes> Planes{};
            std::shared_ptr<MixedBatch const> Batch;
        };

        struct Allocation
        {
            void* Allocator{};
            void* Packet{};
            uint32_t Opcode{};
        };

        struct Packet
        {
            void* Buffer;
            uint32_t Opcode;
            std::optional<ConvexPlanes> Planes;
            std::shared_ptr<MixedBatch const> Batch;
        };

        static thread_local Scope scope_;
        static thread_local Allocation allocation_;
        static inline thread_local ConvexPlanes const* current_{};
        static inline thread_local MixedBatch const* currentBatch_{};
        static inline thread_local instance_cull_batch::Range cullRange_{};

        Select select_{};
        Observe observe_{};
        TrackRenderable render_;
        TrackDraw draw_;
        TrackDrawInstanced drawInstanced_;
        TrackPacket addCommand_;
        TrackDispatch dispatch_;
        TrackCullSet cullSet_;
        std::mutex mutex_;
        std::unordered_map<void const*, Packet> packets_;
        std::atomic_bool hasPackets_{false};
    };

    inline thread_local Tracker::Scope Tracker::scope_{};
    inline thread_local Tracker::Allocation Tracker::allocation_{};
}

END_SE()
