#pragma once

#include <Extender/Client/IMGUI/AttachmentClip.h>
#include <Extender/Client/IMGUI/VulkanClipArena.h>
#include <Extender/Client/IMGUI/VulkanClipSpirv.h>
#include <Extender/Client/IMGUI/VulkanClipCamera.h>
#include <Extender/Client/IMGUI/ProjectedClipSurfaceData.h>
#include <Extender/Client/IMGUI/VulkanProjectedFragment.h>
#include <Extender/Client/IMGUI/VulkanGraphicsPipelineState.h>

namespace bg3se::vulkan_clip_pipeline
{
class Stage
{
public:
    struct DrawResult
    {
        bool Fragmentless{};
        bool Projected{};
        bool NativeCamera{};
        bool NativeWorld{};
    };

    bool Initialize(VkPhysicalDevice physical, VkDevice device)
    {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        maxSets_ = properties.limits.maxBoundDescriptorSets;
        maxLocations_ = (std::min)(properties.limits.maxVertexOutputComponents,
            properties.limits.maxFragmentInputComponents) / 4;
        device_ = device;
        if (arena_.Initialize(physical, device)) return true;
        Destroy();
        return false;
    }

    // Detach the native hooks first. The device remains alive during cleanup.
    void Destroy()
    {
        attachment_clip::VulkanPlaneAvailable = false;
        attachment_clip::ProjectedSurfaceAvailable = false;
        if (!device_) return;
        vkDeviceWaitIdle(device_);
        for (auto const& [_, entry] : pipelines_) Release(entry);
        for (auto layout : ownedLayouts_) vkDestroyPipelineLayout(device_, layout, nullptr);
        for (auto const& [_, surface] : surfaces_) arena_.DestroySurface(surface.Storage);
        arena_.Destroy();
        shaders_.clear();
        retiredShaders_.clear();
        pipelines_.clear();
        pending_.clear();
        pushedLayouts_.clear();
        ownedLayouts_.clear();
        boundGraphics_.clear();
        pipelineDiagnostics_.clear();
        surfaces_.clear();
        commandSurfaces_.clear();
        surfaceBytes_ = 0;
        shaderWords_ = 0;
        device_ = VK_NULL_HANDLE;
    }

    void RememberShader(VkShaderModule handle, VkShaderModuleCreateInfo const& info)
    {
        constexpr size_t MaxShaderWords = 16 * 1024 * 1024;
        if (internal_ || !handle || !info.pCode || info.codeSize % sizeof(uint32_t) != 0) return;
        auto size = info.codeSize / sizeof(uint32_t);
        bool graphics = false;
        for (size_t pos = 5; pos < size;) {
            auto words = info.pCode[pos] >> 16;
            if (!words || words > size - pos) break;
            if ((info.pCode[pos] & 0xffff) == vulkan_clip_spirv::detail::EntryPoint && words >= 4
                && (info.pCode[pos + 1] == 0 || info.pCode[pos + 1] == 4)) {
                graphics = true;
                break;
            }
            pos += words;
        }
        if (!graphics) return;
        std::lock_guard lock(mutex_);
        if (size == 0 || size > MaxShaderWords || shaders_.contains(handle)) return;
        if (size > MaxShaderWords - shaderWords_) {
            std::erase_if(retiredShaders_, [&](auto const& shader) {
                if (!shader.Code.expired()) return false;
                shaderWords_ -= shader.Words;
                return true;
            });
            if (size > MaxShaderWords - shaderWords_) return;
        }
        shaders_.try_emplace(handle, std::make_shared<ShaderCode const>(info.pCode, info.pCode + size));
        shaderWords_ += size;
    }

    void ForgetShader(VkShaderModule handle)
    {
        if (internal_) return;
        std::lock_guard lock(mutex_);
        auto shader = shaders_.find(handle);
        if (shader == shaders_.end()) return;
        if (shader->second.use_count() == 1) shaderWords_ -= shader->second->size();
        else retiredShaders_.push_back({shader->second, shader->second->size()});
        shaders_.erase(shader);
    }

