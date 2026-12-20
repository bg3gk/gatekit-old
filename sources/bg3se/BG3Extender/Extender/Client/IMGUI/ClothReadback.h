#pragma once

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

BEGIN_SE()

namespace cloth_readback
{
using Microsoft::WRL::ComPtr;

struct Buffer
{
    size_t bytes{ 0 };
    UINT requiredBindFlags{ 0 };
    ComPtr<ID3D11Buffer> source;
    ComPtr<ID3D11Buffer> staging;
    std::vector<std::byte> data;
};

struct Mesh
{
    std::string visual;
    std::string model;
    std::string meshName;
    glm::mat4 transform;
    std::optional<glm::mat4> localTransform;
    uint32_t count{ 0 };
    uint32_t stride{ 0 };
    uint32_t indexCount{ 0 };
    uint32_t indexSize{ 0 };
    Buffer positions;
    Buffer indices;
};

struct Request
{
    uint32_t id;
    std::vector<Mesh> meshes;
    unsigned frames{ 0 };
    bool complete{ false };
    bool failed{ false };
};

inline std::mutex mutex;
enum class MeshKind : size_t { Cloth, Rigid, Count };

inline std::array<std::optional<Request>, static_cast<size_t>(MeshKind::Count)> requests;
inline uint32_t serial{ 0 };
inline std::atomic_bool rendererReady{ false };
inline std::atomic_bool active{ false };
inline constexpr uint32_t Stride = 20;
inline constexpr size_t ByteLimit = 32 * 1024 * 1024;

inline std::optional<uint32_t> Submit(std::vector<Mesh> meshes, MeshKind kind)
{
    std::lock_guard lock(mutex);
    auto& request = requests[static_cast<size_t>(kind)];
    if (!rendererReady || request || meshes.empty()) return {};
    serial = serial == UINT32_MAX ? 1 : serial + 1;
    request.emplace(Request{ serial, std::move(meshes) });
    active = true;
    return serial;
}

inline bool HasRequests()
{
    for (auto const& request : requests) {
        if (request) return true;
    }
    return false;
}

inline std::optional<Request> Take(uint32_t id, MeshKind kind)
{
    std::lock_guard lock(mutex);
    auto& request = requests[static_cast<size_t>(kind)];
    if (!request || request->id != id || (!request->complete && !request->failed)) return {};
    auto result = std::move(request);
    request.reset();
    active = HasRequests();
    return result;
}

inline bool Cancel(uint32_t id, MeshKind kind)
{
    std::lock_guard lock(mutex);
    auto& request = requests[static_cast<size_t>(kind)];
    if (!request || request->id != id) return false;
    request.reset();
    active = HasRequests();
    return true;
}

inline void Reset()
{
    std::lock_guard lock(mutex);
    requests = {};
    active = false;
    rendererReady = false;
}

enum class State { Done, Pending, Failed };

inline State Advance(Buffer& buffer, ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!buffer.bytes || !buffer.data.empty()) return State::Done;
    if (!buffer.staging) {
        D3D11_BUFFER_DESC source{};
        buffer.source->GetDesc(&source);
        if (source.ByteWidth < buffer.bytes || source.ByteWidth > ByteLimit
            || (source.BindFlags & buffer.requiredBindFlags) != buffer.requiredBindFlags) return State::Failed;
        ComPtr<ID3D11Device> sourceDevice;
        buffer.source->GetDevice(&sourceDevice);
        if (sourceDevice.Get() != device) return State::Failed;
        D3D11_BUFFER_DESC staging{};
        staging.ByteWidth = source.ByteWidth;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateBuffer(&staging, nullptr, &buffer.staging))) return State::Failed;
        context->CopyResource(buffer.staging.Get(), buffer.source.Get());
        buffer.source.Reset();
        return State::Pending;
    }
    std::vector<std::byte> copy(buffer.bytes);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    auto hr = context->Map(buffer.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return State::Pending;
    if (FAILED(hr)) return State::Failed;
    std::memcpy(copy.data(), mapped.pData, copy.size());
    context->Unmap(buffer.staging.Get(), 0);
    buffer.staging.Reset();
    buffer.data = std::move(copy);
    return State::Done;
}

inline void AdvanceRequest(std::optional<Request>& request, ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!request) return;
    auto& job = *request;
    if (++job.frames > 120) {
        request.reset();
        return;
    }
    if (job.complete || job.failed) return;
    bool waiting = false;
    for (auto& mesh : job.meshes) {
        auto positions = Advance(mesh.positions, device, context);
        auto indices = Advance(mesh.indices, device, context);
        if (positions == State::Failed || indices == State::Failed) {
            job.failed = true;
            return;
        }
        waiting |= positions == State::Pending || indices == State::Pending;
    }
    job.complete = !waiting;
}

inline void Present(ID3D11Device* device, ID3D11DeviceContext* context)
{
    if (!device || !context) return;
    if (!rendererReady.load(std::memory_order_relaxed)) rendererReady = true;
    if (!active.load(std::memory_order_acquire)) return;
    std::lock_guard lock(mutex);
    for (auto& request : requests) AdvanceRequest(request, device, context);
    active = HasRequests();
}
}

END_SE()
