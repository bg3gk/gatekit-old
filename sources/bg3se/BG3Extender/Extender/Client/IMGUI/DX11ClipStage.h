#pragma once

#include <Extender/Client/IMGUI/DX11ConvexClip.h>
#include <Extender/Client/IMGUI/DX11DrawTracking.h>
#include <Extender/Client/IMGUI/DX11CameraBuffers.h>
#include <Extender/Client/IMGUI/DX11ProjectedClip.h>
#include <Extender/Client/IMGUI/DX11ProjectedMaterial.h>
#include <Extender/Client/IMGUI/DX11ProjectedVarying.h>
#include <Extender/Client/IMGUI/DX11PixelMaskGraft.h>
#include <bitset>
#include <map>
#include <tuple>
#include <vector>

#pragma comment(lib, "d3dcompiler.lib")
BEGIN_SE()

enum class CaptureVertexShaderTag {};
enum class CapturePixelShaderTag {};
enum class ClipIndexedTag {};
enum class ClipIndexedInstancedTag {};

using CaptureVertexShader = WrappableFunction<CaptureVertexShaderTag,
    HRESULT(ID3D11Device*, void const*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**)>;
using CapturePixelShader = WrappableFunction<CapturePixelShaderTag,
    HRESULT(ID3D11Device*, void const*, SIZE_T, ID3D11ClassLinkage*, ID3D11PixelShader**)>;
using ClipIndexed = WrappableFunction<ClipIndexedTag, void(ID3D11DeviceContext*, UINT, UINT, INT)>;
using ClipIndexedInstanced = WrappableFunction<ClipIndexedInstancedTag, void(ID3D11DeviceContext*, UINT, UINT, UINT, INT, UINT)>;

CaptureVertexShader* CaptureVertexShader::gHook;
CapturePixelShader* CapturePixelShader::gHook;
ClipIndexed* ClipIndexed::gHook;
ClipIndexedInstanced* ClipIndexedInstanced::gHook;

namespace dx11_clip_stage
{
    inline dx11_camera_buffers::Tracker Cameras;

    class Stage
    {
    public:
        std::array<uint64_t, 7> Counts() const
        {
            return {ordinary_.load(), instance_.load(), shadow_.load(), depth_.load(), shadowSelected_.load(),
                projectedDraws_.load(), projectedShadows_.load()};
        }

        bool SupportsSurface(std::shared_ptr<projected_clip_surface::Surface const> const& surface, float bias)
        {
            return surface && !surface->Triangles.empty() && std::isfinite(bias);
        }

        bool Install(ID3D11Device* device, ID3D11DeviceContext* context)
        {
            if (!device || !context) return false;
            if (vertex_.IsWrapped()) return true;

            auto deviceVmt = *reinterpret_cast<void***>(device);
            auto contextVmt = *reinterpret_cast<void***>(context);
            vertex_.SetWrapper(&CreateVertex, this);
            pixel_.SetWrapper(&CreatePixel, this);
            indexed_.SetWrapper(&DrawIndexed, this);
            instanced_.SetWrapper(&DrawIndexedInstanced, this);

            dx11_draw_tracking::Transaction transaction;
            if (!transaction) return false;
            vertex_.Wrap(deviceVmt[12]);
            pixel_.Wrap(deviceVmt[15]);
            indexed_.Wrap(contextVmt[12]);
            instanced_.Wrap(contextVmt[20]);
            if (!transaction.Commit()) return false;
            if (vertex_.IsWrapped() && pixel_.IsWrapped() && indexed_.IsWrapped() && instanced_.IsWrapped()) return true;
            Uninstall();
            return false;
        }

        void Uninstall()
        {
            if (!(vertex_.IsWrapped() || pixel_.IsWrapped() || indexed_.IsWrapped() || instanced_.IsWrapped())) return;
            dx11_draw_tracking::Transaction transaction;
            if (!transaction) return;
            instanced_.Unwrap();
            indexed_.Unwrap();
            pixel_.Unwrap();
            vertex_.Unwrap();
            transaction.Commit();
            vertex_.ClearHook();
            pixel_.ClearHook();
            indexed_.ClearHook();
            instanced_.ClearHook();
            projectedMaterial_.Clear();

            std::lock_guard lock(mutex_);
            shaderData_.clear();
            geometry_.clear();
            regions_.clear();
            parameters_.Reset();
            prefixes_ = {};
            bytes_ = 0;
            Cameras.Clear();
        }