    void RememberLayout(VkPipelineLayout handle, VkPipelineLayoutCreateInfo const& info)
    {
        if (internal_ || !handle || info.pNext || info.setLayoutCount >= maxSets_) return;
        std::lock_guard lock(mutex_);
        if (ownedLayouts_.size() >= 1024 || pushedLayouts_.contains(handle)) return;
        std::vector<VkDescriptorSetLayout> layouts;
        if (info.setLayoutCount) layouts.assign(info.pSetLayouts, info.pSetLayouts + info.setLayoutCount);
        layouts.push_back(arena_.Layout());
        auto augmented = info;
        augmented.setLayoutCount = static_cast<uint32_t>(layouts.size());
        augmented.pSetLayouts = layouts.data();
        VkPipelineLayout result{};
        InternalScope internal;
        if (vkCreatePipelineLayout(device_, &augmented, nullptr, &result) != VK_SUCCESS) return;
        ownedLayouts_.push_back(result);
        pushedLayouts_.emplace(handle, Layout{result, info.setLayoutCount});
    }

    void ForgetLayout(VkPipelineLayout handle)
    {
        if (internal_) return;
        std::lock_guard lock(mutex_);
        pushedLayouts_.erase(handle);
    }

    void RememberPipeline(VkPipeline handle, VkGraphicsPipelineCreateInfo const& info)
    {
        if (internal_ || !handle) return;
        auto extension = static_cast<VkBaseInStructure const*>(info.pNext);
        std::lock_guard lock(mutex_);
        auto& diagnostic = pipelineDiagnostics_[handle];
        diagnostic.Stages = info.stageCount;
        diagnostic.Flags = info.flags;
        diagnostic.Extension = extension ? static_cast<uint32_t>(extension->sType) : 0;
        diagnostic.Reason = "unsupported stages or extension";
        if (!observedPipeline_.exchange(true))
            INFO("Vulkan first graphics pipeline: stages %u, extension chain %u, render pass %u",
                info.stageCount, static_cast<unsigned>(info.pNext != nullptr), static_cast<unsigned>(info.renderPass != nullptr));
        if (!info.renderPass || info.stageCount == 0 || info.stageCount > 2) return;
        for (auto node = extension; node; node = node->pNext) {
            // Feedback points into caller-owned output and must not be written
            // by the extender's duplicate pipeline compilation.
            if (node->sType != VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO) return;
        }
        uint32_t vertexIndex = info.stageCount;
        uint32_t fragmentIndex = info.stageCount;
        for (uint32_t i = 0; i < info.stageCount; ++i) {
            auto const& shader = info.pStages[i];
            if (shader.pNext) return;
            if (shader.stage == VK_SHADER_STAGE_VERTEX_BIT) vertexIndex = i;
            else if (shader.stage == VK_SHADER_STAGE_FRAGMENT_BIT) fragmentIndex = i;
            else return;
        }
        if (vertexIndex == info.stageCount) return;

        if (pending_.size() >= 32768 || pending_.contains(handle) || pipelines_.contains(handle)) {
            diagnostic.Reason = "native pipeline state capacity";
            return;
        }
        auto layout = pushedLayouts_.find(info.layout);
        auto shader = shaders_.find(info.pStages[vertexIndex].module);
        if (!observedShader_.exchange(true))
            INFO("Vulkan first eligible graphics pipeline: layout %u, SPIR-V %u",
                static_cast<unsigned>(layout != pushedLayouts_.end()), static_cast<unsigned>(shader != shaders_.end()));
        if (layout == pushedLayouts_.end() || shader == shaders_.end()) {
            diagnostic.Reason = layout == pushedLayouts_.end() ? "missing layout" : "missing vertex SPIR-V";
            return;
        }
        auto fragment = fragmentIndex == info.stageCount ? shaders_.end() : shaders_.find(info.pStages[fragmentIndex].module);
        if (fragmentIndex != info.stageCount && fragment == shaders_.end()) {
            diagnostic.Reason = "missing fragment SPIR-V";
            return;
        }
        VkStructureType unsupported{};
        auto state = GraphicsPipelineState::Copy(info, unsupported);
        if (!state) {
            diagnostic.Reason = "extended fixed function state";
            diagnostic.Extension = static_cast<uint32_t>(unsupported);
            return;
        }
        pending_.emplace(handle, PendingPipeline{std::move(state), layout->second, shader->second,
            fragment == shaders_.end() ? nullptr : fragment->second, vertexIndex, fragmentIndex});
        diagnostic.Reason = "awaiting attachment draw";
    }

