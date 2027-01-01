#pragma once

#include "blueprints/technique_table.hpp"

#include <vulkan/vulkan.h>

#include <optional>
#include <vector>

namespace osc::renderer {

/// How many samples a pixel has in a pass, 1 for one that nobody has named. A pipeline gets as
/// many as the pass that it is made for.
void set_pass_samples(VkRenderPass pass, VkSampleCountFlagBits samples);

/// Makes a VkPipeline out of a few calls.
class PipelineBuilder {
public:
    PipelineBuilder& set_shaders(VkShaderModule vert, VkShaderModule frag);
    /// The value of the fragment program's constant 0, instead of its own.
    PipelineBuilder& set_fragment_constant(uint32_t value);
    PipelineBuilder& set_vertex_input(
        const VkVertexInputBindingDescription* bindings, uint32_t binding_count,
        const VkVertexInputAttributeDescription* attrs, uint32_t attr_count);
    PipelineBuilder& set_topology(VkPrimitiveTopology topo);
    PipelineBuilder& set_cull_mode(VkCullModeFlags cull, VkFrontFace front);
    PipelineBuilder& set_depth_test(bool test, bool write);
    PipelineBuilder& set_depth_compare(VkCompareOp compare);
    PipelineBuilder& set_blend(bool enable);
    /// For colour and alpha alike, as the original blends.
    PipelineBuilder& set_blend_factors(VkBlendFactor src, VkBlendFactor dst);
    /// Other factors for the alpha, and the usual ones for the colour. The glow of the icons of
    /// deposits needs it.
    PipelineBuilder& set_alpha_blend_factors(VkBlendFactor src,
                                             VkBlendFactor dst);
    /// src * srcAlpha + dst, for shields, explosions and glows. Replaces set_blend.
    PipelineBuilder& set_blend_additive(bool enable);
    /// If the test or the depth fails the stencil stays.
    PipelineBuilder& set_stencil_test(VkCompareOp compare_op,
                                      VkStencilOp pass_op,
                                      uint32_t reference);
    /// The whole state, for one side. The fog's bodies count by depth fail, front and back in
    /// two passes, as in vision.fx.
    PipelineBuilder& set_stencil_ops(VkCompareOp compare_op,
                                     VkStencilOp fail_op,
                                     VkStencilOp depth_fail_op,
                                     VkStencilOp pass_op,
                                     uint32_t reference,
                                     uint32_t compare_mask = 0xFF,
                                     uint32_t write_mask = 0xFF);
    /// What a triangle that faces away does instead where it lies behind.
    PipelineBuilder& set_back_depth_fail(VkStencilOp op);
    PipelineBuilder& set_depth_bias(float constant_factor, float slope_factor);
    PipelineBuilder& set_push_constant(uint32_t size,
                                       VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT);
    PipelineBuilder& set_descriptor_set_layout(VkDescriptorSetLayout layout);
    PipelineBuilder& add_descriptor_set_layout(VkDescriptorSetLayout layout);
    PipelineBuilder& set_no_color_attachment();
    PipelineBuilder& set_color_write_mask(VkColorComponentFlags mask);

    /// What Vulkan gets, also without a device, for tests.
    VkPipelineColorBlendAttachmentState color_blend_attachment() const;
    VkPipelineRasterizationStateCreateInfo rasterization_state() const;

    /// VK_NULL_HANDLE if it did not work.
    VkPipeline build(VkDevice device, VkRenderPass render_pass,
                     VkPipelineLayout* out_layout);

    /// The same with a layout that is there already and that belongs to the caller.
    VkPipeline build_variant(VkDevice device, VkRenderPass render_pass,
                             VkPipelineLayout layout);

private:
    VkShaderModule vert_ = VK_NULL_HANDLE;
    VkShaderModule frag_ = VK_NULL_HANDLE;
    std::optional<uint32_t> fragment_constant_;

    const VkVertexInputBindingDescription* bindings_ = nullptr;
    uint32_t binding_count_ = 0;
    const VkVertexInputAttributeDescription* attrs_ = nullptr;
    uint32_t attr_count_ = 0;

    VkPrimitiveTopology topology_ = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkCullModeFlags cull_mode_ = VK_CULL_MODE_BACK_BIT;
    VkFrontFace front_face_ = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    bool depth_test_ = true;
    bool depth_write_ = true;
    VkCompareOp depth_compare_ = VK_COMPARE_OP_LESS_OR_EQUAL;
    bool blend_ = false;
    bool additive_ = false;
    bool explicit_blend_factors_ = false;
    VkBlendFactor src_blend_factor_ = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dst_blend_factor_ = VK_BLEND_FACTOR_ZERO;
    VkBlendFactor src_alpha_blend_factor_ = VK_BLEND_FACTOR_ONE;
    VkBlendFactor dst_alpha_blend_factor_ = VK_BLEND_FACTOR_ZERO;
    uint32_t push_constant_size_ = 0;
    VkShaderStageFlags push_constant_stages_ = VK_SHADER_STAGE_VERTEX_BIT;
    bool depth_bias_ = false;
    float depth_bias_constant_ = 0.0f;
    float depth_bias_slope_ = 0.0f;
    bool no_color_ = false;
    VkColorComponentFlags color_write_mask_ =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    bool stencil_test_ = false;
    VkCompareOp stencil_compare_ = VK_COMPARE_OP_NOT_EQUAL;
    VkStencilOp stencil_fail_op_ = VK_STENCIL_OP_KEEP;
    VkStencilOp stencil_depth_fail_op_ = VK_STENCIL_OP_KEEP;
    VkStencilOp stencil_pass_op_ = VK_STENCIL_OP_REPLACE;
    std::optional<VkStencilOp> stencil_back_depth_fail_op_;
    uint32_t stencil_reference_ = 0;
    uint32_t stencil_compare_mask_ = 0xFF;
    uint32_t stencil_write_mask_ = 0xFF;
    std::vector<VkDescriptorSetLayout> ds_layouts_;
};

/// Blend, depth, cull and write mask of one mesh.fx pass.
PipelineBuilder mesh_pass_pipeline(const blueprints::TechniquePass& pass);

/// The technique families of particle.fx.
enum class ParticleFx {
    Ramp,      ///< TRamp*: emitter billboards
    PolyTrail, ///< TPolyTrail: ribbons
    Light,     ///< TLight: CreateLightParticle flashes
    Beam,      ///< TBeam: beam quads
};
/// Depth, cull and blend state of a particle.fx technique; `mode` is the ParticleBlendMode
/// number. Throws for one that the family does not have: 5, _REFRACT, is only for Ramp.
PipelineBuilder particle_fx_pipeline(ParticleFx family, uint32_t mode);
/// For all that throws a shadow: ground, meshes and cubes.
PipelineBuilder shadow_caster_pipeline();

} // namespace osc::renderer