    private:
        using Buffer = std::vector<std::byte>;
        using Constants = dx11_convex_clip::Constants;
        using ConvexPlanes = dx11_draw_tracking::ConvexPlanes;
        static constexpr UINT Slot = 0;

        struct ShaderData
        {
            Microsoft::WRL::ComPtr<ID3D11DeviceChild> Owner;
            Buffer Bytes;
            std::optional<bool> SplitSafe;
        };

        void Remember(ID3D11DeviceChild* shader, void const* data, SIZE_T size)
        {
            if (!shader || !data || size == 0 || size > 1024 * 1024) return;
            std::lock_guard lock(mutex_);
            if (shaderData_.size() >= 8192 || bytes_ + size > 96 * 1024 * 1024 || shaderData_.contains(shader)) return;
            auto first = static_cast<std::byte const*>(data);
            shaderData_.try_emplace(shader, ShaderData{shader, Buffer(first, first + size)});
            bytes_ += size;
        }

        static HRESULT CreateVertex(Stage* self, CaptureVertexShader::BaseFuncType* next,
            ID3D11Device* device, void const* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11VertexShader** result)
        {
            auto status = next(device, code, size, linkage, result);
            if (SUCCEEDED(status) && result && !linkage)
                self->Remember(*result, code, size);
            return status;
        }

        static HRESULT CreatePixel(Stage* self, CapturePixelShader::BaseFuncType* next,
            ID3D11Device* device, void const* code, SIZE_T size, ID3D11ClassLinkage* linkage, ID3D11PixelShader** result)
        {
            auto status = next(device, code, size, linkage, result);
            if (SUCCEEDED(status) && result && !linkage && !buildingProjectedShader_)
                self->Remember(*result, code, size);
            return status;
        }

        static void DrawIndexed(Stage* self, ClipIndexed::BaseFuncType* next,
            ID3D11DeviceContext* context, UINT count, UINT start, INT base)
        {
            self->Draw(context, false, dx11_draw_tracking::Tracker::Current(),
                [&] { next(context, count, start, base); });
        }

        static void DrawIndexedInstanced(Stage* self, ClipIndexedInstanced::BaseFuncType* next,
            ID3D11DeviceContext* context, UINT count, UINT instances, UINT start, INT base, UINT startInstance)
        {
            auto draw = [&](UINT instancesToDraw, UINT offset) {
                next(context, count, instancesToDraw, start, base, startInstance + offset);
            };
            if (instances == 1) {
                self->Draw(context, true, dx11_draw_tracking::Tracker::Current(), [&] { draw(1, 0); });
                return;
            }
            auto batch = dx11_draw_tracking::Tracker::CurrentBatch();
            if (!batch || batch->Count != instances || startInstance != 0
                || !self->CanSplitInstances(context)) {
                draw(instances, 0);
                return;
            }
            if (!self->loggedSplit_.exchange(true)) {
                INFO("DX11 attachment clip split a native indexed instance batch (%u members, %u masked)",
                    instances, static_cast<uint32_t>(batch->Masks.size()));
            }

            UINT first = 0;
            for (auto const& mask : batch->Masks) {
                if (mask.Index > first) draw(mask.Index - first, first);
                self->Draw(context, true, &mask.Planes, [&] { draw(1, mask.Index); });
                first = mask.Index + 1;
            }
            if (first < instances) draw(instances - first, first);
        }

