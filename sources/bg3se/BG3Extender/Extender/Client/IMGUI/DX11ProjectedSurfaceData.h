#pragma once

#include <Extender/Client/IMGUI/ProjectedClipSurfaceData.h>
#include <d3d11.h>
#include <glm/glm.hpp>
#include <wrl/client.h>
#include <limits>
#include <string>

namespace bg3se::dx11_projected_surface
{
struct Slots
{
    uint32_t Parameters = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT - 1;
    uint32_t Surface = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT - 1;
};
inline constexpr uint32_t GeometryParameterSlot = 0;

struct alignas(16) Parameters
{
    glm::mat4 ClipToSurface;
    glm::vec4 Extent;
    glm::uvec4 Layout;
    float Bias;
};

static_assert(sizeof(Parameters) == 112);

struct Buffer
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> View;
    glm::vec4 Extent;
    glm::uvec4 Layout;
};

inline std::optional<Buffer> Upload(ID3D11Device* device, projected_clip_surface::Surface const& surface)
{
    if (!device) return {};
    auto packed = projected_clip_surface::Pack(surface);
    if (!packed || packed->Data.empty()
        || packed->Data.size() > (std::numeric_limits<UINT>::max)() / sizeof(projected_clip_surface::Word)) return {};
    auto const& data = packed->Data;

    D3D11_BUFFER_DESC resource{};
    resource.ByteWidth = static_cast<UINT>(data.size() * sizeof(data[0]));
    resource.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    resource.Usage = D3D11_USAGE_IMMUTABLE;
    D3D11_SUBRESOURCE_DATA initial{data.data(), 0, 0};
    Microsoft::WRL::ComPtr<ID3D11Buffer> storage;
    if (FAILED(device->CreateBuffer(&resource, &initial, storage.GetAddressOf()))) return {};

    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R32G32B32A32_UINT;
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    view.Buffer.NumElements = static_cast<UINT>(data.size());
    Buffer result{};
    if (FAILED(device->CreateShaderResourceView(storage.Get(), &view, result.View.GetAddressOf()))) return {};
    auto const& bounds = packed->Extent;
    result.Extent = {bounds.MinX, bounds.MinY, bounds.MaxX, bounds.MaxY};
    result.Layout = {packed->Layout[0], packed->Layout[1], packed->Layout[2], packed->Layout[3]};
    return result;
}

inline std::string Hlsl(uint32_t positionRegister, Slots slots)
{
    std::string inputs;
    for (uint32_t i = 0; i < positionRegister; ++i) {
        auto index = std::to_string(i);
        inputs += "float4 unused" + index + " : GateKitUnused" + index + ", ";
    }
    return "cbuffer MaskParameters : register(b" + std::to_string(slots.Parameters) + ") {\n"
        "  column_major float4x4 ClipToSurface; float4 Extent; uint4 Layout; float Bias;\n"
        "};\nBuffer<uint4> Surface : register(t" + std::to_string(slots.Surface) + ");\n" + R"hlsl(
float edge(float2 a, float2 b, float2 p) {
    return (b.x-a.x)*(p.y-a.y) - (b.y-a.y)*(p.x-a.x);
}

)hlsl" + "void main(" + inputs + R"hlsl(linear float4 h : GATEKITSURFACE0) {
    float3 p = h.xyz / h.w;
    bool inside = abs(h.w) > 1e-10 && all(p.xy >= Extent.xy) && all(p.xy <= Extent.zw);
    bool covered = false;
    bool visible = false;
    if (inside) {
        float2 normalized = (p.xy - Extent.xy) / (Extent.zw - Extent.xy);
        uint2 cell = min(uint2(normalized * Layout.xy), Layout.xy - 1);
        uint2 list = Surface[cell.y * Layout.x + cell.x].xy;
        [loop] for (uint i = list.x; i < list.y; ++i) {
            uint index = Surface[Layout.z + i/4][i%4];
            uint entry = Layout.w + 3*index;
            float3 a = asfloat(Surface[entry].xyz);
            float3 b = asfloat(Surface[entry+1].xyz);
            float3 c = asfloat(Surface[entry+2].xyz);
            float area = edge(a.xy,b.xy,c.xy);
            if (area == 0) continue;
            float wa = edge(b.xy,c.xy,p.xy) / area;
            float wb = edge(c.xy,a.xy,p.xy) / area;
            float wc = edge(a.xy,b.xy,p.xy) / area;
            if (min(wa,min(wb,wc)) < -1e-6) continue;
            covered = true;
            if (p.z <= wa*a.z+wb*b.z+wc*c.z+Bias) {
                visible = true;
                break;
            }
        }
    }
    if (covered && !visible) discard;
}
)hlsl";
}
}
