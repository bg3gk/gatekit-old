#pragma once

#include <GameDefinitions/Base/Base.h>
#include <Extender/Client/IMGUI/Backends.h>
#include <Extender/Client/IMGUI/TextureMirror.inl>
#include <Extender/Client/IMGUI/VulkanRigidReadback.h>
#include <Extender/Client/IMGUI/VulkanClothQueueObservation.h>
#include <Extender/Client/IMGUI/VulkanDrawTracking.h>
#include <Extender/Client/IMGUI/VulkanClipCamera.h>
#include <Extender/Client/IMGUI/VulkanClipPipeline.h>
#include <Extender/Client/IMGUI/VulkanScreenshot.h>
#include <Extender/ScriptExtender.h>
#include <CoreLib/Wrappers.h>
#include <vulkan/vulkan.h>
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui_internal.h>

BEGIN_SE()

#define VK_HOOK(name) enum class Vk##name##HookTag {}; \
    using Vk##name##HookType = WrappableFunction<Vk##name##HookTag, decltype(vk##name)>; \
    Vk##name##HookType* Vk##name##HookType::gHook;

VK_HOOK(CreateInstance)
VK_HOOK(CreateDevice)
VK_HOOK(DestroyDevice)
VK_HOOK(CreatePipelineCache)
VK_HOOK(CreateSwapchainKHR)
VK_HOOK(DestroySwapchainKHR)
VK_HOOK(QueuePresentKHR)
VK_HOOK(CmdDrawIndexed)
VK_HOOK(CreateShaderModule)
VK_HOOK(DestroyShaderModule)
VK_HOOK(CreatePipelineLayout)
VK_HOOK(DestroyPipelineLayout)
VK_HOOK(CreateGraphicsPipelines)
VK_HOOK(DestroyPipeline)
VK_HOOK(DestroyRenderPass)
VK_HOOK(CmdBindPipeline)
VK_HOOK(BeginCommandBuffer)

extern "C" void* GateKitSymbolAddress(char const* name);

END_SE()


#define VK_ACCESS_ALL_READ_BITS                                                        \
  (VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT |                    \
   VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT |                  \
   VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_SHADER_READ_BIT |                   \
   VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | \
   VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT | VK_ACCESS_MEMORY_READ_BIT)

#define VK_CHECK(expr) { auto _rval = (expr); if (_rval != VK_SUCCESS) { ERR(#expr " failed: %d", _rval); } }

BEGIN_NS(extui)

class VulkanBackend : public RenderingBackend
{
public:
    static constexpr unsigned TextureSoftCap = 2000;
    static constexpr unsigned TextureHardCap = 2048;

    VulkanBackend(IMGUIManager& ui) : ui_(ui) {}

    ~VulkanBackend() override
    {
        IMGUI_DEBUG("Destroying VK backend");
        vulkan_rigid_readback::Reset();
        releaseSwapChain(swapchain_);
        DestroyUI();
        DisableHooks();
    }

    void EnableHooks() override
    {
        if (CreateInstanceHook_.IsWrapped()) return;

        IMGUI_DEBUG("VulkanBackend::EnableHooks()");

        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        auto createInstance = vkGetInstanceProcAddr(nullptr, "vkCreateInstance");
        CreateInstanceHook_.Wrap(createInstance);
        DetourTransactionCommit();

        CreateInstanceHook_.SetPostHook(&VulkanBackend::vkCreateInstanceHooked, this);
        CreateDeviceHook_.SetWrapper(&VulkanBackend::CreateClipDevice, this);
        DestroyDeviceHook_.SetPreHook(&VulkanBackend::vkDestroyDeviceHooked, this);
        CreatePipelineCacheHook_.SetPostHook(&VulkanBackend::vkCreatePipelineCacheHooked, this);
        CreateSwapchainKHRHook_.SetWrapper(&VulkanBackend::CreateCaptureSwapchain, this);
        DestroySwapchainKHRHook_.SetPreHook(&VulkanBackend::vkDestroySwapchainKHRHooked, this);
        QueuePresentKHRHook_.SetWrapper(&VulkanBackend::PresentFrame, this);
    }

    void DisableHooks() override
    {
        if (!CreateInstanceHook_.IsWrapped()) return;

        IMGUI_DEBUG("VulkanBackend::DisableHooks()");
        DisableDrawObservation();

        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        CreateInstanceHook_.Unwrap();
        CreateDeviceHook_.Unwrap();
        DestroyDeviceHook_.Unwrap();
        CreatePipelineCacheHook_.Unwrap();
        CreateSwapchainKHRHook_.Unwrap();
        DestroySwapchainKHRHook_.Unwrap();
        QueuePresentKHRHook_.Unwrap();
        DetourTransactionCommit();
    }

    void InitializeUI() override
    {
        if (initialized_) return;

        IMGUI_DEBUG("VulkanBackend::InitializeUI()");

        VkDescriptorPoolSize poolSize
        {
            .type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            .descriptorCount = TextureHardCap,
        };

        VkDescriptorPoolCreateInfo createInfo
        {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .pNext = nullptr,
            .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
            .maxSets = TextureHardCap,
            .poolSizeCount = 1,
            .pPoolSizes = &poolSize
        };
        VK_CHECK(vkCreateDescriptorPool(device_, &createInfo, nullptr, &descriptorPool_));

        IMGUI_DEBUG("VK initialization: desc pool %p", descriptorPool_);

        ImGui_ImplVulkan_InitInfo init_info = {};
        init_info.Instance = instance_;
        init_info.PhysicalDevice = physicalDevice_;
        init_info.Device = device_;
        init_info.QueueFamily = queueFamily_;
        init_info.Queue = renderQueue_;
        init_info.PipelineCache = pipelineCache_;
        init_info.DescriptorPool = descriptorPool_;
        init_info.MinImageCount = swapchain_.images_.size();
        init_info.ImageCount = swapchain_.images_.size();
        init_info.Allocator = nullptr;
        init_info.CheckVkResultFn = [](VkResult err) {
            if (err != VK_SUCCESS) {
                ERR("[IMGUI] VK operation failed: %d", err);
                TryDebugBreak();
            }
        };

        init_info.PipelineInfoMain.RenderPass = swapchain_.renderPass_;
        init_info.PipelineInfoMain.Subpass = 0;
        init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        ImGui_ImplVulkan_Init(&init_info);

        initialized_ = true;

        IMGUI_DEBUG("VK POSTINIT - uiFrameworkStarted %d", uiFrameworkStarted_ ? 1 : 0);
        IMGUI_DEBUG("    Instance %p, PhysicalDevice %p, Device %p", instance_, physicalDevice_, device_);
        IMGUI_DEBUG("    QueueFamily %d, RenderQueue %p", queueFamily_, renderQueue_, swapChain_);
        IMGUI_DEBUG("    PipelineCache %p, DescriptorPool %p", pipelineCache_, descriptorPool_);
        IMGUI_DEBUG("VK SWAPCHAIN");
        IMGUI_DEBUG("    SwapChain %p, RenderPass %p, CommandPool %p", swapChain_, swapchain_.renderPass_, swapchain_.commandPool_);
        IMGUI_DEBUG("VK FRAMEBUFFERS");
        for (auto const& image : swapchain_.images_) {
            IMGUI_DEBUG("    Image %p, FB %p, View %p, Fence %p", image.image, image.framebuffer, image.view, image.fence);
        }
    }