        bool ShaderAllowsSplit(ID3D11DeviceChild* shader)
        {
            auto found = shaderData_.find(shader);
            if (found == shaderData_.end()) return false;
            auto& data = found->second;
            if (data.SplitSafe) return *data.SplitSafe;
            data.SplitSafe = false;
            Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
            if (FAILED(D3DReflect(data.Bytes.data(), data.Bytes.size(), IID_ID3D11ShaderReflection,
                reinterpret_cast<void**>(reflection.GetAddressOf())))) return false;
            D3D11_SHADER_DESC description{};
            if (FAILED(reflection->GetDesc(&description))) return false;
            for (UINT i = 0; i < description.InputParameters; ++i) {
                D3D11_SIGNATURE_PARAMETER_DESC input{};
                if (FAILED(reflection->GetInputParameterDesc(i, &input)) || input.SystemValueType == D3D_NAME_INSTANCE_ID
                    || input.SystemValueType == D3D_NAME_PRIMITIVE_ID) return false;
            }
            data.SplitSafe = true;
            return true;
        }

        bool CanSplitInstances(ID3D11DeviceContext* context)
        {
            Microsoft::WRL::ComPtr<ID3D11GeometryShader> geometry;
            Microsoft::WRL::ComPtr<ID3D11HullShader> hull;
            Microsoft::WRL::ComPtr<ID3D11DomainShader> domain;
            context->GSGetShader(geometry.GetAddressOf(), nullptr, nullptr);
            context->HSGetShader(hull.GetAddressOf(), nullptr, nullptr);
            context->DSGetShader(domain.GetAddressOf(), nullptr, nullptr);
            if (geometry || hull || domain) return false;
            Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;
            Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
            context->VSGetShader(vertex.GetAddressOf(), nullptr, nullptr);
            context->PSGetShader(pixel.GetAddressOf(), nullptr, nullptr);
            std::lock_guard lock(mutex_);
            // StartInstanceLocation advances per-instance IA streams, while
            // SV_InstanceID would restart from zero on every split draw.
            return vertex && ShaderAllowsSplit(vertex.Get()) && (!pixel || ShaderAllowsSplit(pixel.Get()));
        }

        template<class Function>
        void Draw(ID3D11DeviceContext* context, bool instanced, ConvexPlanes const* planes, Function next)
        {
            if (!planes || (!planes->Surface && planes->Count == 0) || planes->Count > planes->Planes.size()) {
                next();
                return;
            }
            auto shadow = planes->IsShadow();
            if (shadow) ++shadowSelected_;

            bool depthOnly{};
            auto projected = static_cast<bool>(planes->Surface);
            glm::mat4 clipToWorld(1.0f);
            if (projected || planes->WorldSpace) {
                auto camera = Cameras.AtDraw(context);
                if (!camera) {
                    next();
                    return;
                }
                glm::mat4 projection{};
                std::memcpy(&projection[0][0], camera->OffsetViewProjection.data(), 16 * sizeof(float));
                glm::mat4 translate(1.0f);
                translate[3] = glm::vec4(-camera->WorldTranslate[0], -camera->WorldTranslate[1], -camera->WorldTranslate[2], 1.0f);
                auto worldToClip = projection * translate;
                auto determinant = glm::determinant(worldToClip);
                if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) {
                    next();
                    return;
                }
                clipToWorld = glm::inverse(worldToClip);
            }

            if (projected && projectedMaterial_.Run(context, *planes, planes->WorldToSurface * clipToWorld,
                [this](ID3D11Device* device, ID3D11VertexShader* vertex, ID3D11PixelShader* pixel) {
                    return BuildProjectedShader(device, vertex, pixel);
                }, next, depthOnly)) {
                RecordClippedDraw(instanced, shadow, depthOnly);
                ++projectedDraws_;
                if (shadow) ++projectedShadows_;
                if (!loggedProjected_.exchange(true)) INFO("DX11 projected surface applied to an indexed draw");
                return;
            }

            auto regions = projected ? GetRegions(planes->Surface) : nullptr;
            projected = static_cast<bool>(regions);
            auto count = projected ? static_cast<uint32_t>(dx11_projected_clip::Region{}.size()) : planes->Count;
            Microsoft::WRL::ComPtr<ID3D11Buffer> parameters;
            Microsoft::WRL::ComPtr<ID3D11GeometryShader> shader;
            if (count == 0 || !GetStage(context, count, projected, parameters, shader, depthOnly)) {
                next();
                return;
            }

