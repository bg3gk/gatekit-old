#pragma once

#include <Extender/Client/IMGUI/AttachmentClip.h>
#include <Extender/Client/IMGUI/DX11ProjectedSurfaceData.h>
#include <d3dcompiler.h>
#include <map>

namespace bg3se::dx11_projected_surface
{
class MaterialStage
{
public:
    struct Shader
    {
        Microsoft::WRL::ComPtr<ID3D11PixelShader> Program;
        Microsoft::WRL::ComPtr<ID3D11GeometryShader> Geometry;
        Slots Bindings;
    };

    template<class BuildShader, class Draw>
    bool Run(ID3D11DeviceContext* context, attachment_clip::Shape const& mask,
        glm::mat4 const& clipToSurface, BuildShader buildShader, Draw draw, bool& depthOnly)
    {
        Microsoft::WRL::ComPtr<ID3D11VertexShader> originalVertex;
        Microsoft::WRL::ComPtr<ID3D11GeometryShader> originalGeometry;
        Microsoft::WRL::ComPtr<ID3D11HullShader> originalHull;
        Microsoft::WRL::ComPtr<ID3D11DomainShader> originalDomain;
        context->VSGetShader(originalVertex.GetAddressOf(), nullptr, nullptr);
        context->GSGetShader(originalGeometry.GetAddressOf(), nullptr, nullptr);
        context->HSGetShader(originalHull.GetAddressOf(), nullptr, nullptr);
        context->DSGetShader(originalDomain.GetAddressOf(), nullptr, nullptr);
        if (!originalVertex || originalGeometry || originalHull || originalDomain) return false;
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        context->IAGetPrimitiveTopology(&topology);
        if (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return false;

        Microsoft::WRL::ComPtr<ID3D11PixelShader> originalShader;
        UINT classes{};
        context->PSGetShader(originalShader.GetAddressOf(), nullptr, &classes);
        if (classes != 0) return false;
        depthOnly = !originalShader;

        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(device.GetAddressOf());
        if (!device) return false;

        Shader shader;
        Microsoft::WRL::ComPtr<ID3D11Buffer> parameters;
        std::shared_ptr<Buffer const> geometry;
        {
            std::lock_guard lock(mutex_);
            auto native = std::make_pair(originalVertex.Get(), originalShader.Get());
            auto found = shaders_.find(native);
            if (found == shaders_.end()) {
                if (shaders_.size() >= 512) return false;
                found = shaders_.emplace(native, buildShader(device.Get(), native.first, native.second)).first;
            }
            if (!found->second.Program || !found->second.Geometry) return false;
            shader = found->second;

            geometry = FindGeometry(device.Get(), mask.Surface);
            if (!geometry) return false;
            if (!parameters_) {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = sizeof(Parameters);
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                if (FAILED(device->CreateBuffer(&desc, nullptr, parameters_.GetAddressOf()))) return false;
            }
            parameters = parameters_;
        }
        Parameters constants{clipToSurface, geometry->Extent, geometry->Layout, mask.SurfaceBias};

        Microsoft::WRL::ComPtr<ID3D11Buffer> originalParameters;
        Microsoft::WRL::ComPtr<ID3D11Buffer> originalGeometryParameters;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> originalView;
        context->GSGetConstantBuffers(GeometryParameterSlot, 1, originalGeometryParameters.GetAddressOf());
        if (originalGeometryParameters) return false;
        auto const [parameterSlot, surfaceSlot] = shader.Bindings;
        context->PSGetConstantBuffers(parameterSlot, 1, originalParameters.GetAddressOf());
        context->PSGetShaderResources(surfaceSlot, 1, originalView.GetAddressOf());
        context->UpdateSubresource(parameters.Get(), 0, nullptr, &constants, 0, 0);
        context->GSSetConstantBuffers(GeometryParameterSlot, 1, parameters.GetAddressOf());
        context->GSSetShader(shader.Geometry.Get(), nullptr, 0);
        context->PSSetConstantBuffers(parameterSlot, 1, parameters.GetAddressOf());
        context->PSSetShaderResources(surfaceSlot, 1, geometry->View.GetAddressOf());
        context->PSSetShader(shader.Program.Get(), nullptr, 0);
        draw();
        context->PSSetShader(originalShader.Get(), nullptr, 0);
        context->PSSetShaderResources(surfaceSlot, 1, originalView.GetAddressOf());
        context->PSSetConstantBuffers(parameterSlot, 1, originalParameters.GetAddressOf());
        context->GSSetShader(nullptr, nullptr, 0);
        context->GSSetConstantBuffers(GeometryParameterSlot, 1, originalGeometryParameters.GetAddressOf());
        return true;
    }

    void Clear()
    {
        std::lock_guard lock(mutex_);
        shaders_.clear();
        geometry_.clear();
        parameters_.Reset();
    }

private:
    struct GeometryEntry
    {
        std::weak_ptr<projected_clip_surface::Surface const> Surface;
        std::shared_ptr<Buffer const> Geometry;
    };

    std::shared_ptr<Buffer const> FindGeometry(ID3D11Device* device,
        std::shared_ptr<projected_clip_surface::Surface const> const& surface)
    {
        auto found = geometry_.find(surface.get());
        if (found != geometry_.end()) {
            if (found->second.Surface.lock() == surface) return found->second.Geometry;
            geometry_.erase(found);
        }
        if (geometry_.size() >= 32) geometry_.clear();
        auto uploaded = Upload(device, *surface);
        auto geometry = uploaded ? std::make_shared<Buffer const>(std::move(*uploaded)) : nullptr;
        geometry_.emplace(surface.get(), GeometryEntry{surface, geometry});
        return geometry;
    }

    std::mutex mutex_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> parameters_;
    std::map<std::pair<ID3D11VertexShader*, ID3D11PixelShader*>, Shader> shaders_;
    std::unordered_map<projected_clip_surface::Surface const*, GeometryEntry> geometry_;
};
}