    void ForgetRenderPass(VkRenderPass pass)
    {
        if (internal_) return;
        std::lock_guard lock(mutex_);
        std::erase_if(pending_, [&](auto const& entry) { return entry.second.State->Info.renderPass == pass; });
    }

    void CompilePipeline(VkPipeline handle)
    {
        auto entry = pending_.find(handle);
        if (entry == pending_.end()) return;
        auto& diagnostic = pipelineDiagnostics_.at(handle);
        if (pipelines_.size() >= 1024) {
            diagnostic.Reason = "variant cache capacity";
            return;
        }
        auto pending = std::move(entry->second);
        pending_.erase(entry);
        auto const& info = pending.State->Info;
        auto const& layout = pending.GraphicsLayout;
        auto const& vertex = *pending.Vertex;
        auto const fragmentCode = pending.Fragment ? std::span<uint32_t const>(*pending.Fragment) : std::span<uint32_t const>{};
        auto set = layout.Set;
        Pipeline variants{ {}, {}, layout, info.stageCount == 1 };
        {
            auto location = vulkan_clip_spirv::ProjectVarying(vertex, fragmentCode, maxLocations_);
            if (location) {
                auto planarVertex = vulkan_clip_spirv::PassPosition(vertex, set, *location, variants.RasterYNegated);
                auto planarFragment = pending.Fragment
                    ? vulkan_projected_fragment::PatchFragment(fragmentCode, *location, set, 0, true)
                    : vulkan_projected_fragment::DepthFragment(*location, set, 0, true);
                if (!planarFragment.empty())
                    variants.Planar = Clone(info, layout, pending.VertexIndex, planarVertex, pending.FragmentIndex, planarFragment);

                auto projectedFragment = pending.Fragment
                    ? vulkan_projected_fragment::PatchFragment(fragmentCode, *location, set, 1)
                    : vulkan_projected_fragment::DepthFragment(*location, set, 1);
                if (!projectedFragment.empty()) {
                    auto projectedVertex = vulkan_clip_spirv::ProjectVertex(vertex, set, *location, true, &variants.NativeWorld);
                    variants.Projected = Clone(info, layout, pending.VertexIndex, projectedVertex, pending.FragmentIndex, projectedFragment);
                    variants.NativeCamera = variants.Projected != VK_NULL_HANDLE;
                    if (!variants.Projected) {
                        variants.NativeWorld = false;
                        projectedVertex = vulkan_clip_spirv::ProjectVertex(vertex, set, *location);
                        variants.Projected = Clone(info, layout, pending.VertexIndex, projectedVertex, pending.FragmentIndex, projectedFragment);
                    }
                    if (!variants.Projected) diagnostic.Reason = "projected compile failed";
                }
                else diagnostic.Reason = "fragment interface unsupported";
            } else diagnostic.Reason = "varying unavailable";
        }
        if (!variants.Planar && !variants.Projected) return;
        if (variants.Projected) diagnostic.Reason = "ready";
        pipelines_.emplace(handle, variants);
        if (pipelines_.size() == 1) INFO("Vulkan created first attachment clip pipeline");
    }

    void ForgetPipeline(VkPipeline handle)
    {
        if (internal_) return;
        std::lock_guard lock(mutex_);
        pipelineDiagnostics_.erase(handle);
        pending_.erase(handle);
        auto entry = pipelines_.find(handle);
        if (entry == pipelines_.end()) return;
        InternalScope internal;
        Release(entry->second);
        pipelines_.erase(entry);
        if (pipelines_.empty()) {
            attachment_clip::VulkanPlaneAvailable = false;
            attachment_clip::ProjectedSurfaceAvailable = false;
        }
    }

    void Begin(VkCommandBuffer command)
    {
        std::lock_guard lock(mutex_);
        arena_.Begin(command);
        boundGraphics_.erase(command);
        commandSurfaces_.erase(command);
    }

    void Bind(VkCommandBuffer command, VkPipelineBindPoint point, VkPipeline pipeline)
    {
        if (internal_ || point != VK_PIPELINE_BIND_POINT_GRAPHICS) return;
        std::lock_guard lock(mutex_);
        boundGraphics_.insert_or_assign(command, pipeline);
    }

