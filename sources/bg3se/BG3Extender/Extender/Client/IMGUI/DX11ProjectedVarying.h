#pragma once

#include <Extender/Client/IMGUI/DX11ConvexClip.h>

namespace bg3se::dx11_projected_varying
{
struct Shader : dx11_convex_clip::Shader
{
    uint32_t SurfaceRegister{};
};

// ClipToSurface occupies the first 64 bytes at constantBufferSlot, in the
// engine's column-major matrix convention. The local position is kept
// homogeneous until the perspective-interpolated pixel input is consumed.
inline Shader Compile(std::span<std::byte const> vertex, std::span<std::byte const> pixel,
    uint32_t minimumSurfaceRegister, uint32_t constantBufferSlot)
{
    using namespace dx11_convex_clip::detail;
    auto fail = [](std::string message) { return Shader{{{}, std::move(message)}, 0}; };
    if (minimumSurfaceRegister >= D3D11_PS_INPUT_REGISTER_COUNT
        || constantBufferSlot >= D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT) {
        return fail("The surface register or geometry constant buffer slot is out of range");
    }

    std::vector<Varying> vertexOutputs;
    std::vector<Varying> pixelInputs;
    if (vertex.empty() || !Reflect(vertex, D3D11_SHVER_VERTEX_SHADER, true, vertexOutputs)
        || (!pixel.empty() && !Reflect(pixel, D3D11_SHVER_PIXEL_SHADER, false, pixelInputs))) {
        return fail("Could not reflect the native shader signatures");
    }

    auto position = std::find_if(vertexOutputs.begin(), vertexOutputs.end(), [](Varying const& output) {
        return output.Semantic == "SV_POSITION" && output.Index == 0;
    });
    if (position == vertexOutputs.end() || position->Mask != 15 || position->Type != D3D_REGISTER_COMPONENT_FLOAT32) {
        return fail("Expected a float4 SV_Position from the vertex shader");
    }
    auto primitive = std::find_if(pixelInputs.begin(), pixelInputs.end(), [](Varying const& input) {
        return input.Semantic == "SV_PRIMITIVEID";
    });
    bool hasPrimitive = primitive != pixelInputs.end();
    auto positionIndex = static_cast<size_t>(position - vertexOutputs.begin());

    for (auto const& output : vertexOutputs) {
        if (!CanForward(output) || (output.Semantic.starts_with("SV_") && !SameSemantic(output, *position))) {
            return fail("The vertex shader emits an unsupported varying");
        }
        if (output.Semantic == "GATEKITSURFACE" || output.Semantic == "GATEKITPAD") {
            return fail("The vertex shader already uses a reserved surface semantic");
        }
    }

    auto build = [&](uint32_t padding) -> Shader {
        std::ostringstream source;
        source << "cbuffer Projection : register(b" << constantBufferSlot << ") {\n"
                  "column_major float4x4 ClipToSurface;\n};\nstruct Vertex {\n";
        for (size_t i = 0; i < vertexOutputs.size(); ++i) WriteField(source, vertexOutputs[i], i, false);
        source << "};\nstruct Output {\n";
        for (size_t i = 0; i < vertexOutputs.size(); ++i) WriteField(source, vertexOutputs[i], i, true);
        if (hasPrimitive) source << "nointerpolation uint primitive : SV_PrimitiveID;\n";
        for (uint32_t i = 0; i < padding; ++i) source << "float4 pad" << i << " : GATEKITPAD" << i << ";\n";
        source << "linear float4 surface : GATEKITSURFACE0;\n};\n"
                  "[maxvertexcount(3)]\nvoid main(triangle Vertex vertices[3]";
        if (hasPrimitive) source << ", uint primitive : SV_PrimitiveID";
        source << ", inout TriangleStream<Output> stream) {\n"
                  "[unroll] for (uint i = 0; i < 3; ++i) {\nOutput output;\n";
        for (size_t i = 0; i < vertexOutputs.size(); ++i) source << "output.v" << i << " = vertices[i].v" << i << ";\n";
        if (hasPrimitive) source << "output.primitive = primitive;\n";
        for (uint32_t i = 0; i < padding; ++i) source << "output.pad" << i << " = 0;\n";
        source << "output.surface = mul(ClipToSurface, vertices[i].v" << positionIndex << ");\n"
                  "stream.Append(output);\n}\nstream.RestartStrip();\n}\n";

        auto hlsl = source.str();
        Shader result;
        Microsoft::WRL::ComPtr<ID3DBlob> errors;
        if (FAILED(D3DCompile(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr, "main", "gs_5_0",
                D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                result.Bytecode.GetAddressOf(), errors.GetAddressOf()))) {
            return fail(errors ? std::string(static_cast<char const*>(errors->GetBufferPointer()))
                               : "Could not compile geometry surface varying");
        }
        auto bytecode = std::span(static_cast<std::byte const*>(result.Bytecode->GetBufferPointer()),
            result.Bytecode->GetBufferSize());
        std::vector<Varying> inputs, outputs;
        if (!Reflect(bytecode, D3D11_SHVER_GEOMETRY_SHADER, false, inputs)
            || !Reflect(bytecode, D3D11_SHVER_GEOMETRY_SHADER, true, outputs)) {
            return fail("Could not reflect the generated geometry shader");
        }
        for (auto const& output : vertexOutputs) {
            if (!ContainsBinding(inputs, output) || !ContainsBinding(outputs, output)) {
                return fail("The geometry shader compiler repacked a native varying");
            }
        }
        if (hasPrimitive && !ContainsBinding(outputs, *primitive)) {
            return fail("The geometry shader compiler repacked native SV_PrimitiveID");
        }
        auto surface = std::find_if(outputs.begin(), outputs.end(), [](Varying const& output) {
            return output.Semantic == "GATEKITSURFACE" && output.Index == 0;
        });
        if (surface == outputs.end() || surface->Register >= D3D11_PS_INPUT_REGISTER_COUNT || surface->Mask != 15
            || surface->Type != D3D_REGISTER_COMPONENT_FLOAT32) {
            return fail("Expected a dedicated float4 surface varying from the geometry shader");
        }
        result.SurfaceRegister = surface->Register;
        return result;
    };

    auto result = build(0);
    if (!result.Bytecode || result.SurfaceRegister >= minimumSurfaceRegister) return result;
    result = build(minimumSurfaceRegister - result.SurfaceRegister);
    if (result.Bytecode && result.SurfaceRegister < minimumSurfaceRegister) {
        return fail("The geometry shader compiler could not preserve the surface input register");
    }
    return result;
}
}
