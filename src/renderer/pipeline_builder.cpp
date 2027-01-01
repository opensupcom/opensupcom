#include "renderer/pipeline_builder.hpp"
#include "renderer/pipeline_validation.hpp"
#include "renderer/shadow_projection.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <iterator>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace osc::renderer {

namespace {

/// Only the passes with more than one sample.
std::unordered_map<VkRenderPass, VkSampleCountFlagBits>& sampled_passes() {
    static std::unordered_map<VkRenderPass, VkSampleCountFlagBits> many_sampled;
    return many_sampled;
}

} // namespace

void set_pass_samples(VkRenderPass pass, VkSampleCountFlagBits samples) {
    if (samples == VK_SAMPLE_COUNT_1_BIT) sampled_passes().erase(pass);
    else sampled_passes()[pass] = samples;
}

VkPipelineRasterizationStateCreateInfo PipelineBuilder::rasterization_state() const {
    VkPipelineRasterizationStateCreateInfo state{};
    state.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    state.polygonMode = VK_POLYGON_MODE_FILL;
    state.lineWidth = 1.0f;
    state.cullMode = cull_mode_;
    state.frontFace = front_face_;
    if (depth_bias_) {
        state.depthBiasEnable = VK_TRUE;
        state.depthBiasConstantFactor = depth_bias_constant_;
        state.depthBiasSlopeFactor = depth_bias_slope_;
    }
    return state;
}

PipelineBuilder shadow_caster_pipeline() {
    // Without a depth bias, as in the original (gpggal.dll 0x100286ff). ren_ShadowBias is
    // something else: the shader adds it when it reads the shadows.
    return PipelineBuilder().set_depth_test(true, true)
        .set_cull_mode(VK_CULL_MODE_BACK_BIT, SHADOW_FRONT_FACE);
}

