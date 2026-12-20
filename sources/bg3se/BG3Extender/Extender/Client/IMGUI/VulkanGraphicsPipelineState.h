#pragma once

namespace bg3se::vulkan_clip_pipeline
{
// Owns the core Vulkan creation state after vkCreateGraphicsPipelines returns.
// A retained render pass handle is invalidated at vkDestroyRenderPass.
struct GraphicsPipelineState
{
    struct ShaderStage
    {
        std::string Entry;
        VkSpecializationInfo Specialization{};
        std::vector<VkSpecializationMapEntry> Map;
        std::vector<uint8_t> Data;
    };

    static std::unique_ptr<GraphicsPipelineState> Copy(VkGraphicsPipelineCreateInfo const& source,
        VkStructureType& unsupported)
    {
        if (!source.renderPass || source.stageCount > 2 || source.stageCount == 0) return {};
        for (uint32_t i = 0; i < source.stageCount; ++i) {
            if (source.pStages[i].pNext || !source.pStages[i].pName) return {};
        }

        auto result = std::make_unique<GraphicsPipelineState>();
        auto& state = *result;
        state.Info = source;
        state.Info.pNext = nullptr;
        state.Info.pStages = state.Stages.data();
        std::copy_n(source.pStages, source.stageCount, state.Stages.begin());
        for (uint32_t i = 0; i < source.stageCount; ++i) {
            auto& shader = state.Shaders[i];
            auto& stage = state.Stages[i];
            shader.Entry = stage.pName;
            stage.pName = shader.Entry.c_str();
            if (auto specialization = stage.pSpecializationInfo) {
                shader.Specialization = *specialization;
                shader.Specialization.pMapEntries = CopyArray(shader.Map,
                    specialization->pMapEntries, specialization->mapEntryCount);
                shader.Specialization.pData = CopyArray(shader.Data,
                    static_cast<uint8_t const*>(specialization->pData), specialization->dataSize);
                stage.pSpecializationInfo = &shader.Specialization;
            }
        }

        state.Info.pVertexInputState = CopyState(state.VertexInput, source.pVertexInputState);
        state.VertexInput.pVertexBindingDescriptions = CopyArray(state.Bindings,
            state.VertexInput.pVertexBindingDescriptions, state.VertexInput.vertexBindingDescriptionCount);
        state.VertexInput.pVertexAttributeDescriptions = CopyArray(state.Attributes,
            state.VertexInput.pVertexAttributeDescriptions, state.VertexInput.vertexAttributeDescriptionCount);
        state.Info.pInputAssemblyState = CopyState(state.InputAssembly, source.pInputAssemblyState);
        state.Info.pTessellationState = CopyState(state.Tessellation, source.pTessellationState);
        state.Info.pViewportState = CopyState(state.Viewport, source.pViewportState);
        state.Info.pDynamicState = CopyState(state.Dynamic, source.pDynamicState);
        state.Dynamic.pDynamicStates = CopyArray(state.DynamicStates,
            state.Dynamic.pDynamicStates, state.Dynamic.dynamicStateCount);
        auto dynamic = [&](VkDynamicState value) {
            return std::find(state.DynamicStates.begin(), state.DynamicStates.end(), value) != state.DynamicStates.end();
        };
        state.Viewport.pViewports = dynamic(VK_DYNAMIC_STATE_VIEWPORT) || dynamic(VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT)
            ? nullptr : CopyArray(state.Viewports, state.Viewport.pViewports, state.Viewport.viewportCount);
        state.Viewport.pScissors = dynamic(VK_DYNAMIC_STATE_SCISSOR) || dynamic(VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT)
            ? nullptr : CopyArray(state.Scissors, state.Viewport.pScissors, state.Viewport.scissorCount);
        state.Info.pRasterizationState = CopyState(state.Rasterization, source.pRasterizationState);
        state.Info.pMultisampleState = CopyState(state.Multisample, source.pMultisampleState);
        auto sampleMaskWords = (static_cast<uint32_t>(state.Multisample.rasterizationSamples) + 31) / 32;
        state.Multisample.pSampleMask = CopyArray(state.SampleMasks, state.Multisample.pSampleMask, sampleMaskWords);
        state.Info.pDepthStencilState = CopyState(state.DepthStencil, source.pDepthStencilState);
        state.Info.pColorBlendState = CopyState(state.ColorBlend, source.pColorBlendState);
        state.ColorBlend.pAttachments = CopyArray(state.Attachments,
            state.ColorBlend.pAttachments, state.ColorBlend.attachmentCount);
        for (auto chain : {
            &state.VertexInput.pNext, &state.InputAssembly.pNext, &state.Tessellation.pNext,
            &state.Viewport.pNext, &state.Rasterization.pNext, &state.Multisample.pNext,
            &state.DepthStencil.pNext, &state.ColorBlend.pNext, &state.Dynamic.pNext
        }) {
            if (!state.CopyExtensions(*chain, unsupported)) return {};
        }
        return result;
    }

