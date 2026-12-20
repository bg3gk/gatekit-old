#pragma once

#include <Extender/Client/IMGUI/DX11DrawTracking.h>

namespace bg3se::vulkan_draw_tracking
{
enum class RenderTag {};
enum class DrawTag {};
enum class DrawInstancedTag {};
enum class CullSetTag {};

using RenderHook = WrappableFunction<RenderTag, void(void*, RenderableObject* const*, void const*, void const*)>;
using DrawHook = WrappableFunction<DrawTag, void(BasicModel*, void*)>;
using DrawInstancedHook = WrappableFunction<DrawInstancedTag, void(BasicModel*, void*, uint32_t)>;
using CullSetHook = WrappableFunction<CullSetTag, void(void*, void const*, int, int, void*)>;
}

namespace bg3se
{
inline vulkan_draw_tracking::RenderHook* vulkan_draw_tracking::RenderHook::gHook;
inline vulkan_draw_tracking::DrawHook* vulkan_draw_tracking::DrawHook::gHook;
inline vulkan_draw_tracking::DrawInstancedHook* vulkan_draw_tracking::DrawInstancedHook::gHook;
inline vulkan_draw_tracking::CullSetHook* vulkan_draw_tracking::CullSetHook::gHook;
}

namespace bg3se::vulkan_draw_tracking
{
struct Symbols
{
    void* Render{};
    void* Draw{};
    void* DrawInstanced{};
    void* CullSet{};
};

struct DrawOwner
{
    RenderableObject const* Object{};
    void const* Context{};
    void* CommandBuffer{};
    uint32_t Pass{};
    uint16_t ShaderFlag{};
    bool Instanced{};
};

struct DrawBatch
{
    DrawOwner Common;
    instance_cull_batch::Range::Batch Members;

    DrawOwner Owner(uint32_t index) const
    {
        auto result = Common;
        result.Object = Members.Drawable(index);
        return result;
    }
};

class Tracker
{
public:
    bool Install(Symbols const& symbols)
    {
        if (!symbols.Render || !symbols.Draw || !symbols.DrawInstanced) return false;
        if (render_.IsWrapped()) return draw_.IsWrapped() && instanced_.IsWrapped();

        render_.SetWrapper(&Render, this);
        draw_.SetWrapper(&Draw, this);
        instanced_.SetWrapper(&DrawInstanced, this);
        cull_.SetWrapper(&CullSet, this);
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return false;
        render_.Wrap(symbols.Render);
        draw_.Wrap(symbols.Draw);
        instanced_.Wrap(symbols.DrawInstanced);
        if (symbols.CullSet) cull_.Wrap(symbols.CullSet);
        if (!transaction.Commit()) return false;
        if (render_.IsWrapped() && draw_.IsWrapped() && instanced_.IsWrapped()) return true;
        Uninstall();
        return false;
    }

    void Uninstall()
    {
        if (!(render_.IsWrapped() || draw_.IsWrapped() || instanced_.IsWrapped() || cull_.IsWrapped())) return;
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return;
        instanced_.Unwrap();
        cull_.Unwrap();
        draw_.Unwrap();
        render_.Unwrap();
        if (!transaction.Commit()) return;
        instanced_.ClearHook();
        cull_.ClearHook();
        draw_.ClearHook();
        render_.ClearHook();
    }

    static DrawOwner const* Current() { return current_; }
    // Borrowed until the current native draw callback returns.
    static DrawBatch const* CurrentBatch() { return currentBatch_; }

private:
    struct RenderScope
    {
        DrawOwner Owner;
        BasicModel const* Model{};
        std::optional<instance_cull_batch::Range::Batch> Batch;
    };

    static void CullSet(Tracker*, CullSetHook::BaseFuncType* next, void* set, void const* context,
        int first, int count, void* instanceBuffer)
    {
        auto previous = cullRange_;
        cullRange_ = instance_cull_batch::Range(set, context, first, count);
        next(set, context, first, count, instanceBuffer);
        cullRange_ = previous;
    }

    static void Render(Tracker*, RenderHook::BaseFuncType* next, void* object,
        RenderableObject* const* data, void const* context, void const* instancing)
    {
        auto previous = scope_;
        scope_ = {};
        auto drawable = data ? *data : nullptr;
        if (drawable && context) {
            auto bytes = static_cast<std::byte const*>(context);
            scope_.Owner.Object = drawable;
            scope_.Owner.Context = context;
            scope_.Model = drawable->Model;
            std::memcpy(&scope_.Owner.CommandBuffer, bytes, sizeof(scope_.Owner.CommandBuffer));
            std::memcpy(&scope_.Owner.Pass, bytes + 0x08, sizeof(scope_.Owner.Pass));
            std::memcpy(&scope_.Owner.ShaderFlag, bytes + 0x0c, sizeof(scope_.Owner.ShaderFlag));
            if (object == drawable) {
                auto batch = cullRange_.Resolve(data, context, instancing);
                if (batch) {
                    for (uint32_t i = 0; i < batch->Count; ++i) {
                        auto member = batch->Drawable(i);
                        if (!member || member->Model != scope_.Model) {
                            batch.reset();
                            break;
                        }
                    }
                }
                scope_.Batch = batch;
            }
        }
        next(object, data, context, instancing);
        scope_ = previous;
    }

    static void Draw(Tracker*, DrawHook::BaseFuncType* next, BasicModel* model, void* buffer)
    {
        Record(model, buffer, false, 1, [&] { next(model, buffer); });
    }

    static void DrawInstanced(Tracker*, DrawInstancedHook::BaseFuncType* next,
        BasicModel* model, void* buffer, uint32_t count)
    {
        Record(model, buffer, true, count, [&] { next(model, buffer, count); });
    }

    template<class Function>
    static void Record(BasicModel* model, void* buffer, bool instanced, uint32_t count, Function next)
    {
        auto previous = current_;
        auto previousBatch = currentBatch_;
        auto owner = scope_.Owner;
        owner.Instanced = instanced;
        auto matched = model && buffer && scope_.Model == model && owner.CommandBuffer == buffer;
        current_ = matched && count == 1 ? &owner : nullptr;
        std::optional<DrawBatch> batch;
        if (matched && instanced && scope_.Batch && scope_.Batch->Count == count) {
            batch.emplace(owner, *scope_.Batch);
        }
        currentBatch_ = batch ? &*batch : nullptr;
        next();
        current_ = previous;
        currentBatch_ = previousBatch;
    }

    RenderHook render_;
    DrawHook draw_;
    DrawInstancedHook instanced_;
    CullSetHook cull_;
    static thread_local RenderScope scope_;
    static thread_local DrawOwner const* current_;
    static inline thread_local DrawBatch const* currentBatch_{};
    static inline thread_local instance_cull_batch::Range cullRange_{};
};

inline thread_local Tracker::RenderScope Tracker::scope_{};
inline thread_local DrawOwner const* Tracker::current_{};
}
