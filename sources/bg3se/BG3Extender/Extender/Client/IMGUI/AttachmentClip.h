#pragma once

#include <GameDefinitions/Render.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace bg3se::projected_clip_surface
{
struct Surface;
}

namespace bg3se::attachment_clip
{
inline constexpr size_t PlaneCapacity = 8;

struct Shape
{
    std::array<glm::vec4, PlaneCapacity> Planes{};
    uint32_t Count{};
    bool WorldSpace{};
    std::shared_ptr<projected_clip_surface::Surface const> Surface;
    glm::mat4 WorldToSurface{1.0f};
    float SurfaceBias{};
    Visual* SurfaceAnchor{};
    uint32_t SurfaceAnchorIndex{};
};

inline std::atomic_bool VulkanPlaneAvailable{};
inline std::array<std::atomic_uint64_t, 7> VulkanCounters{};

inline std::array<uint64_t, 7> VulkanCounts()
{
    return {VulkanCounters[0].load(), VulkanCounters[1].load(), VulkanCounters[2].load(),
        VulkanCounters[3].load(), VulkanCounters[4].load(), VulkanCounters[5].load(), VulkanCounters[6].load()};
}
inline std::atomic_bool ProjectedSurfaceAvailable{};

namespace detail
{
    using Clock = std::chrono::steady_clock;
    struct Binding
    {
        Visual* Owner;
        resource::VisualResource* Resource;
        Shape Mask;
        Clock::time_point Expiration;
    };

    inline std::mutex Mutex;
    inline std::unordered_map<Visual*, Binding> Bindings;
    inline std::atomic_bool Active{};
    inline constexpr size_t MaxBindings = 512;
    inline constexpr auto Lifetime = std::chrono::seconds(2);
}

inline bool Set(Visual* owner, Visual* target, Shape shape)
{
    if (!target || target->Parent != owner || !target->VisualResource)
        return false;

    std::lock_guard lock(detail::Mutex);
    auto& bindings = detail::Bindings;
    if (shape.Count == 0 && !shape.Surface) {
        auto removed = bindings.erase(target);
        detail::Active = !bindings.empty();
        return removed != 0;
    }

    auto now = detail::Clock::now();
    if (bindings.size() >= detail::MaxBindings) {
        std::erase_if(bindings, [now](auto const& entry) { return entry.second.Expiration <= now; });
        if (bindings.size() >= detail::MaxBindings && !bindings.contains(target))
            return false;
    }

    bindings.insert_or_assign(target, detail::Binding{
        owner, target->VisualResource, std::move(shape), now + detail::Lifetime });
    detail::Active = true;
    return true;
}

inline std::optional<Shape> Find(RenderableObject const& drawable)
{
    if (!detail::Active.load(std::memory_order_relaxed) || !drawable.Parent) return {};
    std::lock_guard lock(detail::Mutex);
    auto target = drawable.Parent;
    auto& bindings = detail::Bindings;
    auto found = bindings.find(target);
    if (found == bindings.end()) return {};

    auto const& binding = found->second;
    if (target->Parent != binding.Owner || target->VisualResource != binding.Resource
        || binding.Expiration <= detail::Clock::now()) {
        bindings.erase(found);
        detail::Active = !bindings.empty();
        return {};
    }

    auto shape = binding.Mask;
    if (shape.SurfaceAnchor) {
        auto const& attachments = binding.Owner->Attachments;
        if (shape.SurfaceAnchorIndex >= attachments.size()) return {};
        auto anchor = attachments[shape.SurfaceAnchorIndex].Visual;
        if (anchor != shape.SurfaceAnchor || anchor->Parent != binding.Owner) return {};
        auto const& pose = anchor->WorldTransform;
        auto transform = glm::mat4_cast(pose.RotationQuat);
        for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(pose.Scale[axis]) || std::abs(pose.Scale[axis]) < 1e-6f) return {};
            transform[axis] *= pose.Scale[axis];
        }
        transform[3] = glm::vec4(pose.Translate, 1.0f);
        auto worldToAnchor = glm::inverse(transform);
        shape.WorldToSurface *= worldToAnchor;
        auto planeTransform = glm::transpose(worldToAnchor);
        for (uint32_t i = 0; i < shape.Count; ++i) shape.Planes[i] = planeTransform * shape.Planes[i];
    }
    return shape;
}

inline void Clear()
{
    std::lock_guard lock(detail::Mutex);
    detail::Bindings.clear();
    detail::Active = false;
}

inline void DropSurface(projected_clip_surface::Surface const* surface)
{
    std::lock_guard lock(detail::Mutex);
    std::erase_if(detail::Bindings, [surface](auto const& entry) {
        return entry.second.Mask.Surface.get() == surface;
    });
    detail::Active = !detail::Bindings.empty();
}
}