            Microsoft::WRL::ComPtr<ID3D11Buffer> original;
            context->GSGetConstantBuffers(Slot, 1, original.GetAddressOf());
            if (original) {
                next();
                return;
            }
            Constants constants{};
            constants.PlaneCount = count;
            auto planeTransform = glm::transpose(clipToWorld);
            if (projected) {
                planeTransform *= glm::transpose(planes->WorldToSurface);
            }

            auto drawRegion = [&](auto const& region) {
                for (uint32_t i = 0; i < count; ++i) {
                    auto p = region[i];
                    if (projected && p.z == -1.0f) p.w += planes->SurfaceBias;
                    p = planeTransform * p;
                    constants.Planes[i] = {p.x, p.y, p.z, p.w};
                }
                context->UpdateSubresource(parameters.Get(), 0, nullptr, &constants, 0, 0);
                next();
            };
            context->GSSetConstantBuffers(Slot, 1, parameters.GetAddressOf());
            context->GSSetShader(shader.Get(), nullptr, 0);
            if (regions) {
                for (auto const& region : *regions) drawRegion(region);
            } else {
                drawRegion(planes->Planes);
            }
            context->GSSetShader(nullptr, nullptr, 0);
            context->GSSetConstantBuffers(Slot, 1, original.GetAddressOf());
            RecordClippedDraw(instanced, shadow, depthOnly);
            if (!loggedDraw_.exchange(true)) INFO("DX11 convex clipping applied to an indexed draw");
        }

        void RecordClippedDraw(bool instanced, bool shadow, bool depthOnly)
        {
            if (instanced) ++instance_; else ++ordinary_;
            if (shadow) ++shadow_;
            if (depthOnly) ++depth_;
        }

        static std::optional<dx11_projected_surface::Slots> FindProjectedSlots(std::span<uint32_t const> words)
        {
            using namespace dx11_pixel_mask;
            auto parts = Parts(words);
            auto instructions = parts ? Instructions(Bytecode(*parts)) : std::nullopt;
            if (!instructions) return {};
            std::bitset<D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT> constants;
            std::bitset<D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT> resources;
            for (auto instruction : *instructions) {
                if (instruction.size() < 3) continue;
                auto slot = instruction[2];
                switch (Opcode(instruction)) {
                case ConstantBuffer:
                    if (slot < constants.size()) constants.set(slot);
                    break;
                case Resource:
                case RawResource:
                case StructuredResource:
                    if (slot < resources.size()) resources.set(slot);
                    break;
                }
            }
            auto freeSlot = [](auto const& slots) -> std::optional<uint32_t> {
                for (size_t i = slots.size(); i > 0; --i) {
                    if (!slots.test(i - 1)) return static_cast<uint32_t>(i - 1);
                }
                return {};
            };
            auto parameters = freeSlot(constants);
            auto surface = freeSlot(resources);
            if (!parameters || !surface) return {};
            return dx11_projected_surface::Slots{*parameters, *surface};
        }