    void ObserveDrawable(VkCommandBuffer command)
    {
        if (attachment_clip::VulkanPlaneAvailable.load(std::memory_order_relaxed)
            && attachment_clip::ProjectedSurfaceAvailable.load(std::memory_order_relaxed)) return;
        std::lock_guard lock(mutex_);
        auto bound = boundGraphics_.find(command);
        if (bound == boundGraphics_.end()) return;
        if (!reportedProbe_.exchange(true)) {
            auto diagnostic = pipelineDiagnostics_.find(bound->second);
            INFO("Vulkan first drawable pipeline probe: %zu snapshots, %zu observed, %s (extension %u)",
                pending_.size(), pipelineDiagnostics_.size(),
                diagnostic == pipelineDiagnostics_.end() ? "unobserved" : diagnostic->second.Reason,
                diagnostic == pipelineDiagnostics_.end() ? 0 : diagnostic->second.Extension);
        }
        CompilePipeline(bound->second);
        auto variant = pipelines_.find(bound->second);
        if (variant == pipelines_.end()) return;
        if (variant->second.Planar && !attachment_clip::VulkanPlaneAvailable.exchange(true))
            INFO("Vulkan first owned attachment draw supports plane clipping");
        if (variant->second.Projected && !attachment_clip::ProjectedSurfaceAvailable.exchange(true))
            INFO("Vulkan first owned attachment draw supports surface clipping");
    }

    template<class CameraProvider, class Function>
    std::optional<DrawResult> Draw(VkCommandBuffer command, attachment_clip::Shape const& shape,
        CameraProvider getCamera, Function next)
    {
        if ((!shape.Surface && shape.Count == 0) || shape.Count > shape.Planes.size()) {
            next();
            return {};
        }
        std::array<glm::vec4, 8> planes{};
        std::fill(planes.begin(), planes.end(), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
        std::optional<glm::mat4> clipToWorld;
        bool requestedCamera{};
        VkPipeline original{};
        Pipeline variant{};
        VkPipeline selected{};
        VkDescriptorSet set{};
        std::optional<uint32_t> offset;
        PipelineDiagnostic diagnostic;
        {
            std::unique_lock lock(mutex_);
            auto prepareWorldTransform = [&] {
                if (!requestedCamera) {
                    requestedCamera = true;
                    // A native camera provider is only needed for CPU-side
                    // world conversion, never for the native shader path.
                    lock.unlock();
                    if (auto camera = getCamera()) {
                        glm::mat4 offset(1.0f);
                        offset[3] = glm::vec4(-camera->WorldTranslate, 1.0f);
                        clipToWorld = glm::inverse(camera->OffsetViewProjection * offset);
                    }
                    lock.lock();
                }
                return clipToWorld.has_value();
            };
            auto bound = boundGraphics_.find(command);
            if (bound != boundGraphics_.end()) {
                CompilePipeline(bound->second);
                auto known = pipelineDiagnostics_.find(bound->second);
                if (known != pipelineDiagnostics_.end()) diagnostic = known->second;
                auto entry = pipelines_.find(bound->second);
                if (entry != pipelines_.end()) {
                    original = bound->second;
                    variant = entry->second;
                    if (shape.Surface && variant.Projected && (variant.NativeCamera || prepareWorldTransform())) {
                        set = GetSurface(command, shape.Surface);
                        if (set) {
                            selected = variant.Projected;
                            auto local = variant.NativeCamera ? shape.WorldToSurface : shape.WorldToSurface * *clipToWorld;
                            auto rows = glm::transpose(local);
                            rows[2] -= shape.SurfaceBias * rows[3];
                            for (glm::length_t i = 0; i < 4; ++i) planes[i] = rows[i];
                        }
                    }
                    if (!selected && shape.Count > 0 && variant.Planar && (!shape.WorldSpace || prepareWorldTransform())) {
                        selected = variant.Planar;
                        set = arena_.Set();
                        auto planeTransform = shape.WorldSpace ? glm::transpose(*clipToWorld) : glm::mat4(1.0f);
                        for (uint32_t i = 0; i < shape.Count; ++i) planes[i] = planeTransform * shape.Planes[i];
                        if (shape.WorldSpace && variant.RasterYNegated) {
                            for (uint32_t i = 0; i < shape.Count; ++i) planes[i].y = -planes[i].y;
                        }
                    }
                    if (selected) offset = arena_.Write(command, planes);
                }
            }
        }
        if (!offset) {
            if (requestedCamera && !clipToWorld
                && !reportedCameraFailure_.exchange(true)) INFO("Vulkan selected attachment has no valid clip camera");
            if (!reportedPipelineFailure_.exchange(true))
                INFO("Vulkan selected attachment had no applied variant: %s, stages %u, flags %#x, extension %u, planar %u, projected %u, GPU camera %u, CPU camera %u",
                    diagnostic.Reason, diagnostic.Stages, diagnostic.Flags, diagnostic.Extension,
                    static_cast<unsigned>(variant.Planar != VK_NULL_HANDLE),
                    static_cast<unsigned>(variant.Projected != VK_NULL_HANDLE), static_cast<unsigned>(variant.NativeCamera),
                    static_cast<unsigned>(clipToWorld.has_value()));
            next();
            return {};
        }
        InternalScope internal;
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, selected);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, variant.PipelineLayout.Handle,
            variant.PipelineLayout.Set, 1, &set, 1, &*offset);
        next();
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, original);
        auto projected = selected == variant.Projected;
        return DrawResult{variant.Fragmentless, projected, projected && variant.NativeCamera,
            projected && variant.NativeWorld};
    }

