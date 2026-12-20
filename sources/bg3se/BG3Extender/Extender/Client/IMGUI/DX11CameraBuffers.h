#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>

namespace bg3se::dx11_camera_buffers
{
inline constexpr size_t CameraSize = 0xe0;
inline constexpr uint32_t VertexCameraSlot = 11;
inline constexpr uint8_t UploadOpcode = 0x05;

struct Camera
{
    std::array<float, 16> View;
    std::array<float, 16> Projection;
    std::array<float, 16> OffsetViewProjection;
    float NearPlane;
    float FarPlane;
    std::array<float, 2> ReservedClipParameters;
    std::array<float, 3> WorldTranslate;
    uint32_t Reserved;
};

static_assert(sizeof(Camera) == CameraSize);
static_assert(offsetof(Camera, OffsetViewProjection) == 0x80);
static_assert(offsetof(Camera, WorldTranslate) == 0xd0);

inline bool IsFiniteCamera(Camera const& camera)
{
    auto finite = [](float value) { return std::isfinite(value); };
    return std::all_of(camera.View.begin(), camera.View.end(), finite)
        && std::all_of(camera.Projection.begin(), camera.Projection.end(), finite)
        && std::all_of(camera.OffsetViewProjection.begin(), camera.OffsetViewProjection.end(), finite)
        && std::all_of(camera.WorldTranslate.begin(), camera.WorldTranslate.end(), finite)
        && std::any_of(camera.OffsetViewProjection.begin(), camera.OffsetViewProjection.end(),
            [](float value) { return value != 0.0f; });
}

class Tracker
{
public:
    // Use only in the mapped DX11 ProcessCommand wrapper, while the native
    // command packet is live. Opcode 5 writes from its aligned inline payload
    // with WRITE_DISCARD. The other opcodes do not have this packet layout.
    void ObservePacket(uint8_t opcode, void const* command)
    {
        if (opcode != UploadOpcode || !command) return;

        auto packet = static_cast<std::byte const*>(command);
        ID3D11Buffer* buffer{};
        size_t size{};
        std::memcpy(&buffer, packet + 8, sizeof(buffer));
        std::memcpy(&size, packet + 0x10, sizeof(size));
        if (!buffer) return;

        if (size != CameraSize) {
            Invalidate(buffer);
            return;
        }

        auto payload = (reinterpret_cast<uintptr_t>(packet) + 0x27) & ~uintptr_t{0xf};
        Camera camera{};
        std::memcpy(&camera, reinterpret_cast<void const*>(payload), sizeof(camera));
        if (!IsFiniteCamera(camera)) {
            Invalidate(buffer);
            return;
        }
        std::lock_guard lock(Mutex);
        auto entry = std::find_if(Entries.begin(), Entries.end(),
            [&](Entry const& value) { return value.Buffer.Get() == buffer; });
        if (entry == Entries.end()) {
            D3D11_BUFFER_DESC desc{};
            buffer->GetDesc(&desc);
            if (desc.ByteWidth != CameraSize || (desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER) == 0) return;
            entry = std::min_element(Entries.begin(), Entries.end(),
                [](Entry const& a, Entry const& b) { return a.Sequence < b.Sequence; });
            entry->Buffer = buffer;
        }
        entry->Data = camera;
        entry->Sequence = ++Sequence;
    }

    // Read the final VS binding at the native draw, after the engine flushes
    // pending state. No resource mapping or synchronization with the GPU.
    std::optional<Camera> AtDraw(ID3D11DeviceContext* context)
    {
        if (!context) return std::nullopt;
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        context->VSGetConstantBuffers(VertexCameraSlot, 1, buffer.GetAddressOf());
        if (!buffer) return std::nullopt;

        std::lock_guard lock(Mutex);
        auto entry = std::find_if(Entries.begin(), Entries.end(),
            [&](Entry const& value) { return value.Buffer == buffer; });
        if (entry == Entries.end()) return std::nullopt;
        entry->Sequence = ++Sequence;
        return entry->Data;
    }

    void Clear()
    {
        std::lock_guard lock(Mutex);
        Entries = {};
        Sequence = 0;
    }

private:
    struct Entry
    {
        Microsoft::WRL::ComPtr<ID3D11Buffer> Buffer;
        Camera Data{};
        uint64_t Sequence{};
    };

    void Invalidate(ID3D11Buffer* buffer)
    {
        std::lock_guard lock(Mutex);
        auto entry = std::find_if(Entries.begin(), Entries.end(),
            [&](Entry const& value) { return value.Buffer.Get() == buffer; });
        if (entry != Entries.end()) *entry = {};
    }

    std::mutex Mutex;
    std::array<Entry, 32> Entries{};
    uint64_t Sequence{};
};
}