    VkGraphicsPipelineCreateInfo Info{};
    std::array<VkPipelineShaderStageCreateInfo, 2> Stages{};

private:
    static size_t ScalarExtensionSize(VkStructureType type)
    {
        switch (type) {
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT:
            return sizeof(VkPipelineRasterizationDepthClipStateCreateInfoEXT);
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT:
            return sizeof(VkPipelineRasterizationConservativeStateCreateInfoEXT);
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_LINE_STATE_CREATE_INFO_KHR:
            return sizeof(VkPipelineRasterizationLineStateCreateInfoKHR);
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT:
            return sizeof(VkPipelineRasterizationProvokingVertexStateCreateInfoEXT);
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_STREAM_CREATE_INFO_EXT:
            return sizeof(VkPipelineRasterizationStateStreamCreateInfoEXT);
        case VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_RASTERIZATION_ORDER_AMD:
            return sizeof(VkPipelineRasterizationStateRasterizationOrderAMD);
        case VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT:
            return sizeof(VkPipelineViewportDepthClipControlCreateInfoEXT);
        case VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_DOMAIN_ORIGIN_STATE_CREATE_INFO:
            return sizeof(VkPipelineTessellationDomainOriginStateCreateInfo);
        case VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_ADVANCED_STATE_CREATE_INFO_EXT:
            return sizeof(VkPipelineColorBlendAdvancedStateCreateInfoEXT);
        default:
            return 0;
        }
    }

    bool CopyExtensions(void const*& head, VkStructureType& unsupported)
    {
        VkBaseOutStructure* previous{};
        for (auto original = static_cast<VkBaseInStructure const*>(head); original; original = original->pNext) {
            auto size = ScalarExtensionSize(original->sType);
            if (!size) {
                unsupported = original->sType;
                return false;
            }
            auto data = std::make_unique<std::byte[]>(size);
            std::memcpy(data.get(), original, size);
            auto copy = reinterpret_cast<VkBaseOutStructure*>(data.get());
            copy->pNext = nullptr;
            if (previous) previous->pNext = copy;
            else head = copy;
            previous = copy;
            Extensions.push_back(std::move(data));
        }
        return true;
    }

    template <class T>
    static T const* CopyState(T& destination, T const* source)
    {
        if (!source) return nullptr;
        destination = *source;
        return &destination;
    }

    template <class T>
    static T const* CopyArray(std::vector<T>& destination, T const* source, size_t size)
    {
        if (!source || !size) return nullptr;
        destination.assign(source, source + size);
        return destination.data();
    }

    std::array<ShaderStage, 2> Shaders;
    VkPipelineVertexInputStateCreateInfo VertexInput{};
    VkPipelineInputAssemblyStateCreateInfo InputAssembly{};
    VkPipelineTessellationStateCreateInfo Tessellation{};
    VkPipelineViewportStateCreateInfo Viewport{};
    VkPipelineRasterizationStateCreateInfo Rasterization{};
    VkPipelineMultisampleStateCreateInfo Multisample{};
    VkPipelineDepthStencilStateCreateInfo DepthStencil{};
    VkPipelineColorBlendStateCreateInfo ColorBlend{};
    VkPipelineDynamicStateCreateInfo Dynamic{};
    std::vector<VkVertexInputBindingDescription> Bindings;
    std::vector<VkVertexInputAttributeDescription> Attributes;
    std::vector<VkViewport> Viewports;
    std::vector<VkRect2D> Scissors;
    std::vector<VkSampleMask> SampleMasks;
    std::vector<VkPipelineColorBlendAttachmentState> Attachments;
    std::vector<VkDynamicState> DynamicStates;
    std::vector<std::unique_ptr<std::byte[]>> Extensions;
};
}