        dx11_projected_surface::MaterialStage::Shader BuildProjectedShader(ID3D11Device* device,
            ID3D11VertexShader* vertexShader, ID3D11PixelShader* original)
        {
            Buffer vertex;
            std::vector<uint32_t> native;
            std::optional<uint32_t> minimumRegister{0};
            dx11_projected_surface::Slots slots;
            std::string reason;
            {
                std::lock_guard lock(mutex_);
                auto foundVertex = shaderData_.find(vertexShader);
                if (foundVertex == shaderData_.end()) return {};
                vertex = foundVertex->second.Bytes;
                if (original) {
                    auto found = shaderData_.find(original);
                    if (found == shaderData_.end() || found->second.Bytes.size() % sizeof(uint32_t) != 0) return {};
                    auto const& bytes = found->second.Bytes;
                    native.resize(bytes.size() / sizeof(uint32_t));
                    std::memcpy(native.data(), bytes.data(), bytes.size());
                }
            }
            if (original) {
                minimumRegister = dx11_pixel_mask::SurfaceRegister(native);
                if (!minimumRegister) {
                    if (!loggedProjectedFailure_.exchange(true))
                        WARN("DX11 projected mask cannot reserve an interpolated material input");
                    return {};
                }
                auto available = FindProjectedSlots(native);
                if (!available) {
                    if (!loggedProjectedFailure_.exchange(true))
                        WARN("DX11 projected mask cannot reserve shader resource slots");
                    return {};
                }
                slots = *available;
            }
            auto geometry = dx11_projected_varying::Compile(vertex, std::as_bytes(std::span(native)),
                *minimumRegister, dx11_projected_surface::GeometryParameterSlot);
            if (!geometry.Bytecode) {
                if (!loggedProjectedFailure_.exchange(true))
                    WARN("DX11 projected geometry stage is incompatible: %s", geometry.Error.c_str());
                return {};
            }
            auto position = geometry.SurfaceRegister;
            if (position >= D3D11_PS_INPUT_REGISTER_COUNT) return {};

            auto key = std::make_tuple(position, slots.Parameters, slots.Surface);
            auto& prefix = prefixes_[key];
            if (!prefix) {
                auto source = dx11_projected_surface::Hlsl(position, slots);
                Microsoft::WRL::ComPtr<ID3DBlob> errors;
                if (FAILED(D3DCompile(source.data(), source.size(), nullptr, nullptr, nullptr, "main", "ps_5_0",
                    D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                    prefix.GetAddressOf(), errors.GetAddressOf()))) {
                    if (errors && !loggedProjectedFailure_.exchange(true))
                        WARN("DX11 projected mask shader compilation failed: %s",
                            static_cast<char const*>(errors->GetBufferPointer()));
                    return {};
                }
            }
            auto words = std::span(static_cast<uint32_t const*>(prefix->GetBufferPointer()),
                prefix->GetBufferSize() / sizeof(uint32_t));
            std::optional<std::vector<uint32_t>> patched;
            if (original) {
                patched = dx11_pixel_mask::GraftSurfaceMask(native, words, &reason);
                if (!patched) {
                    if (!loggedProjectedFailure_.exchange(true))
                        WARN("DX11 projected mask skipped a material shader: %s", reason.c_str());
                    return {};
                }
                words = std::span<uint32_t const>(*patched);
            }
            Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
            Microsoft::WRL::ComPtr<ID3D11GeometryShader> geometryShader;
            if (FAILED(device->CreateGeometryShader(geometry.Bytecode->GetBufferPointer(),
                geometry.Bytecode->GetBufferSize(), nullptr, geometryShader.GetAddressOf()))) return {};
            buildingProjectedShader_ = true;
            auto status = device->CreatePixelShader(words.data(), words.size_bytes(), nullptr, shader.GetAddressOf());
            buildingProjectedShader_ = false;
            if (FAILED(status) && !loggedProjectedFailure_.exchange(true))
                WARN("DX11 projected shader creation failed: 0x%x", static_cast<uint32_t>(status));
            return {std::move(shader), std::move(geometryShader), slots};
        }

        using Regions = std::vector<dx11_projected_clip::Region>;

        std::shared_ptr<Regions const> GetRegions(std::shared_ptr<projected_clip_surface::Surface const> const& surface)
        {
            std::lock_guard lock(mutex_);
            auto key = surface.get();
            if (auto found = regions_.find(key); found != regions_.end()) {
                if (found->second.Surface.lock() == surface) return found->second.Geometry;
                regions_.erase(found);
            }
            if (regions_.size() >= 32) regions_.clear();
            auto partition = dx11_projected_clip::Partition(*surface, 0.0f);
            auto result = partition ? std::make_shared<Regions const>(std::move(*partition)) : nullptr;
            regions_.emplace(key, RegionCache{surface, result});
            return result;
        }