private:
    using ShaderCode = std::vector<uint32_t>;

    struct RetiredShader
    {
        std::weak_ptr<ShaderCode const> Code;
        size_t Words{};
    };

    struct Layout
    {
        VkPipelineLayout Handle{};
        uint32_t Set{};
    };

    struct Pipeline
    {
        VkPipeline Planar{};
        VkPipeline Projected{};
        Layout PipelineLayout{};
        bool Fragmentless{};
        bool NativeCamera{};
        bool RasterYNegated{};
        bool NativeWorld{};
    };

    struct PendingPipeline
    {
        std::unique_ptr<GraphicsPipelineState> State;
        Layout GraphicsLayout;
        std::shared_ptr<ShaderCode const> Vertex;
        std::shared_ptr<ShaderCode const> Fragment;
        uint32_t VertexIndex{};
        uint32_t FragmentIndex{};
    };

    struct CachedSurface
    {
        std::weak_ptr<projected_clip_surface::Surface const> Source;
        vulkan_clip_arena::UniformArena::SurfaceBuffer Storage;
        size_t Bytes{};
    };

    struct PipelineDiagnostic
    {
        char const* Reason{"unobserved pipeline"};
        uint32_t Stages{};
        uint32_t Flags{};
        uint32_t Extension{};
    };

    VkDescriptorSet GetSurface(VkCommandBuffer command,
        std::shared_ptr<projected_clip_surface::Surface const> const& surface)
    {
        auto cached = surfaces_.find(surface.get());
        if (cached != surfaces_.end() && !cached->second.Source.expired()) {
            RetainSurface(command, surface);
            return cached->second.Storage.Set;
        }
        // A live command buffer holds a strong reference. The same proof
        // that lets Begin recycle its uniforms also retires these bindings.
        std::erase_if(surfaces_, [&](auto const& entry) {
            auto const& value = entry.second;
            if (!value.Source.expired()) return false;
            arena_.DestroySurface(value.Storage);
            surfaceBytes_ -= value.Bytes;
            return true;
        });
        if (surfaces_.size() >= vulkan_clip_arena::UniformArena::SurfaceCapacity) return {};
        auto packed = projected_clip_surface::Pack(*surface);
        if (!packed) return {};
        constexpr size_t MaxSurfaceBytes = 32 * 1024 * 1024;
        auto size = (packed->Data.size() + 2) * sizeof(projected_clip_surface::Word);
        if (size > MaxSurfaceBytes - surfaceBytes_) return {};
        std::vector<projected_clip_surface::Word> words;
        words.reserve(packed->Data.size() + 2);
        words.push_back(packed->Layout);
        words.push_back(std::bit_cast<projected_clip_surface::Word>(packed->Extent));
        words.insert(words.end(), packed->Data.begin(), packed->Data.end());
        auto storage = arena_.CreateSurface(std::as_bytes(std::span(words)));
        if (!storage) return {};
        surfaceBytes_ += size;
        surfaces_.emplace(surface.get(), CachedSurface{surface, *storage, size});
        RetainSurface(command, surface);
        return storage->Set;
    }

    void RetainSurface(VkCommandBuffer command, std::shared_ptr<projected_clip_surface::Surface const> const& surface)
    {
        auto& retained = commandSurfaces_[command];
        if (std::find(retained.begin(), retained.end(), surface) == retained.end()) retained.push_back(surface);
    }

    VkShaderModule CreateShader(std::span<uint32_t const> code)
    {
        VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        info.codeSize = code.size_bytes();
        info.pCode = code.data();
        VkShaderModule module{};
        if (vkCreateShaderModule(device_, &info, nullptr, &module) != VK_SUCCESS) return {};
        return module;
    }

    VkPipeline Clone(VkGraphicsPipelineCreateInfo const& original, Layout const& layout,
        uint32_t vertexIndex, std::span<uint32_t const> vertex,
        uint32_t fragmentIndex, std::span<uint32_t const> fragment)
    {
        if (vertex.empty()) return {};
        InternalScope internal;
        auto vertexModule = CreateShader(vertex);
        if (!vertexModule) return {};
        auto fragmentModule = fragment.empty() ? VkShaderModule{} : CreateShader(fragment);
        if (!fragment.empty() && !fragmentModule) {
            vkDestroyShaderModule(device_, vertexModule, nullptr);
            return {};
        }

        auto clone = original;
        clone.pNext = nullptr;
        clone.flags &= ~(VK_PIPELINE_CREATE_DERIVATIVE_BIT | VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT
            | VK_PIPELINE_CREATE_EARLY_RETURN_ON_FAILURE_BIT);
        clone.basePipelineHandle = VK_NULL_HANDLE;
        clone.basePipelineIndex = -1;
        clone.layout = layout.Handle;
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        std::copy_n(original.pStages, original.stageCount, stages.begin());
        stages[vertexIndex].module = vertexModule;
        if (fragmentModule) {
            if (fragmentIndex == original.stageCount) {
                ++clone.stageCount;
                stages[fragmentIndex].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stages[fragmentIndex].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
                stages[fragmentIndex].pName = "main";
            }
            stages[fragmentIndex].module = fragmentModule;
        }
        clone.pStages = stages.data();
        VkPipeline result{};
        auto status = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &clone, nullptr, &result);
        if (fragmentModule) vkDestroyShaderModule(device_, fragmentModule, nullptr);
        vkDestroyShaderModule(device_, vertexModule, nullptr);
        return status == VK_SUCCESS ? result : VkPipeline{};
    }

    void Release(Pipeline const& variants)
    {
        if (variants.Planar) vkDestroyPipeline(device_, variants.Planar, nullptr);
        if (variants.Projected) vkDestroyPipeline(device_, variants.Projected, nullptr);
    }

    struct InternalScope
    {
        InternalScope() { internal_ = true; }
        ~InternalScope() { internal_ = false; }
    };

    inline static thread_local bool internal_{};
    VkDevice device_{};
    uint32_t maxSets_{};
    uint32_t maxLocations_{};
    size_t shaderWords_{};
    size_t surfaceBytes_{};
    std::atomic_bool observedPipeline_{};
    std::atomic_bool observedShader_{};
    std::atomic_bool reportedCameraFailure_{};
    std::atomic_bool reportedPipelineFailure_{};
    std::atomic_bool reportedProbe_{};
    std::mutex mutex_;
    vulkan_clip_arena::UniformArena arena_;
    std::unordered_map<VkShaderModule, std::shared_ptr<ShaderCode const>> shaders_;
    std::vector<RetiredShader> retiredShaders_;
    std::unordered_map<VkPipelineLayout, Layout> pushedLayouts_;
    std::vector<VkPipelineLayout> ownedLayouts_;
    std::unordered_map<VkPipeline, Pipeline> pipelines_;
    std::unordered_map<VkPipeline, PendingPipeline> pending_;
    std::unordered_map<VkPipeline, PipelineDiagnostic> pipelineDiagnostics_;
    std::unordered_map<VkCommandBuffer, VkPipeline> boundGraphics_;
    std::unordered_map<projected_clip_surface::Surface const*, CachedSurface> surfaces_;
    std::unordered_map<VkCommandBuffer, std::vector<std::shared_ptr<projected_clip_surface::Surface const>>> commandSurfaces_;
};
}
