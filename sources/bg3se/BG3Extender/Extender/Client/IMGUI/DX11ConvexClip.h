#pragma once

#include <d3d11.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bg3se::dx11_convex_clip
{
inline constexpr uint32_t PlaneCapacity = D3D11_CLIP_OR_CULL_DISTANCE_COUNT;

// Positive distances are inside the volume to remove. The caller transforms
// the world-space planes to the active vertex shader's homogeneous clip space.
struct alignas(16) Constants
{
    std::array<std::array<float, 4>, PlaneCapacity> Planes{};
    uint32_t PlaneCount{};
    std::array<uint32_t, 3> Padding{};
};

static_assert(sizeof(Constants) == 144);

struct Shader
{
    Microsoft::WRL::ComPtr<ID3DBlob> Bytecode;
    std::string Error;
};

namespace detail
{
struct Varying
{
    std::string Semantic;
    uint32_t Index{};
    uint32_t Register{};
    uint32_t Mask{};
    D3D_REGISTER_COMPONENT_TYPE Type{};
    D3D_MIN_PRECISION Precision{};
};

inline bool Reflect(std::span<std::byte const> bytecode, D3D11_SHADER_VERSION_TYPE stage, bool output,
    std::vector<Varying>& varyings)
{
    Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
    if (FAILED(D3DReflect(bytecode.data(), bytecode.size(), IID_ID3D11ShaderReflection,
            reinterpret_cast<void**>(reflection.GetAddressOf())))) return false;

    D3D11_SHADER_DESC shader{};
    if (FAILED(reflection->GetDesc(&shader)) || D3D11_SHVER_GET_TYPE(shader.Version) != static_cast<UINT>(stage))
        return false;

    auto count = output ? shader.OutputParameters : shader.InputParameters;
    for (uint32_t i = 0; i < count; ++i) {
        D3D11_SIGNATURE_PARAMETER_DESC parameter{};
        auto result = output ? reflection->GetOutputParameterDesc(i, &parameter)
                             : reflection->GetInputParameterDesc(i, &parameter);
        if (FAILED(result) || !parameter.SemanticName || parameter.Stream != 0) return false;
        std::string semantic(parameter.SemanticName);
        std::transform(semantic.begin(), semantic.end(), semantic.begin(), [](char c) {
            return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c;
        });
        varyings.push_back({std::move(semantic), parameter.SemanticIndex, parameter.Register, parameter.Mask,
            parameter.ComponentType, parameter.MinPrecision});
    }
    return true;
}

inline bool SameSemantic(Varying const& a, Varying const& b)
{
    return a.Semantic == b.Semantic && a.Index == b.Index;
}

inline bool ContainsBinding(std::vector<Varying> const& signature, Varying const& expected)
{
    return std::any_of(signature.begin(), signature.end(), [&](Varying const& value) {
        return SameSemantic(value, expected) && value.Register == expected.Register
            && value.Mask == expected.Mask && value.Type == expected.Type && value.Precision == expected.Precision;
    });
}

inline bool CanForward(Varying const& value)
{
    auto alpha = [](char c) { return (c >= 'A' && c <= 'Z') || c == '_'; };
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    auto const& name = value.Semantic;
    if (name.empty() || !alpha(name.front()) || digit(name.back())
        || !std::all_of(name.begin(), name.end(), [&](char c) { return alpha(c) || digit(c); })) return false;

    return value.Mask != 0 && value.Mask <= 15 && value.Precision == D3D_MIN_PRECISION_DEFAULT
        && (value.Type == D3D_REGISTER_COMPONENT_FLOAT32 || value.Type == D3D_REGISTER_COMPONENT_UINT32
            || value.Type == D3D_REGISTER_COMPONENT_SINT32);
}

inline std::string_view TypeName(D3D_REGISTER_COMPONENT_TYPE type)
{
    if (type == D3D_REGISTER_COMPONENT_UINT32) return "uint";
    if (type == D3D_REGISTER_COMPONENT_SINT32) return "int";
    return "float";
}

inline void WriteField(std::ostream& source, Varying const& value, size_t index, bool output)
{
    if (output && value.Type != D3D_REGISTER_COMPONENT_FLOAT32) source << "nointerpolation ";
    source << TypeName(value.Type);
    auto width = std::popcount(value.Mask);
    if (width > 1) source << width;
    source << " v" << index << ": " << value.Semantic << value.Index << ";\n";
}

inline void WriteClipField(std::ostream& source, uint32_t count, uint32_t index)
{
    source << "float";
    if (count > 1) source << count;
    source << " clip" << index << ": SV_ClipDistance" << index << ";\n";
}

inline void WriteClipValues(std::ostream& source, uint32_t first, uint32_t count, uint32_t index)
{
    source << "output.clip" << index << " = ";
    if (count > 1) source << "float" << count << "(";
    for (uint32_t i = 0; i < count; ++i) {
        if (i != 0) source << ", ";
        source << "distances[" << first + i << "]";
    }
    if (count > 1) source << ")";
    source << ";\n";
}
}

// Compile only for a triangle-list pipeline with no hull, domain or geometry
// shader. An empty pixel shader denotes a native depth-only draw.
inline Shader Compile(std::span<std::byte const> vertex, std::span<std::byte const> pixel,
    uint32_t maxPlanes, uint32_t constantBufferSlot, bool keepInterior = false)
{
    using namespace detail;
    auto fail = [](std::string message) { return Shader{{}, std::move(message)}; };
    if (maxPlanes == 0 || maxPlanes > PlaneCapacity
        || constantBufferSlot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) {
        return fail("Invalid clipping plane count or geometry constant buffer slot");
    }

    std::vector<Varying> vertexOutputs;
    std::vector<Varying> pixelInputs;
    if (vertex.empty() || !Reflect(vertex, D3D11_SHVER_VERTEX_SHADER, true, vertexOutputs)
        || (!pixel.empty() && !Reflect(pixel, D3D11_SHVER_PIXEL_SHADER, false, pixelInputs))) {
        return fail("Could not reflect the native shader signatures");
    }

    auto position = std::find_if(vertexOutputs.begin(), vertexOutputs.end(), [](Varying const& value) {
        return value.Semantic == "SV_POSITION" && value.Index == 0;
    });
    if (position == vertexOutputs.end() || position->Mask != 15 || position->Type != D3D_REGISTER_COMPONENT_FLOAT32) {
        return fail("Expected a float4 SV_Position from the vertex shader");
    }

    auto pixelPrimitive = std::find_if(pixelInputs.begin(), pixelInputs.end(), [](Varying const& value) {
        return value.Semantic == "SV_PRIMITIVEID";
    });
    bool primitiveId = pixelPrimitive != pixelInputs.end();
    auto positionIndex = static_cast<size_t>(position - vertexOutputs.begin());

    uint32_t components = maxPlanes + (primitiveId ? 1u : 0u);
    for (auto const& value : vertexOutputs) {
        if (!CanForward(value)) return fail("The shader signature contains an unsupported varying");
        if (value.Semantic.starts_with("SV_") && !SameSemantic(value, *position)) {
            return fail("The vertex shader emits additional system values");
        }
        components += std::popcount(value.Mask);
    }
    auto maxVertices = keepInterior ? 3 : 3 * maxPlanes;
    if (maxVertices * components > D3D11_GS_MAX_OUTPUT_VERTEX_COUNT_ACROSS_INSTANCES) {
        return fail("The clipped triangle stream exceeds the geometry shader output limit");
    }

    std::ostringstream source;
    source << "cbuffer ClipPlanes : register(b" << constantBufferSlot << ") {\n"
              "float4 Planes[" << PlaneCapacity << "]; uint PlaneCount;\n};\n"
              "struct Vertex {\n";
    for (size_t i = 0; i < vertexOutputs.size(); ++i) WriteField(source, vertexOutputs[i], i, false);
    source << "};\nstruct ClippedVertex {\n";
    for (size_t i = 0; i < vertexOutputs.size(); ++i) WriteField(source, vertexOutputs[i], i, true);
    if (primitiveId) source << "nointerpolation uint primitive: SV_PrimitiveID;\n";
    auto firstClipCount = (std::min)(maxPlanes, 4u);
    WriteClipField(source, firstClipCount, 0);
    if (maxPlanes > 4) WriteClipField(source, maxPlanes - 4, 1);

    source << "};\n[maxvertexcount(" << maxVertices << ")]\n"
              "void main(triangle Vertex triangleVertices[3]";
    if (primitiveId) source << ", uint primitive: SV_PrimitiveID";
    source << ", inout TriangleStream<ClippedVertex> stream) {\n"
              "uint count = min(PlaneCount, " << maxPlanes << ");\n"
              "float3 sidedness[" << maxPlanes << "];\n";
    if (!keepInterior) source << "bool unchanged = count == 0;\n";
    source <<
              "[unroll] for (uint i = 0; i < " << maxPlanes << "; ++i) {\n"
              "  sidedness[i] = float3(dot(Planes[i], triangleVertices[0].v" << positionIndex << "),\n"
              "      dot(Planes[i], triangleVertices[1].v" << positionIndex << "),"
              " dot(Planes[i], triangleVertices[2].v" << positionIndex << "));\n";
    if (keepInterior) source << "  if (i < count && all(sidedness[i] < 0)) return;\n";
    else source << "  unchanged = unchanged || (i < count && all(sidedness[i] < 0));\n";
    source << "}\n";
    if (!keepInterior) source <<
              // Each emitted triangle covers one disjoint exterior region:
              // inside every prior plane and outside the current plane.
              "uint parts = unchanged ? 1 : count;\n"
              "[loop] for (uint exterior = 0; exterior < parts; ++exterior) {\n"
              "  if (!unchanged && !any(sidedness[exterior] < 0)) continue;\n";
    source <<
              "  [unroll] for (uint vertex = 0; vertex < 3; ++vertex) {\n"
              "    ClippedVertex output;\n";
    for (size_t i = 0; i < vertexOutputs.size(); ++i) source << "output.v" << i << " = triangleVertices[vertex].v" << i << ";\n";
    if (primitiveId) source << "output.primitive = primitive;\n";
    source << "float distances[" << maxPlanes << "];\n"
              "[unroll] for (uint i = 0; i < " << maxPlanes << "; ++i) {\n"
              "  distances[i] = 1;\n";
    if (keepInterior) source << "  if (i < count) distances[i] = sidedness[i][vertex];\n";
    else source << "  if (!unchanged && i <= exterior) distances[i] = (i == exterior ? -1 : 1) * sidedness[i][vertex];\n";
    source << "}\n";
    WriteClipValues(source, 0, firstClipCount, 0);
    if (maxPlanes > 4) WriteClipValues(source, 4, maxPlanes - 4, 1);
    source << "    stream.Append(output);\n"
              "  }\n"
              "  stream.RestartStrip();\n";
    if (!keepInterior) source << "}\n";
    source << "}\n";

    auto hlsl = source.str();
    Shader result;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    if (FAILED(D3DCompile(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr, "main", "gs_5_0",
            D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
            result.Bytecode.GetAddressOf(), errors.GetAddressOf()))) {
        return fail(errors ? std::string(static_cast<char const*>(errors->GetBufferPointer()))
                           : "The Direct3D compiler could not compile the geometry shader");
    }
    auto assembled = std::span(static_cast<std::byte const*>(result.Bytecode->GetBufferPointer()),
        result.Bytecode->GetBufferSize());
    std::vector<Varying> geometryInputs;
    std::vector<Varying> geometryOutputs;
    if (!Reflect(assembled, D3D11_SHVER_GEOMETRY_SHADER, false, geometryInputs)
        || !Reflect(assembled, D3D11_SHVER_GEOMETRY_SHADER, true, geometryOutputs)) {
        return fail("Could not reflect the generated geometry shader");
    }
    for (auto const& value : vertexOutputs) {
        if (!ContainsBinding(geometryInputs, value) || !ContainsBinding(geometryOutputs, value)) {
            return fail("The geometry shader compiler repacked a native varying");
        }
    }
    if (primitiveId && !ContainsBinding(geometryOutputs, *pixelPrimitive)) {
        return fail("The native pixel shader packs SV_PrimitiveID into an unsupported register");
    }
    return result;
}
}
