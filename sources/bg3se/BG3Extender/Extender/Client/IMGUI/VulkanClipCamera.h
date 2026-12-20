#pragma once

#include <GameDefinitions/RenderFramework.h>
#include <GameDefinitions/Components/Camera.h>
#include <Extender/Client/IMGUI/DX11DrawTracking.h>

namespace bg3se
{
enum class VulkanBindConstantBufferTag {};
using VulkanBindConstantBuffer = WrappableFunction<VulkanBindConstantBufferTag,
    void(void*, void const*, rf::sb::Binding const*, uint8_t)>;
inline VulkanBindConstantBuffer* VulkanBindConstantBuffer::gHook;
}

namespace bg3se::vulkan_clip_camera
{
struct Camera
{
    glm::mat4 OffsetViewProjection;
    glm::vec3 WorldTranslate;
};

class Tracker
{
public:
    bool Install(void* symbol)
    {
        if (hook_.IsWrapped()) return true;
        if (!symbol) return false;
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return false;
        hook_.SetPreHook(&Tracker::Bind, this);
        hook_.Wrap(symbol);
        return transaction.Commit() && hook_.IsWrapped();
    }

    void Uninstall()
    {
        if (!hook_.IsWrapped()) return;
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return;
        hook_.Unwrap();
        if (!transaction.Commit()) return;
        hook_.ClearHook();
        std::lock_guard lock(mutex_);
        entries_ = {};
    }

    std::optional<Camera> AtDraw(void const* commandBuffer, void const* nativeBuffer)
    {
        std::lock_guard lock(mutex_);
        for (auto const& entry : entries_) {
            if (entry.CommandBuffer == commandBuffer) return entry.Value;
        }
        for (auto const& entry : entries_) {
            if (entry.NativeBuffer && entry.NativeBuffer == nativeBuffer) return entry.Value;
        }
        return {};
    }

