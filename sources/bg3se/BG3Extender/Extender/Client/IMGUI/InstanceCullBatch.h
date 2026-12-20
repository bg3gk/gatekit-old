#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace bg3se
{
struct RenderableObject;

namespace instance_cull_batch
{
inline constexpr size_t RecordSize = 0x30;
inline constexpr uint32_t MaxInstances = 64;

template<class T>
T Read(void const* address, size_t offset)
{
    T value;
    std::memcpy(&value, static_cast<std::byte const*>(address) + offset, sizeof(T));
    return value;
}

class Range
{
public:
    Range() = default;

    // Valid only while executing the mapped RenderableObjectSet::Render call.
    Range(void const* set, void const* context, int start, int count) : context_(context)
    {
        if (!set || !context || start < 0 || count < -1) return;
        auto total = Read<int>(set, 0x14);
        auto records = Read<std::byte const*>(set, 8);
        if (!records || total <= start) return;
        auto available = total - start;
        auto length = count < 0 || count > available ? available : count;
        begin_ = reinterpret_cast<uintptr_t>(records) + static_cast<size_t>(start) * RecordSize;
        end_ = begin_ + static_cast<size_t>(length) * RecordSize;
    }

    struct Batch
    {
        std::byte const* Records;
        uint32_t Count;
        uint32_t First;

        RenderableObject const* Drawable(uint32_t index) const
        {
            return Read<RenderableObject const*>(Records, index * RecordSize);
        }
    };

    std::optional<Batch> Resolve(void const* representative, void const* context, void const* instancing) const
    {
        if (!instancing || !begin_ || context != context_) return {};
        auto last = reinterpret_cast<uintptr_t>(representative);
        if (last < begin_ || last >= end_ || (last - begin_) % RecordSize) return {};
        auto count = Read<uint32_t>(instancing, 0x14);
        auto start = Read<uint32_t>(instancing, 0x10);
        if (count < 2 || count > MaxInstances || count - 1 > (last - begin_) / RecordSize) return {};
        auto first = last - (count - 1) * RecordSize;
        auto hash = Read<uint64_t>(representative, 0x20);
        if (!static_cast<uint32_t>(hash)) return {};
        for (auto record = first; record <= last; record += RecordSize) {
            if (Read<uint64_t>(reinterpret_cast<void const*>(record), 0x20) != hash) return {};
        }
        return Batch{reinterpret_cast<std::byte const*>(first), count, start};
    }

private:
    void const* context_{};
    uintptr_t begin_{}, end_{};
};
}
}
