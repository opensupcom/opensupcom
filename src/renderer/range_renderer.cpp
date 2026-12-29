#include "renderer/range_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "renderer/camera.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/shader_utils.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>

namespace osc::renderer {

namespace {

/// Which circle of the ring, and how high: range.fx's vertex, with its two coefficients in one
/// number.
struct TubeVertex {
    f32 x, y, z;
    f32 outer;
};

/// range.fx's radii, before the vertex program that uses them.
struct Push {
    f32 color[4];
    f32 inner_width, outer_width;
    u32 part;
    u32 pad = 0;
};
constexpr u32 ENCLOSED = 0, INNER_LINE = 1, OUTER_LINE = 2;

constexpr u32 SLICES = 45;                          // EXE 0x7f3e74
constexpr f32 BOTTOM_Y = -256.0f, TOP_Y = 256.0f;   // 0xea2c0c, 0xea2c08
constexpr u32 COUNT = 0x7F, MARK = 0x80;            // range.fx's two halves
constexpr VkShaderStageFlags BOTH =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

} // namespace

void RangeRenderer::init(VkDevice device, VmaAllocator allocator,
                         VkCommandPool pool, VkQueue queue,
                         VkRenderPass scene_pass,
                         VkDescriptorSetLayout scene_ubo) {
    device_ = device;
    allocator_ = allocator;

    // Four circles: inner and outer, below and above.
    std::vector<TubeVertex> vertices;
    for (const f32 y : {BOTTOM_Y, TOP_Y})
        for (const f32 outer : {0.0f, 1.0f})
            for (u32 i = 0; i < SLICES; ++i) {
                const f32 a = 6.28318530717958647692f * static_cast<f32>(i) / SLICES;
                vertices.push_back({std::cos(a), y, std::sin(a), outer});
            }
    std::vector<u32> indices;
    for (u32 i = 0; i < SLICES; ++i) {
        const u32 n = (i + 1) % SLICES;
        const auto at = [&](u32 circle, u32 slice) { return circle * SLICES + slice; };
        const u32 bi = at(0, i), bn = at(0, n), Bi = at(1, i), Bn = at(1, n);
        const u32 ti = at(2, i), tn = at(2, n), Ti = at(3, i), Tn = at(3, n);
        // Closed, and wound as VisionRenderer's cylinder: outwards.
        indices.insert(indices.end(), {bi, Bi, Bn, bi, Bn, bn});
        indices.insert(indices.end(), {ti, Tn, Ti, ti, tn, Tn});
        indices.insert(indices.end(), {Bi, Ti, Bn, Bn, Ti, Tn});
        indices.insert(indices.end(), {bi, bn, ti, bn, tn, ti});
    }
    index_count_ = static_cast<u32>(indices.size());
    vertices_ = upload_buffer(device, allocator, pool, queue, vertices.data(),
                              vertices.size() * sizeof(TubeVertex),
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    indices_ = upload_buffer(device, allocator, pool, queue, indices.data(),
                             indices.size() * sizeof(u32),
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    auto tube = compile_glsl(device, shaders::range_tube_vert, "range_tube.vert", true);
    auto screen = compile_glsl(device, shaders::range_screen_vert,
                               "range_screen.vert", true);
    auto color = compile_glsl(device, shaders::range_color_frag,
                              "range_color.frag", false);
    if (tube && screen && color) {
        const std::array<VkVertexInputBindingDescription, 2> bindings{{
            {0, sizeof(TubeVertex), VK_VERTEX_INPUT_RATE_VERTEX},
            {1, sizeof(Instance), VK_VERTEX_INPUT_RATE_INSTANCE}}};
        const std::array<VkVertexInputAttributeDescription, 2> attributes{{
            {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
            {1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0}}};
        const auto cast = [&](VkCullModeFlags cull, VkStencilOp behind) {
            PipelineBuilder b;
            b.set_shaders(tube, color)
                .set_vertex_input(bindings.data(), bindings.size(),
                                  attributes.data(), attributes.size())
                .set_depth_test(true, false)
                .set_depth_compare(VK_COMPARE_OP_LESS)
                .set_cull_mode(cull, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_color_write_mask(0)
                .set_stencil_ops(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_ZERO,
                                 behind, VK_STENCIL_OP_KEEP, 0xFF, MARK, COUNT)
                .set_push_constant(sizeof(Push), BOTH)
                .set_descriptor_set_layout(scene_ubo);
            return b;
        };
        const auto over_all = [&](VkCompareOp compare, VkStencilOp pass,
                                  u32 reference, u32 looks_at, u32 writes) {
            PipelineBuilder b;
            b.set_shaders(screen, color)
                .set_depth_test(false, false)
                .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_stencil_ops(compare, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP,
                                 pass, reference, looks_at, writes);
            return b;
        };
        cast_front_ = cast(VK_CULL_MODE_FRONT_BIT, VK_STENCIL_OP_INCREMENT_AND_WRAP)
                          .build(device, scene_pass, &layout_);
        if (layout_) {
            cast_back_ = cast(VK_CULL_MODE_BACK_BIT, VK_STENCIL_OP_DECREMENT_AND_WRAP)
                             .build_variant(device, scene_pass, layout_);
            mask_ = over_all(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_REPLACE, MARK,
                             COUNT, 0xFF)
                        .set_color_write_mask(0)
                        .build_variant(device, scene_pass, layout_);
            fill_ = over_all(VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP, 0xFF, MARK, 0)
                        .set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                                           VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
                        .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                              VK_COLOR_COMPONENT_G_BIT |
                                              VK_COLOR_COMPONENT_B_BIT)
                        .build_variant(device, scene_pass, layout_);
            burn_ = over_all(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_KEEP, 0, COUNT, 0)
                        .build_variant(device, scene_pass, layout_);
            wipe_ = over_all(VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_ZERO, 0, 0xFF, 0xFF)
                        .set_color_write_mask(0)
                        .build_variant(device, scene_pass, layout_);
        }
    }
    for (auto module : {tube, screen, color})
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (!cast_front_ || !cast_back_ || !mask_ || !fill_ || !burn_ || !wipe_)
        spdlog::error("RangeRenderer: no pipelines; there will be no range rings");
}

void RangeRenderer::destroy() {
    if (!device_) return;
    for (auto* p : {&cast_front_, &cast_back_, &mask_, &fill_, &burn_, &wipe_}) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    layout_ = VK_NULL_HANDLE;
    const auto free = [&](AllocatedBuffer& b) {
        if (b.buffer) vmaDestroyBuffer(allocator_, b.buffer, b.allocation);
        b = {};
    };
    free(vertices_);
    free(indices_);
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        free(instances_[i]);
        mapped_[i] = nullptr;
        capacity_[i] = 0;
    }
    groups_.clear();
}

void RangeRenderer::update(const std::vector<RangeRingGroup>& groups,
                           u32 frame_index) {
    groups_.clear();
    frame_ = frame_index;
    if (!burn_) return;
    u32 total = 0;
    for (const auto& g : groups) {
        const u32 count = static_cast<u32>(g.rings.size());
        groups_.push_back({g.color, g.inner, g.outer, total,
                           static_cast<u32>(g.in_view), count});
        total += count;
    }
    if (total == 0) {
        groups_.clear();
        return;
    }
    if (capacity_[frame_] < total) {
        // Nothing in flight reads this frame's buffer: its fence was waited for.
        auto& buffer = instances_[frame_];
        if (buffer.buffer)
            vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
        buffer = {};
        const u32 room = std::max(256u, total + total / 2);
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = VkDeviceSize{room} * sizeof(Instance);
        ci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(allocator_, &ci, &alloc, &buffer.buffer,
                            &buffer.allocation, &info) != VK_SUCCESS) {
            capacity_[frame_] = 0;
            mapped_[frame_] = nullptr;
            groups_.clear();
            return;
        }
        mapped_[frame_] = info.pMappedData;
        capacity_[frame_] = room;
    }
    auto* out = static_cast<Instance*>(mapped_[frame_]);
    for (const auto& g : groups)
        for (const auto& r : g.rings) *out++ = {r.x, r.z, r.inner, r.outer};
}

RangeRenderer::View RangeRenderer::View::of(const Camera& camera,
                                            VkDescriptorSet scene_ubo) {
    const auto switches = PresentationSwitches::current();
    View view;
    view.scene_ubo = scene_ubo;
    view.zoom_share = camera.distance() / camera.max_zoom();
    view.ground = camera.ground_in_play();
    view.inner_coeff = switches.range_inner_coeff;
    view.outer_coeff = switches.range_outer_coeff;
    view.fill = switches.fill_ranges;
    return view;
}

void RangeRenderer::render(VkCommandBuffer cmd, const View& view) const {
    if (groups_.empty() || !wipe_) return;

    const VkBuffer buffers[] = {vertices_.buffer, instances_[frame_].buffer};
    const VkDeviceSize offsets[] = {0, 0};
    vkCmdBindVertexBuffers(cmd, 0, 2, buffers, offsets);
    vkCmdBindIndexBuffer(cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1,
                            &view.scene_ubo, 0, nullptr);
    for (const auto& g : groups_) {
        const u32 count = view.whole_map ? g.count : g.in_view;
        if (count == 0) continue;
        Push push{};
        std::copy(g.color.begin(), g.color.end(), push.color);
        push.inner_width = view.inner_width(g.inner);
        push.outer_width = view.outer_width(g.outer);
        const auto cast = [&](std::initializer_list<u32> parts) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0xFF);
            for (const VkPipeline pipeline : {cast_front_, cast_back_}) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                for (const u32 part : parts) {
                    push.part = part;
                    vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(push), &push);
                    cmd_draw_indexed(cmd, index_count_, count, 0, 0, g.first);
                }
            }
        };
        const auto over_all = [&](VkPipeline pipeline, u32 reference) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(push), &push);
            cmd_draw(cmd, 3, 1, 0, 0);
        };
        cast({ENCLOSED});
        over_all(mask_, MARK);
        cast({INNER_LINE, OUTER_LINE});
        if (view.fill) {
            constexpr f32 WHITE[4] = {1.0f, 1.0f, 1.0f, 0.125f}; // RangeFill
            std::copy(std::begin(WHITE), std::end(WHITE), push.color);
            over_all(fill_, 0xFF);
            std::copy(g.color.begin(), g.color.end(), push.color);
        }
        over_all(burn_, 0);
        over_all(wipe_, 0);
    }
}

} // namespace osc::renderer