    static std::optional<Camera> AtContext(void const* context)
    {
        if (!context) return {};
        auto contextBytes = static_cast<std::byte const*>(context);
        rf::CameraController* controller{};
        std::memcpy(&controller, contextBytes + 0x30, sizeof(controller));
        if (!Readable(controller, 0x210)) return {};
        Camera camera{};
        auto bytes = reinterpret_cast<std::byte const*>(controller);
        std::memcpy(&camera.OffsetViewProjection, bytes + 0x1d0, sizeof(camera.OffsetViewProjection));
        if (!Valid(camera)) return {};

        void const* const* table{};
        std::memcpy(&table, controller, sizeof(table));
        if (!Readable(table, 10 * sizeof(void*))) return {};
        MEMORY_BASIC_INFORMATION memory{};
        auto getter = table[9];
        if (!getter || VirtualQuery(getter, &memory, sizeof(memory)) != sizeof(memory)
            || memory.State != MEM_COMMIT || memory.AllocationBase != GetModuleHandleW(nullptr)
            || !(memory.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return {};
        auto translation = &controller->GetWorldTranslate();
        if (!Readable(translation, sizeof(*translation))) return {};
        camera.WorldTranslate = *translation;
        return Valid(camera) ? std::optional<Camera>(camera) : std::nullopt;
    }

    static std::optional<Camera> AtSceneContext(void const* context, void const* settingsGlobal)
    {
        if (!context || !Readable(settingsGlobal, sizeof(void*))) return {};
        auto bytes = static_cast<std::byte const*>(context);
        std::byte const* view{};
        std::byte const* command{};
        uint8_t const* settings{};
        std::memcpy(&view, bytes + 0x10, sizeof(view));
        std::memcpy(&command, bytes, sizeof(command));
        std::memcpy(&settings, settingsGlobal, sizeof(settings));
        if (!Readable(command, 0x11) || !Readable(settings, 0x81) || !view) return {};

        // Foreground and refraction call BindGlobalConstantBuffers with
        // jitter allowed. The exact choice depends on the command-buffer kind
        // and the same renderer settings used by that native binding call.
        auto upscaler = settings[0x80];
        auto antialias = settings[0x77];
        bool jitter = command[0x10] == std::byte{1}
            ? upscaler == 2 || antialias == 3
            : upscaler == 2 || upscaler == 3 || upscaler == 4
                || antialias == 2 || antialias == 3 || antialias == 5;
        auto snapshot = view + (jitter ? 0x2740 : 0x2660);
        return Readable(snapshot, CameraSize) ? Snapshot(snapshot) : std::nullopt;
    }

private:
    static constexpr uint32_t CameraSize = 0xe0;
    static constexpr uint8_t CameraBinding = 2;

    struct Allocation
    {
        std::byte const* Buffer;
        uintptr_t AllocationKey;
        uint32_t Offset;
        uint32_t Range;
    };

    struct Entry
    {
        void const* CommandBuffer{};
        void const* NativeBuffer{};
        std::optional<Camera> Value;
    };

    static bool Readable(void const* pointer, size_t size)
    {
        MEMORY_BASIC_INFORMATION memory{};
        if (!pointer || VirtualQuery(pointer, &memory, sizeof(memory)) != sizeof(memory)
            || memory.State != MEM_COMMIT || (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        auto start = reinterpret_cast<uintptr_t>(pointer);
        auto end = reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize;
        return start <= end && size <= end - start;
    }

    static std::optional<Camera> Decode(void const* allocation)
    {
        if (!allocation) return {};
        Allocation view{};
        std::memcpy(&view, allocation, sizeof(view));
        if (!view.Buffer || view.Range != CameraSize) return {};

        // The engine retains a mapped base and the allocation's dynamic offset
        // until this call consumes the transient wrapper.
        std::byte const* mapped{};
        std::memcpy(&mapped, view.Buffer + 0x48, sizeof(mapped));
        if (!mapped) return {};
        return Snapshot(mapped + view.Offset);
    }

    static std::optional<Camera> Snapshot(std::byte const* source)
    {
        Camera camera{};
        std::memcpy(&camera.OffsetViewProjection, source + 0x80, sizeof(camera.OffsetViewProjection));
        std::memcpy(&camera.WorldTranslate, source + 0xd0, 3 * sizeof(float));
        return Valid(camera) ? std::optional<Camera>(camera) : std::nullopt;
    }

    static bool Valid(Camera const& camera)
    {
        for (glm::length_t column = 0; column < 4; ++column) {
            for (glm::length_t row = 0; row < 4; ++row) {
                if (!std::isfinite(camera.OffsetViewProjection[column][row])) return false;
            }
        }
        for (glm::length_t index = 0; index < 3; ++index) {
            if (!std::isfinite(camera.WorldTranslate[index])) return false;
        }
        auto determinant = glm::determinant(camera.OffsetViewProjection);
        return std::isfinite(determinant) && std::abs(determinant) >= 1e-20f;
    }

    void Bind(void* buffer, void const* allocation, rf::sb::Binding const* binding, uint8_t)
    {
        if (!buffer || !binding || binding->VkDescriptorSet != 0 || binding->VkBindingIndex != CameraBinding
            || binding->DxVsIndex != 11) return;
        auto value = Decode(allocation);
        if (value && !observed_.exchange(true)) INFO("Vulkan captured bound attachment camera");
        // Engine recorders can alias the same Vulkan command buffer. The draw
        // dispatcher uses the first word of this dispatch table as the handle.
        void const* const* dispatch{};
        std::memcpy(&dispatch, static_cast<std::byte const*>(buffer) + 0x38, sizeof(dispatch));
        auto nativeBuffer = dispatch ? *dispatch : nullptr;
        std::lock_guard lock(mutex_);
        for (auto& entry : entries_) {
            if (entry.CommandBuffer == buffer || (nativeBuffer && entry.NativeBuffer == nativeBuffer)) {
                entry = {buffer, nativeBuffer, value};
                return;
            }
        }
        entries_[nextEntry_++ % entries_.size()] = { buffer, nativeBuffer, value };
    }

    VulkanBindConstantBuffer hook_;
    std::mutex mutex_;
    std::array<Entry, 32> entries_{};
    size_t nextEntry_{};
    std::atomic_bool observed_{};
};
}