PipelineBuilder& PipelineBuilder::set_shaders(VkShaderModule vert,
                                              VkShaderModule frag) {
    vert_ = vert;
    frag_ = frag;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_fragment_constant(uint32_t value) {
    fragment_constant_ = value;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_vertex_input(
    const VkVertexInputBindingDescription* bindings, uint32_t binding_count,
    const VkVertexInputAttributeDescription* attrs, uint32_t attr_count) {
    bindings_ = bindings;
    binding_count_ = binding_count;
    attrs_ = attrs;
    attr_count_ = attr_count;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_topology(VkPrimitiveTopology topo) {
    topology_ = topo;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_cull_mode(VkCullModeFlags cull,
                                                VkFrontFace front) {
    cull_mode_ = cull;
    front_face_ = front;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_depth_test(bool test, bool write) {
    depth_test_ = test;
    depth_write_ = write;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_depth_compare(VkCompareOp compare) {
    depth_compare_ = compare;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_stencil_test(VkCompareOp compare_op,
                                                    VkStencilOp pass_op,
                                                    uint32_t reference) {
    return set_stencil_ops(compare_op, VK_STENCIL_OP_KEEP,
                           VK_STENCIL_OP_KEEP, pass_op, reference);
}

PipelineBuilder& PipelineBuilder::set_stencil_ops(
    VkCompareOp compare_op, VkStencilOp fail_op,
    VkStencilOp depth_fail_op, VkStencilOp pass_op, uint32_t reference,
    uint32_t compare_mask, uint32_t write_mask) {
    stencil_test_ = true;
    stencil_compare_ = compare_op;
    stencil_fail_op_ = fail_op;
    stencil_depth_fail_op_ = depth_fail_op;
    stencil_pass_op_ = pass_op;
    stencil_reference_ = reference;
    stencil_compare_mask_ = compare_mask;
    stencil_write_mask_ = write_mask;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_back_depth_fail(VkStencilOp op) {
    stencil_back_depth_fail_op_ = op;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_blend(bool enable) {
    blend_ = enable;
    explicit_blend_factors_ = false;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_alpha_blend_factors(
    VkBlendFactor src, VkBlendFactor dst) {
    src_alpha_blend_factor_ = src;
    dst_alpha_blend_factor_ = dst;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_blend_additive(bool enable) {
    blend_ = enable;
    additive_ = enable;
    explicit_blend_factors_ = false;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_depth_bias(float constant_factor,
                                                  float slope_factor) {
    depth_bias_ = true;
    depth_bias_constant_ = constant_factor;
    depth_bias_slope_ = slope_factor;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_push_constant(
    uint32_t size, VkShaderStageFlags stages) {
    push_constant_size_ = size;
    push_constant_stages_ = stages;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_descriptor_set_layout(
    VkDescriptorSetLayout layout) {
    ds_layouts_.clear();
    ds_layouts_.push_back(layout);
    return *this;
}

PipelineBuilder& PipelineBuilder::add_descriptor_set_layout(
    VkDescriptorSetLayout layout) {
    ds_layouts_.push_back(layout);
    return *this;
}

PipelineBuilder& PipelineBuilder::set_no_color_attachment() {
    no_color_ = true;
    return *this;
}

PipelineBuilder& PipelineBuilder::set_color_write_mask(
    VkColorComponentFlags mask) {
    color_write_mask_ = mask;
    return *this;
}

VkPipeline PipelineBuilder::build(VkDevice device, VkRenderPass render_pass,
                                  VkPipelineLayout* out_layout) {
    VkPipelineLayoutCreateInfo layout_ci{};
    layout_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;

    if (!ds_layouts_.empty()) {
        layout_ci.setLayoutCount = static_cast<uint32_t>(ds_layouts_.size());
        layout_ci.pSetLayouts = ds_layouts_.data();
    }

    VkPushConstantRange push_range{};
    if (push_constant_size_ > 0) {
        push_range.stageFlags = push_constant_stages_;
        push_range.offset = 0;
        push_range.size = push_constant_size_;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &push_range;
    }

    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (checked_pipeline_layout(device, &layout_ci, nullptr, &layout) !=
        VK_SUCCESS) {
        spdlog::error("Failed to create pipeline layout");
        return VK_NULL_HANDLE;
    }

    VkPipeline pipeline = build_variant(device, render_pass, layout);
    if (pipeline == VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, layout, nullptr);
        return VK_NULL_HANDLE;
    }

    *out_layout = layout;
    return pipeline;
}

PipelineBuilder mesh_pass_pipeline(const blueprints::TechniquePass& pass) {
    using blueprints::PassBlend;
    using blueprints::PassDepth;
    PipelineBuilder builder;
    // The original has no separate blending for alpha (gpggal.dll 0x1002891e), so a pass that
    // writes alpha blends the glow in the same way.
    switch (pass.blend) {
    case PassBlend::Off: break;
    case PassBlend::Over:
        builder.set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                                  VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        break;
    case PassBlend::Add:
        builder.set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                                  VK_BLEND_FACTOR_ONE);
        break;
    case PassBlend::Premul:
        builder.set_blend_factors(VK_BLEND_FACTOR_ONE,
                                  VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        break;
    }
    // ColorWrite has D3D9's bit order, which is also Vulkan's.
    static_assert(static_cast<int>(blueprints::WRITE_R) ==
                      VK_COLOR_COMPONENT_R_BIT &&
                  static_cast<int>(blueprints::WRITE_A) ==
                      VK_COLOR_COMPONENT_A_BIT);
    builder.set_color_write_mask(pass.color_write);

    const bool less = pass.depth == PassDepth::ZLess ||
                      pass.depth == PassDepth::ZLessTest;
    builder.set_depth_test(pass.depth != PassDepth::ZOff,
                           pass.depth == PassDepth::ZOn ||
                               pass.depth == PassDepth::ZLess);
    builder.set_depth_compare(less ? VK_COMPARE_OP_LESS
                                   : VK_COMPARE_OP_LESS_OR_EQUAL);

    // One rule for every mesh: Cull_CW removes the triangles that face away. The unit meshes
    // and the shield sphere are wound the same way.
    builder.set_cull_mode(pass.cull == blueprints::PassCull::Cw
                              ? VK_CULL_MODE_BACK_BIT
                              : VK_CULL_MODE_NONE,
                          VK_FRONT_FACE_COUNTER_CLOCKWISE);
    // D3DRS_DEPTHBIAS counts in depth, Vulkan in steps of a 32-bit float depth buffer at the
    // primitive's own depth, at most 2^-24 each.
    if (pass.depth_bias != 0.0f)
        builder.set_depth_bias(pass.depth_bias * 16777216.0f, 0.0f);
    return builder;
}

PipelineBuilder particle_fx_pipeline(ParticleFx family, uint32_t mode) {
    // How each kind of effect is blended (AlphaState in particle.fx). The same for all four
    // channels, see mesh_pass_pipeline().
    struct State { VkBlendFactor source, destination; };
    constexpr State states[] = {
        {VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
        {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        {VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
         VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR},
        {VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE},
        {VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
        {VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA},
    };
    // The last one, _REFRACT, is a technique of TRamp alone.
    if (mode >= std::size(states) - (family == ParticleFx::Ramp ? 0 : 1))
        throw std::invalid_argument("no particle.fx blend state for this mode");
    State state = states[mode];
    // The one factor on which the families disagree: TBeam_*_ADD is One/One.
    const bool beam = family == ParticleFx::Beam;
    if (beam && mode == 3) state.source = VK_BLEND_FACTOR_ONE;

    // Destination alpha carries bloom. TRamp and TPolyTrail never write it, TLight always does,
    // TBeam does except in its two modulating techniques.
    const bool writes_alpha = family == ParticleFx::Light ||
                              (beam && mode != 1 && mode != 2);
    VkColorComponentFlags mask = VK_COLOR_COMPONENT_R_BIT |
                                 VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT;
    if (writes_alpha) mask |= VK_COLOR_COMPONENT_A_BIT;

    // Depth_Enable_Less_Write_None; TLight uses Depth_Disable_Write_None.
    return PipelineBuilder()
        .set_depth_test(family != ParticleFx::Light, false)
        .set_depth_compare(VK_COMPARE_OP_LESS)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_blend_factors(state.source, state.destination)
        .set_color_write_mask(mask);
}

VkPipelineColorBlendAttachmentState
PipelineBuilder::color_blend_attachment() const {
    VkPipelineColorBlendAttachmentState state{};
    state.colorWriteMask = color_write_mask_;
    if (blend_) {
        state.blendEnable = VK_TRUE;
        state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstColorBlendFactor = additive_ ? VK_BLEND_FACTOR_ONE
                                              : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.colorBlendOp = VK_BLEND_OP_ADD;
        state.srcAlphaBlendFactor = additive_ ? VK_BLEND_FACTOR_ONE
                                              : src_alpha_blend_factor_;
        state.dstAlphaBlendFactor = additive_ ? VK_BLEND_FACTOR_ONE
                                              : dst_alpha_blend_factor_;
        state.alphaBlendOp = VK_BLEND_OP_ADD;
        if (explicit_blend_factors_) {
            state.srcColorBlendFactor = state.srcAlphaBlendFactor = src_blend_factor_;
            state.dstColorBlendFactor = state.dstAlphaBlendFactor = dst_blend_factor_;
        }
    }
    return state;
}

PipelineBuilder& PipelineBuilder::set_blend_factors(VkBlendFactor src,
                                                    VkBlendFactor dst) {
    blend_ = true;
    explicit_blend_factors_ = true;
    src_blend_factor_ = src;
    dst_blend_factor_ = dst;
    return *this;
}

VkPipeline PipelineBuilder::build_variant(VkDevice device,
                                          VkRenderPass render_pass,
                                          VkPipelineLayout layout) {
    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert_;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag_;
    stages[1].pName = "main";
    const VkSpecializationMapEntry entry{0, 0, sizeof(uint32_t)};
    VkSpecializationInfo constant{};
    if (fragment_constant_) {
        constant.mapEntryCount = 1;
        constant.pMapEntries = &entry;
        constant.dataSize = sizeof(uint32_t);
        constant.pData = &*fragment_constant_;
        stages[1].pSpecializationInfo = &constant;
    }

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = binding_count_;
    vertex_input.pVertexBindingDescriptions = bindings_;
    vertex_input.vertexAttributeDescriptionCount = attr_count_;
    vertex_input.pVertexAttributeDescriptions = attrs_;

    VkPipelineInputAssemblyStateCreateInfo input_asm{};
    input_asm.sType =
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_asm.topology = topology_;
    // Metal always has primitive restart, so MoltenVK refuses a strip that asks for none. Our
    // strips have no indices, so it does nothing.
    input_asm.primitiveRestartEnable =
        topology_ == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ? VK_TRUE : VK_FALSE;

    VkPipelineViewportStateCreateInfo viewport_state{};
    viewport_state.sType =
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;

    std::vector<VkDynamicState> dyn_states = {VK_DYNAMIC_STATE_VIEWPORT,
                                              VK_DYNAMIC_STATE_SCISSOR};
    // The stencil's number changes from draw to draw.
    if (stencil_test_)
        dyn_states.push_back(VK_DYNAMIC_STATE_STENCIL_REFERENCE);
    VkPipelineDynamicStateCreateInfo dyn_state{};
    dyn_state.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn_state.dynamicStateCount = static_cast<uint32_t>(dyn_states.size());
    dyn_state.pDynamicStates = dyn_states.data();

    const auto raster = rasterization_state();

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    const auto sampled = sampled_passes().find(render_pass);
    ms.rasterizationSamples = sampled == sampled_passes().end() ? VK_SAMPLE_COUNT_1_BIT
                                                                : sampled->second;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = depth_test_ ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = depth_write_ ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = depth_compare_;
    if (stencil_test_) {
        depth.stencilTestEnable = VK_TRUE;
        VkStencilOpState s{};
        s.failOp = stencil_fail_op_;
        s.passOp = stencil_pass_op_;
        s.depthFailOp = stencil_depth_fail_op_;
        s.compareOp = stencil_compare_;
        s.compareMask = stencil_compare_mask_;
        s.writeMask = stencil_write_mask_;
        s.reference = stencil_reference_;
        depth.front = s;
        depth.back = s;
        if (stencil_back_depth_fail_op_) depth.back.depthFailOp = *stencil_back_depth_fail_op_;
    }

    const auto blend_att = color_blend_attachment();

    VkPipelineColorBlendStateCreateInfo blend_state{};
    blend_state.sType =
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    if (no_color_) {
        blend_state.attachmentCount = 0;
        blend_state.pAttachments = nullptr;
    } else {
        blend_state.attachmentCount = 1;
        blend_state.pAttachments = &blend_att;
    }

    // The layout belongs to the caller.
    VkGraphicsPipelineCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    ci.stageCount = static_cast<uint32_t>(stages.size());
    ci.pStages = stages.data();
    ci.pVertexInputState = &vertex_input;
    ci.pInputAssemblyState = &input_asm;
    ci.pViewportState = &viewport_state;
    ci.pRasterizationState = &raster;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &depth;
    ci.pColorBlendState = &blend_state;
    ci.pDynamicState = &dyn_state;
    ci.layout = layout;
    ci.renderPass = render_pass;
    ci.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (checked_graphics_pipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr,
                                  &pipeline) != VK_SUCCESS) {
        spdlog::error("Failed to create graphics pipeline");
        return VK_NULL_HANDLE;
    }

    return pipeline;
}

} // namespace osc::renderer