    void DestroyUI() override
    {
        if (!initialized_) return;

        IMGUI_DEBUG("VK shutdown");

        mirroredTextures_.Destroy(&ImGui_ImplVulkan_UpdateTexture);
        ImGui_ImplVulkan_Shutdown();
        drawViewport_ = -1;
        initialized_ = false;
    }

    void NewFrame() override
    {
        // Speculative check to avoid unnecessary locking
        if (!initialized_) return;

        OPTICK_EVENT(Optick::Category::Rendering);
        std::lock_guard _(globalResourceLock_);

        // Locked check (at this point we're certain noone is manipulating the initialized flag)
        if (!initialized_) return;

        curViewport_ = (curViewport_ + 1) % viewports_.size();
        GImGui->Viewports[0] = &viewports_[curViewport_].Viewport;

        ImGui_ImplVulkan_NewFrame();
        IMGUI_FRAME_DEBUG("VK: NewFrame");
    }

    void FinishFrame() override
    {
        // Speculative check to avoid unnecessary locking
        if (!initialized_) return;

        OPTICK_EVENT(Optick::Category::Rendering);
        std::lock_guard _(globalResourceLock_);

        // Locked check (at this point we're certain noone is manipulating the initialized flag)
        if (!initialized_) return;

        auto& vp = viewports_[curViewport_].Viewport;
        auto& drawLists = viewports_[curViewport_].ClonedDrawLists;

        for (auto list : drawLists) {
            list->~ImDrawList();
            IM_FREE(list);
        }

        drawLists.clear();

        for (int i = 0; i < vp.DrawDataP.CmdLists.Size; i++) {
            auto list = vp.DrawDataP.CmdLists[i];
            auto drawList = list->CloneOutput();
            vp.DrawDataP.CmdLists[i] = drawList;
            drawLists.push_back(drawList);
        }

        mirroredTextures_.Sync(vp.DrawDataP);
        drawViewport_ = curViewport_;
        IMGUI_FRAME_DEBUG("VK: FinishFrame");
    }

    void ClearFrame() override
    {
        if (!initialized_) return;

        drawViewport_ = -1;
    }

    std::optional<TextureLoadResult> RegisterTexture(TextureDescriptor* descriptor) override
    {
        if (!initialized_) return {};

        if (descriptor->Vulkan.Views.size() != 1 || !descriptor->Vulkan.Views[0]->View) {
            ERR("VK texture has no render view?");
            return {};
        }

        auto view = descriptor->Vulkan.Views[0]->View;
        if (!view) return {};

        if (textures_ > TextureSoftCap) {
            if (!textureLimitWarningShown_) {
                ERR("UI texture limit reached. Newly loaded textures may not load or render correctly");
                textureLimitWarningShown_ = true;
            }
            return {};
        }

        textures_++;
        return TextureLoadResult{ 
            TextureOpaqueHandle(view),
            descriptor->Vulkan.ImageData.Width, 
            descriptor->Vulkan.ImageData.Height
        };
    }

    void UnregisterTexture(TextureOpaqueHandle opaqueHandle) override
    {
        if (!initialized_) return;

        // The descriptor pool is shared with font texture uploads on the render thread
        std::lock_guard _(globalResourceLock_);
        auto imageView = static_cast<VkImageView>(opaqueHandle);
        auto desc = textureDescriptors_.get_or_default(imageView, 0);
        if (desc) {
            ImGui_ImplVulkan_RemoveTexture(desc);
            textureDescriptors_.remove(imageView);
        }

        textures_--;
    }

    std::optional<ImTextureID> BindTexture(TextureOpaqueHandle opaqueHandle) override
    {
        // The descriptor pool is shared with font texture uploads on the render thread
        std::lock_guard _(globalResourceLock_);
        auto imageView = static_cast<VkImageView>(opaqueHandle);
        auto desc = textureDescriptors_.get_or_default(imageView, 0);
        if (!desc) {
            desc = ImGui_ImplVulkan_AddTexture(imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (desc) {
                textureDescriptors_.set(imageView, desc);
            }
        }
        
        return (ImTextureID)desc;
    }

    bool IsInitialized() override
    {
        return initialized_;
    }

    glm::ivec2 GetViewportSize() override
    {
        return glm::ivec2(swapchain_.width_, swapchain_.height_);
    }

    BackendInfo GetBackendInfo() override
    {
        return BackendInfo{ .Renderer = "Vulkan", .SwapChainFormat = swapchain_.format_ };
    }

    bool RequestScreenshot(StringView path, bool withOverlay) override
    {
        return screenshotSupported_ && screenshots_.Request(path, withOverlay);
    }

    bool ScreenshotPending() override { return screenshots_.Pending(); }

private:
    struct SwapchainImageInfo
    {
        VkImage image{ VK_NULL_HANDLE };
        VkFramebuffer framebuffer{ VK_NULL_HANDLE };
        VkImageView view{ VK_NULL_HANDLE };
        VkFence fence{ VK_NULL_HANDLE };
        VkSemaphore uiDoneSemaphore{ VK_NULL_HANDLE };
        VkCommandBuffer commandBuffer{ VK_NULL_HANDLE };
    };

    struct SwapchainInfo
    {
        VkRenderPass renderPass_{ VK_NULL_HANDLE };
        VkCommandPool commandPool_{ VK_NULL_HANDLE };
        Array<SwapchainImageInfo> images_;
        uint32_t width_{ 0 };
        uint32_t height_{ 0 };
        int32_t format_{ 0 };
    };

    struct ViewportInfo
    {
        ImGuiViewportP Viewport;
        Array<ImDrawList*> ClonedDrawLists;
    };

    void vkCreateInstanceHooked(
        const VkInstanceCreateInfo* pCreateInfo,
        const VkAllocationCallbacks* pAllocator,
        VkInstance* pInstance,
        VkResult result)
    {
        IMGUI_DEBUG("vkCreateInstance -> %p, %d", *pInstance, result);
        if (pCreateInfo->pApplicationInfo != nullptr && pCreateInfo->pApplicationInfo->pApplicationName != nullptr) {
            IMGUI_DEBUG("App=%s", pCreateInfo->pApplicationInfo->pApplicationName);
        }

        for (uint32_t i = 0; i < pCreateInfo->enabledLayerCount; i++) {
            IMGUI_DEBUG("Layer=%s", pCreateInfo->ppEnabledLayerNames[i]);
        }

        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
            IMGUI_DEBUG("Extension=%s", pCreateInfo->ppEnabledExtensionNames[i]);
        }

        if (result != VK_SUCCESS) return;

        instance_ = *pInstance;

        if (!CreateDeviceHook_.IsWrapped()) {
            IMGUI_DEBUG("Hooking CreateDevice()");

            DetourTransactionBegin();
            DetourUpdateThread(GetCurrentThread());
            auto createDevice = vkGetInstanceProcAddr(instance_, "vkCreateDevice");
            auto destroyDevice = vkGetInstanceProcAddr(instance_, "vkDestroyDevice");
            CreateDeviceHook_.Wrap(createDevice);
            DestroyDeviceHook_.Wrap(destroyDevice);
            DetourTransactionCommit();
        }
    }

