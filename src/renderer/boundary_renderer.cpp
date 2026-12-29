#include "renderer/boundary_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "renderer/camera.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace osc::renderer {

namespace {

/// vision.fx's boxCenter and boxExtent as two corners. A box whose first x is the larger one is
/// turned inside out, which counts it the other way round.
struct Push {
    f32 from[4]; ///< w: vision.fx's DepthBias, for this half of the faces
    f32 to[4];
};
constexpr f32 BOTTOM_Y = -256.0f, TOP_Y = 256.0f; // EXE 0xea2c0c, 0xea2c08
constexpr f32 BIAS = 0.00001f;                    // vision.fx CCW_BOUNDARY_BIAS
constexpr f32 SAME = 0.001f; // EXE 0xe4dee0: sides whose distance squared is less

} // namespace

void BoundaryRenderer::init(VkDevice device, VkRenderPass scene_pass,
                            VkDescriptorSetLayout scene_ubo) {
    device_ = device;
    auto box = compile_glsl(device, shaders::boundary_box_vert, "boundary_box.vert", true);
    auto screen = compile_glsl(device, shaders::range_screen_vert, "boundary_screen.vert", true);
    auto black = compile_glsl(device, shaders::boundary_frag, "boundary.frag", false);
    if (box && screen && black) {
        const auto cast = [&](VkCullModeFlags cull, VkStencilOp behind) {
            PipelineBuilder b;
            b.set_shaders(box, black)
                .set_depth_test(true, false)
                .set_depth_compare(VK_COMPARE_OP_LESS)
                .set_cull_mode(cull, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_color_write_mask(0)
                .set_stencil_ops(VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP, behind,
                                 VK_STENCIL_OP_KEEP, 0)
                .set_push_constant(sizeof(Push), VK_SHADER_STAGE_VERTEX_BIT)
                .set_descriptor_set_layout(scene_ubo);
            return b;
        };
        add_ = cast(VK_CULL_MODE_FRONT_BIT, VK_STENCIL_OP_INCREMENT_AND_WRAP)
                   .build(device, scene_pass, &layout_);
        if (layout_) {
            take_ = cast(VK_CULL_MODE_BACK_BIT, VK_STENCIL_OP_DECREMENT_AND_WRAP)
                        .build_variant(device, scene_pass, layout_);
            paint_ = PipelineBuilder()
                         .set_shaders(screen, black)
                         .set_depth_test(false, false)
                         .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                         // Alpha is how much the scene glows, and stays.
                         .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                               VK_COLOR_COMPONENT_G_BIT |
                                               VK_COLOR_COMPONENT_B_BIT)
                         .set_stencil_ops(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_KEEP,
                                          VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, 0, 0xFF, 0xFF)
                         .build_variant(device, scene_pass, layout_);
        }
    }
    for (auto module : {box, screen, black})
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (!add_ || !take_ || !paint_)
        spdlog::error("BoundaryRenderer: no pipelines; the map is shown beyond the ground in play");
}

void BoundaryRenderer::destroy() {
    if (!device_) return;
    for (auto* p : {&add_, &take_, &paint_}) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    layout_ = VK_NULL_HANDLE;
}

void BoundaryRenderer::render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo,
                              const Camera& camera) const {
    const auto map = camera.whole_map(), play = camera.playable_rect();
    if (!paint_ || std::equal(map.begin(), map.end(), play.begin(), [](f32 a, f32 b) {
            return (a - b) * (a - b) < SAME;
        }))
        return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &scene_ubo, 0,
                            nullptr);
    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
    const auto cast = [&](const std::array<f32, 4>& r, bool inside_out) {
        // Both boxes grow by a hair, their far sides further off and their near ones nearer
        // (exe 0x00e4d8e0): the rim of the map lies in the first, and where the two share a
        // side nothing is left of it.
        const f32 bias = inside_out ? -BIAS : BIAS;
        Push push{{r[inside_out ? 2 : 0], BOTTOM_Y, r[1], bias},
                  {r[inside_out ? 0 : 2], TOP_Y, r[3], 0}};
        for (const VkPipeline half : {add_, take_}) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, half);
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), &push);
            cmd_draw(cmd, 36, 1, 0, 0);
            push.from[3] = -push.from[3];
        }
    };
    cast(map, false);
    cast(play, true);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, paint_);
    cmd_draw(cmd, 3, 1, 0, 0);
}

} // namespace osc::renderer