        bool GetStage(ID3D11DeviceContext* context, uint32_t count, bool keepInterior,
            Microsoft::WRL::ComPtr<ID3D11Buffer>& parameters,
            Microsoft::WRL::ComPtr<ID3D11GeometryShader>& shader, bool& depthOnly)
        {
            D3D11_PRIMITIVE_TOPOLOGY topology{};
            context->IAGetPrimitiveTopology(&topology);
            if (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return false;

            Microsoft::WRL::ComPtr<ID3D11GeometryShader> gs;
            Microsoft::WRL::ComPtr<ID3D11HullShader> hs;
            Microsoft::WRL::ComPtr<ID3D11DomainShader> ds;
            context->GSGetShader(gs.GetAddressOf(), nullptr, nullptr);
            context->HSGetShader(hs.GetAddressOf(), nullptr, nullptr);
            context->DSGetShader(ds.GetAddressOf(), nullptr, nullptr);
            if (gs || hs || ds) return false;

            Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;
            Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
            context->VSGetShader(vs.GetAddressOf(), nullptr, nullptr);
            context->PSGetShader(ps.GetAddressOf(), nullptr, nullptr);
            if (!vs) return false;
            depthOnly = !ps;

            Microsoft::WRL::ComPtr<ID3D11Device> device;
            context->GetDevice(device.GetAddressOf());
            std::lock_guard lock(mutex_);
            auto key = std::make_tuple(vs.Get(), ps.Get(), count, keepInterior);
            auto vertexData = shaderData_.find(vs.Get());
            auto pixelData = shaderData_.find(ps.Get());
            if (vertexData == shaderData_.end() || (ps && pixelData == shaderData_.end())) return false;
            auto [found, fresh] = geometry_.try_emplace(key);
            if (fresh) {
                auto vertex = std::span<std::byte const>(vertexData->second.Bytes);
                auto pixel = ps ? std::span<std::byte const>(pixelData->second.Bytes) : std::span<std::byte const>{};
                auto built = dx11_convex_clip::Compile(vertex, pixel, count, Slot, keepInterior);
                if (built.Bytecode)
                    device->CreateGeometryShader(built.Bytecode->GetBufferPointer(),
                        built.Bytecode->GetBufferSize(), nullptr, found->second.GetAddressOf());
                else if (!loggedFailure_.exchange(true))
                    WARN("DX11 convex clipping skipped an unsupported shader: %s", built.Error.c_str());
            }
            if (!found->second) return false;
            if (!parameters_) {
                D3D11_BUFFER_DESC desc{};
                desc.ByteWidth = sizeof(Constants);
                desc.Usage = D3D11_USAGE_DEFAULT;
                desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                if (FAILED(device->CreateBuffer(&desc, nullptr, parameters_.GetAddressOf())))
                    return false;
            }
            parameters = parameters_;
            shader = found->second;
            return true;
        }

        std::mutex mutex_;
        CaptureVertexShader vertex_;
        CapturePixelShader pixel_;
        ClipIndexed indexed_;
        ClipIndexedInstanced instanced_;
        size_t bytes_{};
        std::atomic_bool loggedDraw_{};
        std::atomic_bool loggedSplit_{};
        std::atomic_bool loggedFailure_{};
        std::atomic_bool loggedProjected_{}, loggedProjectedFailure_{};
        inline static thread_local bool buildingProjectedShader_{};
        std::atomic_uint64_t ordinary_{}, instance_{}, shadow_{}, depth_{}, shadowSelected_{};
        std::atomic_uint64_t projectedDraws_{}, projectedShadows_{};
        dx11_projected_surface::MaterialStage projectedMaterial_;
        std::map<std::tuple<uint32_t, uint32_t, uint32_t>, Microsoft::WRL::ComPtr<ID3DBlob>> prefixes_;
        Microsoft::WRL::ComPtr<ID3D11Buffer> parameters_;
        std::unordered_map<ID3D11DeviceChild*, ShaderData> shaderData_;
        struct RegionCache
        {
            std::weak_ptr<projected_clip_surface::Surface const> Surface;
            std::shared_ptr<Regions const> Geometry;
        };
        std::map<projected_clip_surface::Surface const*, RegionCache> regions_;
        std::map<std::tuple<ID3D11VertexShader*, ID3D11PixelShader*, uint32_t, bool>,
            Microsoft::WRL::ComPtr<ID3D11GeometryShader>> geometry_;
    };
}

END_SE()