    VkResult CreateClipDevice(VkCreateDeviceHookType::BaseFuncType* next, VkPhysicalDevice physical,
        const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device)
    {
        auto result = next(physical, info, allocator, device);
        vkCreateDeviceHooked(physical, info, allocator, device, result);
        if (result == VK_SUCCESS && CmdDrawIndexedHook_.IsWrapped()) EnableClipPipelines(physical, *device);
        return result;
    }

    void vkCreateDeviceHooked(
        VkPhysicalDevice physicalDevice,
        const VkDeviceCreateInfo* pCreateInfo,
        const VkAllocationCallbacks* pAllocator,
        VkDevice* pDevice,
        VkResult result)
    {
        IMGUI_DEBUG("vkCreateDevice flags=%x -> %p, %d", pCreateInfo->flags, *pDevice, result);

        for (uint32_t i = 0; i < pCreateInfo->queueCreateInfoCount; i++) {
            auto const& queue = pCreateInfo->pQueueCreateInfos[i];
            IMGUI_DEBUG("Queue=%x, %d, %d", queue.flags, queue.queueFamilyIndex, queue.queueCount);
        }

        for (uint32_t i = 0; i < pCreateInfo->enabledLayerCount; i++) {
            IMGUI_DEBUG("Layer=%s", pCreateInfo->ppEnabledLayerNames[i]);
        }

        for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
            IMGUI_DEBUG("Extension=%s", pCreateInfo->ppEnabledExtensionNames[i]);
        }

        if (result != VK_SUCCESS) return;

        std::lock_guard _(globalResourceLock_);
        physicalDevice_ = physicalDevice;
        device_ = *pDevice;
        
        uint32_t numFamilies;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice_, &numFamilies, nullptr);
        Array<VkQueueFamilyProperties> families;
        families.resize(numFamilies);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice_, &numFamilies, families.data());

        uint32_t queueFamily{ 0 };
        VkQueue queue{ nullptr };
        for (auto const& family : families) {
            if (family.queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                vkGetDeviceQueue(device_, queueFamily, 0, &queue);
                queueFamily_ = queueFamily;
                renderQueue_ = queue;
                break;
            }

            queueFamily++;
        }

        IMGUI_DEBUG("Detected graphics queue family %d, %p", queueFamily, queue);

        auto createPipelineCache = (PFN_vkCreatePipelineCache*)vkGetDeviceProcAddr(*pDevice, "vkCreatePipelineCache");
        auto createSwapchainKHR = (PFN_vkCreatePipelineCache*)vkGetDeviceProcAddr(*pDevice, "vkCreateSwapchainKHR");
        auto destroySwapchainKHR = (PFN_vkCreatePipelineCache*)vkGetDeviceProcAddr(*pDevice, "vkDestroySwapchainKHR");
        auto queuePresentKHR = (PFN_vkQueuePresentKHR*)vkGetDeviceProcAddr(*pDevice, "vkQueuePresentKHR");

        if (!CreatePipelineCacheHook_.IsWrapped()) {
            IMGUI_DEBUG("Hooking CreatePipelineCache()");

            DetourTransactionBegin();
            DetourUpdateThread(GetCurrentThread());
            CreatePipelineCacheHook_.Wrap(createPipelineCache);
            CreateSwapchainKHRHook_.Wrap(createSwapchainKHR);
            DestroySwapchainKHRHook_.Wrap(destroySwapchainKHR);
            QueuePresentKHRHook_.Wrap(queuePresentKHR);
            DetourTransactionCommit();
        }
        EnableDrawObservation(*pDevice);
        vulkan_cloth_readback::Native native;
        auto copyCloth = GateKitSymbolAddress("VulkanCloth.CopyVertexBuffer");
        native.Allocate = reinterpret_cast<decltype(native.Allocate)>(GateKitSymbolAddress("VulkanCloth.CreateVertexBuffer"));
        native.Copy = reinterpret_cast<decltype(native.Copy)>(copyCloth);
        native.Release = reinterpret_cast<decltype(native.Release)>(GateKitSymbolAddress("VulkanCloth.RemoveVertexBuffer"));
        auto storeCloth = gExtender->GetConfig().DeveloperMode
            ? GateKitSymbolAddress("VulkanClothProbe.StoreDummyCloths") : nullptr;
        if ((native || (storeCloth && copyCloth)) && EnableCommandObservation(*pDevice)
            && clothQueue_.Install(*pDevice, storeCloth, copyCloth)) {
            vulkan_cloth_readback::instance.Install(native, physicalDevice_, device_, renderQueue_, queueFamily_);
        }
    }

    void EnableDrawObservation(VkDevice device)
    {
        if (CmdDrawIndexedHook_.IsWrapped()) return;
        auto draw = vkGetDeviceProcAddr(device, "vkCmdDrawIndexed");
        if (!draw || !drawTracker_.Install({
            GateKitSymbolAddress("VulkanConvexClip.Render"),
            GateKitSymbolAddress("VulkanConvexClip.Draw"),
            GateKitSymbolAddress("VulkanConvexClip.DrawInstanced"),
            GateKitSymbolAddress("AttachmentClip.RenderObjectSet")
        })) return;

        auto camera = clipCamera_.Install(GateKitSymbolAddress("VulkanConvexClip.BindConstantBuffer"));
        clipGraphicSettings_ = GateKitSymbolAddress("VulkanConvexClip.GraphicSettings");
        INFO("Vulkan attachment camera hook: %u", static_cast<unsigned>(camera));
        CmdDrawIndexedHook_.SetWrapper(&VulkanBackend::ClipIndexedDraw, this);
        dx11_draw_tracking::Transaction transaction;
        if (transaction) {
            CmdDrawIndexedHook_.Wrap(reinterpret_cast<void*>(draw));
            transaction.Commit();
        }
    }

    void DisableDrawObservation()
    {
        DisableClipPipelines();
        clothQueue_.Uninstall();
        if (BeginCommandBufferHook_.IsWrapped()) {
            dx11_draw_tracking::Transaction transaction;
            if (transaction) {
                BeginCommandBufferHook_.Unwrap();
                if (transaction.Commit()) BeginCommandBufferHook_.ClearHook();
            }
        }
        if (CmdDrawIndexedHook_.IsWrapped()) {
            dx11_draw_tracking::Transaction transaction;
            if (!transaction) return;
            CmdDrawIndexedHook_.Unwrap();
            if (!transaction.Commit()) return;
            CmdDrawIndexedHook_.ClearHook();
            INFO("Vulkan draw ownership: %llu matched draws, %llu shadow caster draws",
                matchedDraws_.exchange(0), shadowDraws_.exchange(0));
        }
        drawTracker_.Uninstall();
        clipCamera_.Uninstall();
    }

    void ClipIndexedDraw(VkCmdDrawIndexedHookType::BaseFuncType* next, VkCommandBuffer command,
        uint32_t indices, uint32_t instanceCount, uint32_t start, int32_t vertex, uint32_t firstInstance)
    {
        auto draw = [&] { next(command, indices, instanceCount, start, vertex, firstInstance); };
        if (auto owner = vulkan_draw_tracking::Tracker::Current(); owner && instanceCount == 1) {
            ClipOwnedIndexedDraw(command, *owner, attachment_clip::Find(*owner->Object), draw);
            return;
        }
        auto batch = vulkan_draw_tracking::Tracker::CurrentBatch();
        if (!clipPipelinesReady_ || !batch || firstInstance != 0 || instanceCount != batch->Members.Count) {
            draw();
            return;
        }
        // Model::Render already binds the batch's byte offset on instance
        // stream 4. Vulkan firstInstance offsets within that bound range.
        uint32_t firstUnmodified{};
        uint32_t masked{};
        for (uint32_t index = 0; index < instanceCount; ++index) {
            auto owner = batch->Owner(index);
            auto shape = attachment_clip::Find(*owner.Object);
            if (!shape || (!shape->Count && !shape->Surface)) continue;
            if (index > firstUnmodified)
                next(command, indices, index - firstUnmodified, start, vertex, firstUnmodified);
            if (ClipOwnedIndexedDraw(command, owner, shape, [&] { next(command, indices, 1, start, vertex, index); }))
                ++masked;
            firstUnmodified = index + 1;
        }
        if (firstUnmodified < instanceCount)
            next(command, indices, instanceCount - firstUnmodified, start, vertex, firstUnmodified);
        if (masked && !reportedSplitBatch_.exchange(true))
            INFO("Vulkan split a native indexed instance batch (%u members, %u masked)", instanceCount, masked);
    }

    template <class Function>
    bool ClipOwnedIndexedDraw(VkCommandBuffer command, vulkan_draw_tracking::DrawOwner const& source,
        std::optional<attachment_clip::Shape> const& shape, Function draw)
    {
        auto owner = &source;
        if (matchedDraws_.fetch_add(1, std::memory_order_relaxed) == 0)
            INFO("Vulkan first matched draw: pass %u, shader flag %#x, camera %u, pipeline hooks %u, render pass lifetime hook %u", owner->Pass,
                static_cast<unsigned>(owner->ShaderFlag), static_cast<unsigned>(clipCamera_.AtDraw(owner->CommandBuffer, command).has_value()),
                static_cast<unsigned>(clipPipelinesReady_.load()), static_cast<unsigned>(DestroyRenderPassHook_.IsWrapped()));
        if (owner->Pass == 2 && owner->ShaderFlag == 0x20
            && shadowDraws_.fetch_add(1, std::memory_order_relaxed) == 0)
            INFO("Vulkan first matched shadow caster draw: pass %u, shader flag %#x, camera %u", owner->Pass,
                static_cast<unsigned>(owner->ShaderFlag), static_cast<unsigned>(clipCamera_.AtDraw(owner->CommandBuffer, command).has_value()));
        if (clipPipelinesReady_) {
            clipPipelines_.ObserveDrawable(command);
            if (shape && (shape->Count > 0 || shape->Surface)) {
                auto shadow = owner->Pass == 2 && owner->ShaderFlag == 0x20;
                if (!reportedSelectedClip_.exchange(true))
                    INFO("Vulkan found first registered attachment in render scope: pass %u, shader flag %#x",
                        owner->Pass, static_cast<unsigned>(owner->ShaderFlag));
                auto& counts = attachment_clip::VulkanCounters;
                if (shadow) ++counts[4];
                auto sceneCamera = (owner->Pass == 1 && owner->ShaderFlag == 0x08)
                    || (owner->Pass == 2048 && owner->ShaderFlag == 0x10);
                auto debugBit = owner->Pass == 1 ? 1u : (owner->Pass == 2048 ? 2u : (shadow ? 4u : 8u));
                if ((diagnosticClipPasses_.fetch_or(debugBit, std::memory_order_relaxed) & debugBit) == 0)
                    INFO("Vulkan attachment selected pass: %u, shader flag %#x",
                        owner->Pass, static_cast<unsigned>(owner->ShaderFlag));
                auto camera = [&] {
                    auto value = clipCamera_.AtDraw(owner->CommandBuffer, command);
                    if (!value && (shadow || sceneCamera)) {
                        if (sceneCamera)
                            value = vulkan_clip_camera::Tracker::AtSceneContext(owner->Context, clipGraphicSettings_);
                        if (!value) value = vulkan_clip_camera::Tracker::AtContext(owner->Context);
                        if (value && !reportedContextCamera_.exchange(true))
                            INFO("Vulkan captured camera from selected render context");
                    }
                    return value;
                };
                if (auto outcome = clipPipelines_.Draw(command, *shape, camera, draw)) {
                    ++counts[owner->Instanced ? 1 : 0];
                    if (shadow) ++counts[2];
                    if (outcome->Fragmentless) ++counts[3];
                    if (outcome->Projected) {
                        ++counts[5];
                        if (shadow) ++counts[6];
                    }
                    auto& count = shadow ? clippedShadowDraws_ : clippedDraws_;
                    if (count.fetch_add(1, std::memory_order_relaxed) == 0)
                        INFO("Vulkan first clipped attachment draw: pass %u, shader flag %#x, projected %u, native camera %u, native world %u",
                            owner->Pass, static_cast<unsigned>(owner->ShaderFlag),
                            static_cast<unsigned>(outcome->Projected), static_cast<unsigned>(outcome->NativeCamera),
                            static_cast<unsigned>(outcome->NativeWorld));
                    return true;
                }
                return false;
            }
        }
        draw();
        return false;
    }

    void EnableClipPipelines(VkPhysicalDevice physical, VkDevice device)
    {
        auto function = [&](char const* name) { return reinterpret_cast<void*>(vkGetDeviceProcAddr(device, name)); };
        auto createShader = function("vkCreateShaderModule");
        auto destroyShader = function("vkDestroyShaderModule");
        auto createLayout = function("vkCreatePipelineLayout");
        auto destroyLayout = function("vkDestroyPipelineLayout");
        auto createGraphics = function("vkCreateGraphicsPipelines");
        auto destroyPipeline = function("vkDestroyPipeline");
        auto destroyRenderPass = function("vkDestroyRenderPass");
        auto bind = function("vkCmdBindPipeline");
        if (!createShader || !destroyShader || !createLayout || !destroyLayout || !createGraphics
            || !destroyPipeline || !destroyRenderPass || !bind || !EnableCommandObservation(device)
            || !clipPipelines_.Initialize(physical, device)) {
            INFO("Vulkan clip pipeline setup unavailable");
            return;
        }

        CreateShaderModuleHook_.SetPostHook(&VulkanBackend::CreatedClipShader, this);
        DestroyShaderModuleHook_.SetPreHook(&VulkanBackend::DestroyClipShader, this);
        CreatePipelineLayoutHook_.SetPostHook(&VulkanBackend::CreatedClipLayout, this);
        DestroyPipelineLayoutHook_.SetPreHook(&VulkanBackend::DestroyClipLayout, this);
        CreateGraphicsPipelinesHook_.SetPostHook(&VulkanBackend::CreatedClipPipelines, this);
        DestroyPipelineHook_.SetPreHook(&VulkanBackend::DestroyClipPipeline, this);
        DestroyRenderPassHook_.SetPreHook(&VulkanBackend::DestroyClipRenderPass, this);
        CmdBindPipelineHook_.SetPreHook(&VulkanBackend::BindClipPipeline, this);
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return;
        CreateShaderModuleHook_.Wrap(createShader);
        DestroyShaderModuleHook_.Wrap(destroyShader);
        CreatePipelineLayoutHook_.Wrap(createLayout);
        DestroyPipelineLayoutHook_.Wrap(destroyLayout);
        CreateGraphicsPipelinesHook_.Wrap(createGraphics);
        DestroyPipelineHook_.Wrap(destroyPipeline);
        DestroyRenderPassHook_.Wrap(destroyRenderPass);
        CmdBindPipelineHook_.Wrap(bind);
        clipPipelinesReady_ = transaction.Commit() && CreateShaderModuleHook_.IsWrapped()
            && DestroyShaderModuleHook_.IsWrapped() && CreatePipelineLayoutHook_.IsWrapped()
            && DestroyPipelineLayoutHook_.IsWrapped() && CreateGraphicsPipelinesHook_.IsWrapped()
            && DestroyPipelineHook_.IsWrapped() && DestroyRenderPassHook_.IsWrapped()
            && CmdBindPipelineHook_.IsWrapped() && BeginCommandBufferHook_.IsWrapped();
        INFO("Vulkan clip pipeline hooks installed: %u", static_cast<unsigned>(clipPipelinesReady_.load()));
    }

    void DisableClipPipelines()
    {
        clipPipelinesReady_ = false;
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return;
        CmdBindPipelineHook_.Unwrap();
        DestroyPipelineHook_.Unwrap();
        DestroyRenderPassHook_.Unwrap();
        CreateGraphicsPipelinesHook_.Unwrap();
        DestroyPipelineLayoutHook_.Unwrap();
        CreatePipelineLayoutHook_.Unwrap();
        DestroyShaderModuleHook_.Unwrap();
        CreateShaderModuleHook_.Unwrap();
        if (!transaction.Commit()) return;
        CmdBindPipelineHook_.ClearHook();
        DestroyPipelineHook_.ClearHook();
        DestroyRenderPassHook_.ClearHook();
        CreateGraphicsPipelinesHook_.ClearHook();
        DestroyPipelineLayoutHook_.ClearHook();
        CreatePipelineLayoutHook_.ClearHook();
        DestroyShaderModuleHook_.ClearHook();
        CreateShaderModuleHook_.ClearHook();
        clipPipelines_.Destroy();
    }

    void CreatedClipShader(VkDevice device, VkShaderModuleCreateInfo const* info,
        VkAllocationCallbacks const*, VkShaderModule* module, VkResult result)
    {
        if (clipPipelinesReady_ && device == device_ && result == VK_SUCCESS) clipPipelines_.RememberShader(*module, *info);
    }

    void DestroyClipShader(VkDevice device, VkShaderModule module, VkAllocationCallbacks const*)
    {
        if (clipPipelinesReady_ && device == device_) clipPipelines_.ForgetShader(module);
    }

    void CreatedClipLayout(VkDevice device, VkPipelineLayoutCreateInfo const* info,
        VkAllocationCallbacks const*, VkPipelineLayout* layout, VkResult result)
    {
        if (clipPipelinesReady_ && device == device_ && result == VK_SUCCESS) clipPipelines_.RememberLayout(*layout, *info);
    }

    void DestroyClipLayout(VkDevice device, VkPipelineLayout layout, VkAllocationCallbacks const*)
    {
        if (clipPipelinesReady_ && device == device_) clipPipelines_.ForgetLayout(layout);
    }

    void CreatedClipPipelines(VkDevice device, VkPipelineCache, uint32_t count,
        VkGraphicsPipelineCreateInfo const* info, VkAllocationCallbacks const*, VkPipeline* pipelines, VkResult)
    {
        if (!clipPipelinesReady_ || device != device_) return;
        for (uint32_t i = 0; i < count; ++i) clipPipelines_.RememberPipeline(pipelines[i], info[i]);
    }

    void DestroyClipPipeline(VkDevice device, VkPipeline pipeline, VkAllocationCallbacks const*)
    {
        if (clipPipelinesReady_ && device == device_) clipPipelines_.ForgetPipeline(pipeline);
    }

    void DestroyClipRenderPass(VkDevice device, VkRenderPass pass, VkAllocationCallbacks const*)
    {
        if (clipPipelinesReady_ && device == device_) clipPipelines_.ForgetRenderPass(pass);
    }

    void BindClipPipeline(VkCommandBuffer command, VkPipelineBindPoint point, VkPipeline pipeline)
    {
        if (clipPipelinesReady_) clipPipelines_.Bind(command, point, pipeline);
    }

    bool EnableCommandObservation(VkDevice device)
    {
        if (BeginCommandBufferHook_.IsWrapped()) return true;
        auto begin = reinterpret_cast<void*>(vkGetDeviceProcAddr(device, "vkBeginCommandBuffer"));
        if (!begin) return false;
        BeginCommandBufferHook_.SetPostHook(&VulkanBackend::BeginCommands, this);
        dx11_draw_tracking::Transaction transaction;
        if (!transaction) return false;
        BeginCommandBufferHook_.Wrap(begin);
        return transaction.Commit() && BeginCommandBufferHook_.IsWrapped();
    }

    void BeginCommands(VkCommandBuffer command, VkCommandBufferBeginInfo const*, VkResult result)
    {
        if (result != VK_SUCCESS) return;
        if (clipPipelinesReady_) clipPipelines_.Begin(command);
        clothQueue_.Begin(command);
    }

    void vkDestroyDeviceHooked(VkDevice device, const VkAllocationCallbacks* pAllocator)
    {
        if (device != device_) return;

        std::lock_guard _(globalResourceLock_);
        IMGUI_DEBUG("VK device destroyed");

        DisableDrawObservation();
        vulkan_rigid_readback::Reset();
        DestroyUI();
        releaseSwapChain(swapchain_);

        physicalDevice_ = VK_NULL_HANDLE;
        device_ = VK_NULL_HANDLE;
        queueFamily_ = 0;
        renderQueue_ = VK_NULL_HANDLE;

        if (descriptorPool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
            descriptorPool_ = VK_NULL_HANDLE;
            textureDescriptors_.clear();
        }
    }

    void vkCreatePipelineCacheHooked(
        VkDevice device,
        const VkPipelineCacheCreateInfo* pCreateInfo,
        const VkAllocationCallbacks* pAllocator,
        VkPipelineCache* pPipelineCache,
        VkResult result)
    {
        if (result != VK_SUCCESS) return;

        IMGUI_DEBUG("VK pipeline cache created: %p", *pPipelineCache);
        pipelineCache_ = *pPipelineCache;
    }

    VkResult CreateCaptureSwapchain(VkCreateSwapchainKHRHookType::BaseFuncType* next, VkDevice device,
        const VkSwapchainCreateInfoKHR* pCreateInfo, const VkAllocationCallbacks* pAllocator,
        VkSwapchainKHR* pSwapchain)
    {
        auto info = *pCreateInfo;
        if (device == device_ && physicalDevice_ && VulkanScreenshot::Supports(info.imageFormat)
            && !(info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) {
            VkSurfaceCapabilitiesKHR capabilities{};
            if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, info.surface, &capabilities) == VK_SUCCESS) {
                info.imageUsage |= capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            }
        }
        auto result = next(device, &info, pAllocator, pSwapchain);
        if (result != VK_SUCCESS) return result;

        std::lock_guard _(globalResourceLock_);
        IMGUI_DEBUG("VK swap chain created: %p", *pSwapchain);
        swapChain_ = *pSwapchain;
        collectSwapChainInfo(&info);
        screenshotSupported_ = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            && VulkanScreenshot::Supports(info.imageFormat);
        return result;
    }

    void vkDestroySwapchainKHRHooked(
        VkDevice device,
        VkSwapchainKHR swapchain,
        const VkAllocationCallbacks* pAllocator)
    {
        if (device != device_ || swapchain != swapChain_) return;

        std::lock_guard _(globalResourceLock_);
        IMGUI_DEBUG("VK swap chain destroyed");
        DestroyUI();
        releaseSwapChain(swapchain_);

        swapChain_ = VK_NULL_HANDLE;
        pipelineCache_ = VK_NULL_HANDLE;
    }

    void releaseSwapChain(SwapchainInfo& swapchain)
    {
        screenshotSupported_ = false;
        screenshots_.Drain();
        for (auto& image : swapchain.images_) {
            vkFreeCommandBuffers(device_, swapchain.commandPool_, 1, &image.commandBuffer);
            vkDestroySemaphore(device_, image.uiDoneSemaphore, nullptr);
            vkDestroyFence(device_, image.fence, nullptr);
            vkDestroyFramebuffer(device_, image.framebuffer, nullptr);
            vkDestroyImageView(device_, image.view, nullptr);
        }

        swapchain.images_.clear();

        if (swapchain.renderPass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, swapchain.renderPass_, nullptr);
            swapchain.renderPass_ = VK_NULL_HANDLE;
        }

        if (swapchain.commandPool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, swapchain.commandPool_, nullptr);
            swapchain.commandPool_ = VK_NULL_HANDLE;
        }
    }

    void collectSwapChainInfo(const VkSwapchainCreateInfoKHR* pCreateInfo)
    {
        SwapchainInfo& swapInfo = swapchain_;

        swapInfo.width_ = pCreateInfo->imageExtent.width;
        swapInfo.height_ = pCreateInfo->imageExtent.height;
        swapInfo.format_ = (int32_t)pCreateInfo->imageFormat;
        IMGUI_DEBUG("Swap chain size: %d x %d", swapInfo.width_, swapInfo.height_);

        {
            VkAttachmentDescription attDesc = {
                0,
                pCreateInfo->imageFormat,
                VK_SAMPLE_COUNT_1_BIT,
                VK_ATTACHMENT_LOAD_OP_LOAD,
                VK_ATTACHMENT_STORE_OP_STORE,
                VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                VK_ATTACHMENT_STORE_OP_DONT_CARE,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            };

            VkAttachmentReference attRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };

            VkSubpassDescription sub = {
                0,    VK_PIPELINE_BIND_POINT_GRAPHICS,
                0,    NULL,       // inputs
                1,    &attRef,    // color
                NULL,             // resolve
                NULL,             // depth-stencil
                0,    NULL,       // preserve
            };

            VkRenderPassCreateInfo rpinfo = {
                VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
                NULL,
                0,
                1,
                &attDesc,
                1,
                &sub,
                0,
                NULL,    // dependencies
            };

            VK_CHECK(vkCreateRenderPass(device_, &rpinfo, NULL, &swapInfo.renderPass_));
        }

        {
            VkCommandPoolCreateInfo createInfo = {
                VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                NULL,
                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                queueFamily_
            };
            VK_CHECK(vkCreateCommandPool(device_, &createInfo, nullptr, &swapchain_.commandPool_));
        }

        // serialise out the swap chain images
        {
            uint32_t numSwapImages{ 0 };
            VK_CHECK(vkGetSwapchainImagesKHR(device_, swapChain_, &numSwapImages, NULL));

            swapInfo.images_.resize(numSwapImages);

            Array<VkImage> images;
            images.resize(numSwapImages);

            // go through our own function so we assign these images IDs
            VK_CHECK(vkGetSwapchainImagesKHR(device_, swapChain_, &numSwapImages, images.data()));

            for (uint32_t i = 0; i < numSwapImages; i++)
            {
                auto& imInfo = swapInfo.images_[i];

                // memory doesn't exist for genuine WSI created images
                imInfo.image = images[i];

                VkImageSubresourceRange range;
                range.baseMipLevel = range.baseArrayLayer = 0;
                range.levelCount = 1;
                range.layerCount = pCreateInfo->imageArrayLayers;
                range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;

                {
                    VkCommandBufferAllocateInfo allocInfo = {
                        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                        NULL,
                        swapchain_.commandPool_,
                        VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                        1
                    };
                    VK_CHECK(vkAllocateCommandBuffers(device_, &allocInfo, &imInfo.commandBuffer));
                }

                {
                    VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL,
                                                    VK_FENCE_CREATE_SIGNALED_BIT };

                    VK_CHECK(vkCreateFence(device_, &fenceInfo, NULL, &imInfo.fence));
                }

                {
                    VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };

                    VK_CHECK(vkCreateSemaphore(device_, &semInfo, NULL, &imInfo.uiDoneSemaphore));
                }

                {
                    VkImageViewCreateInfo info = {
                        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                        NULL,
                        0,
                        images[i],
                        VK_IMAGE_VIEW_TYPE_2D,
                        pCreateInfo->imageFormat,
                        {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                            VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY},
                        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
                    };

                    VK_CHECK(vkCreateImageView(device_, &info, NULL, &imInfo.view));

                    VkFramebufferCreateInfo fbinfo = {
                        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
                        NULL,
                        0,
                        swapchain_.renderPass_,
                        1,
                        &imInfo.view,
                        (uint32_t)pCreateInfo->imageExtent.width,
                        (uint32_t)pCreateInfo->imageExtent.height,
                        1,
                    };

                    VK_CHECK(vkCreateFramebuffer(device_, &fbinfo, NULL, &imInfo.framebuffer));
                }
            }
        }
    }

    void recordOverlay(SwapchainImageInfo& image)
    {
        VkImageMemoryBarrier bbBarrier = {
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            NULL,
            0,
            0,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            queueFamily_,
            queueFamily_,
            image.image,
            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
        };

        bbBarrier.srcAccessMask = VK_ACCESS_ALL_READ_BITS;
        bbBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        vkCmdPipelineBarrier(image.commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
            NULL,
            0, NULL,
            1, &bbBarrier);

        {
            VkClearValue clearval = {};
            VkRenderPassBeginInfo rpbegin = {
                VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
                NULL,
                swapchain_.renderPass_,
                image.framebuffer,
                {{
                     0,
                     0,
                 },
                 {swapchain_.width_, swapchain_.height_}},
                1,
                &clearval,
            };
            vkCmdBeginRenderPass(image.commandBuffer, &rpbegin, VK_SUBPASS_CONTENTS_INLINE);
        }

        mirroredTextures_.BeginRender();
        ImGui_ImplVulkan_RenderDrawData(&viewports_[drawViewport_].Viewport.DrawDataP, image.commandBuffer);

        vkCmdEndRenderPass(image.commandBuffer);

        std::swap(bbBarrier.srcQueueFamilyIndex, bbBarrier.dstQueueFamilyIndex);
        std::swap(bbBarrier.oldLayout, bbBarrier.newLayout);
        bbBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bbBarrier.dstAccessMask = VK_ACCESS_ALL_READ_BITS;

        vkCmdPipelineBarrier(image.commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
            NULL,
            0, NULL,
            1, &bbBarrier);

    }

    std::optional<VkSemaphore> submitPresentWork(VkPresentInfoKHR const& present, bool overlay, bool capture)
    {
        if (overlay) overlay = viewports_[drawViewport_].Viewport.DrawDataP.Valid;
        if (!overlay && !capture) return {};
        auto index = present.pImageIndices[0];
        if (index >= swapchain_.images_.size()) return {};
        auto& image = swapchain_.images_[index];
        if (vkWaitForFences(device_, 1, &image.fence, VK_TRUE, 50000000) != VK_SUCCESS) return {};
        screenshots_.Poll();
        if (vkResetCommandBuffer(image.commandBuffer, 0) != VK_SUCCESS) return {};
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(image.commandBuffer, &begin) != VK_SUCCESS) return {};

        auto record = [&](bool afterOverlay) {
            return capture && screenshots_.Record(physicalDevice_, device_, image.commandBuffer, image.fence,
                image.image, {swapchain_.width_, swapchain_.height_}, static_cast<VkFormat>(swapchain_.format_),
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, afterOverlay);
        };
        auto captured = record(false);
        if (overlay) recordOverlay(image);
        if (!captured) captured = record(true);
        auto result = vkEndCommandBuffer(image.commandBuffer);
        if (result == VK_SUCCESS && (overlay || captured)) {
            std::vector<VkPipelineStageFlags> stages(present.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.pWaitDstStageMask = stages.data();
            submit.pWaitSemaphores = present.pWaitSemaphores;
            submit.waitSemaphoreCount = present.waitSemaphoreCount;
            submit.pSignalSemaphores = &image.uiDoneSemaphore;
            submit.signalSemaphoreCount = 1;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &image.commandBuffer;
            result = vkResetFences(device_, 1, &image.fence);
            if (result == VK_SUCCESS) result = vkQueueSubmit(renderQueue_, 1, &submit, image.fence);
            if (captured) screenshots_.Submitted(result);
            if (result == VK_SUCCESS) return image.uiDoneSemaphore;
        } else if (captured) {
            screenshots_.Submitted(result);
        }
        if (result != VK_SUCCESS) ERR("Vulkan present work failed: %d", result);
        return {};
    }

    VkResult PresentFrame(VkQueuePresentKHRHookType::BaseFuncType* next,
        VkQueue queue, const VkPresentInfoKHR* pPresentInfo)
    {
        if (pPresentInfo->swapchainCount != 1
            || pPresentInfo->pSwapchains[0] != swapChain_) {
            IMGUI_FRAME_DEBUG("vkQueuePresentKHR: Bad swapchain (%d: %p vs. %p)",
                pPresentInfo->swapchainCount, 
                pPresentInfo->swapchainCount ? pPresentInfo->pSwapchains[0] : nullptr,
                swapChain_);
            frameNo_++;
            return next(queue, pPresentInfo);
        }

        std::lock_guard _(globalResourceLock_);
        screenshots_.Poll();
        clothQueue_.Present(renderQueue_);
        if (queue == renderQueue_) {
            vulkan_rigid_readback::Present(physicalDevice_, device_, queue, queueFamily_);
        }
        if (!initialized_) {
            IMGUI_DEBUG("vkQueuePresentKHR: Render backend initialized yet");
            frameNo_ = 0;

            if (!uiFrameworkStarted_) {
                ui_.OnRenderBackendInitialized();
                uiFrameworkStarted_ = true;
                IMGUI_DEBUG("vkQueuePresentKHR: uiFrameworkStarted_ = true");

                for (auto i = 0; i < viewports_.size(); i++) {
                    viewports_[i].Viewport = *GImGui->Viewports[0];
                }
            
                GImGui->Viewports[0] = &viewports_[0].Viewport;
            } else {
                ui_.OnRenderBackendInitialized();
                InitializeUI();
            }
        }

        frameNo_++;
        auto overlay = initialized_ && drawViewport_ != -1;
        auto capture = queue == renderQueue_ && screenshotSupported_ && screenshots_.Pending();
        auto wait = submitPresentWork(*pPresentInfo, overlay, capture);
        if (!wait) return next(queue, pPresentInfo);
        auto present = *pPresentInfo;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &*wait;
        return next(queue, &present);
    }

    IMGUIManager& ui_;
    VulkanScreenshot screenshots_;
    std::atomic_bool screenshotSupported_{};
    VkInstance instance_{ VK_NULL_HANDLE };
    VkPhysicalDevice physicalDevice_{ VK_NULL_HANDLE };
    VkDevice device_{ VK_NULL_HANDLE };
    uint32_t queueFamily_{ 0 };
    VkQueue renderQueue_{ VK_NULL_HANDLE };
    VkSwapchainKHR swapChain_{ VK_NULL_HANDLE };
    VkPipelineCache pipelineCache_{ VK_NULL_HANDLE };
    VkDescriptorPool descriptorPool_{ VK_NULL_HANDLE };
    std::array<ViewportInfo, 3> viewports_;
    int32_t drawViewport_{ -1 };
    int32_t curViewport_{ 0 };
    TextureMirrorSet mirroredTextures_;
    int32_t frameNo_{ 0 };
    bool textureLimitWarningShown_{ false };

    bool initialized_{ false };
    bool uiFrameworkStarted_{ false };
    std::mutex globalResourceLock_;

    HashMap<VkImageView, VkDescriptorSet> textureDescriptors_;

    VkCreateInstanceHookType CreateInstanceHook_;
    VkCreateDeviceHookType CreateDeviceHook_;
    VkDestroyDeviceHookType DestroyDeviceHook_;
    VkCreatePipelineCacheHookType CreatePipelineCacheHook_;
    VkCreateSwapchainKHRHookType CreateSwapchainKHRHook_;
    VkDestroySwapchainKHRHookType DestroySwapchainKHRHook_;
    VkQueuePresentKHRHookType QueuePresentKHRHook_;
    VkCmdDrawIndexedHookType CmdDrawIndexedHook_;
    VkCreateShaderModuleHookType CreateShaderModuleHook_;
    VkDestroyShaderModuleHookType DestroyShaderModuleHook_;
    VkCreatePipelineLayoutHookType CreatePipelineLayoutHook_;
    VkDestroyPipelineLayoutHookType DestroyPipelineLayoutHook_;
    VkCreateGraphicsPipelinesHookType CreateGraphicsPipelinesHook_;
    VkDestroyPipelineHookType DestroyPipelineHook_;
    VkDestroyRenderPassHookType DestroyRenderPassHook_;
    VkCmdBindPipelineHookType CmdBindPipelineHook_;
    VkBeginCommandBufferHookType BeginCommandBufferHook_;
    vulkan_cloth_queue::Observation clothQueue_;
    vulkan_clip_pipeline::Stage clipPipelines_;
    std::atomic_bool clipPipelinesReady_{};
    std::atomic_bool reportedSplitBatch_{};
    std::atomic_uint diagnosticClipPasses_{};
    vulkan_draw_tracking::Tracker drawTracker_;
    vulkan_clip_camera::Tracker clipCamera_;
    void const* clipGraphicSettings_{};
    std::atomic<unsigned long long> matchedDraws_{};
    std::atomic<unsigned long long> shadowDraws_{};
    std::atomic<unsigned long long> clippedDraws_{};
    std::atomic<unsigned long long> clippedShadowDraws_{};
    std::atomic_bool reportedSelectedClip_{};
    std::atomic_bool reportedContextCamera_{};

    SwapchainInfo swapchain_;
    uint32_t textures_{ 0 };
};

END_NS()
