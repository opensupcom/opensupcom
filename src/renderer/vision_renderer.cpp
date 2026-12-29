#include "renderer/vision_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "renderer/growing_buffer.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/vk_types.hpp"
#include "sim/sim_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

namespace osc::renderer {

namespace {

struct VolumeVertex {
    f32 x, y, z;
};

constexpr u32 SLICES = 32;
// From -256 to 256, as in retail (Moho 0x103e582f). Any higher and the far plane would cut the
// bodies open.
constexpr f32 BOTTOM_Y = -256.0f;
constexpr f32 TOP_Y = 256.0f;

} // namespace

void VisionRenderer::init(VkDevice device, VmaAllocator allocator,
                          VkCommandPool command_pool, VkQueue queue,
                          VkRenderPass scene_render_pass,
                          VkDescriptorSetLayout scene_ubo_layout) {
    std::vector<VolumeVertex> vertices;
    std::vector<u32> indices;
    vertices.reserve(2 + SLICES * 2);
    vertices.push_back({0.0f, BOTTOM_Y, 0.0f});
    vertices.push_back({0.0f, TOP_Y, 0.0f});
    constexpr f32 TAU = 6.28318530717958647692f;
    for (u32 i = 0; i < SLICES; ++i) {
        const f32 a = TAU * static_cast<f32>(i) / static_cast<f32>(SLICES);
        vertices.push_back({std::cos(a), BOTTOM_Y, std::sin(a)});
    }
    for (u32 i = 0; i < SLICES; ++i) {
        const f32 a = TAU * static_cast<f32>(i) / static_cast<f32>(SLICES);
        vertices.push_back({std::cos(a), TOP_Y, std::sin(a)});
    }
    for (u32 i = 0; i < SLICES; ++i) {
        const u32 next = (i + 1) % SLICES;
        const u32 bi = 2 + i;
        const u32 bn = 2 + next;
        const u32 ti = 2 + SLICES + i;
        const u32 tn = 2 + SLICES + next;
        // With a top and a bottom, because the stencil is counted by depth fail. All sides look
        // outwards.
        indices.insert(indices.end(), {0, bi, bn});
        indices.insert(indices.end(), {1, tn, ti});
        indices.insert(indices.end(), {bi, ti, bn, bn, ti, tn});
    }
    index_count_ = static_cast<u32>(indices.size());
    vertices_ = upload_buffer(device, allocator, command_pool, queue,
                              vertices.data(),
                              vertices.size() * sizeof(VolumeVertex),
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    indices_ = upload_buffer(device, allocator, command_pool, queue,
                             indices.data(), indices.size() * sizeof(u32),
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = static_cast<VkDeviceSize>(MAX_CIRCLES) * sizeof(Instance);
        ci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo info{};
        vmaCreateBuffer(allocator, &ci, &alloc, &instances_[i].buffer,
                        &instances_[i].allocation, &info);
        instance_mapped_[i] = info.pMappedData;
    }

    auto volume_vert = compile_glsl(device, shaders::vision_volume_vert,
                                    "vision_volume.vert", true);
    auto null_frag = compile_glsl(device, shaders::vision_null_frag,
                                  "vision_null.frag", false);
    auto overlay_vert = compile_glsl(device, shaders::vision_overlay_vert,
                                     "vision_overlay.vert", true);
    auto overlay_frag = compile_glsl(device, shaders::vision_overlay_frag,
                                     "vision_overlay.frag", false);
    if (!volume_vert || !null_frag || !overlay_vert || !overlay_frag) {
        spdlog::error("VisionRenderer: shader compilation failed");
        if (volume_vert) vkDestroyShaderModule(device, volume_vert, nullptr);
        if (null_frag) vkDestroyShaderModule(device, null_frag, nullptr);
        if (overlay_vert) vkDestroyShaderModule(device, overlay_vert, nullptr);
        if (overlay_frag) vkDestroyShaderModule(device, overlay_frag, nullptr);
        return;
    }

    std::array<VkVertexInputBindingDescription, 2> bindings{};
    bindings[0] = {0, sizeof(VolumeVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    bindings[1] = {1, sizeof(Instance), VK_VERTEX_INPUT_RATE_INSTANCE};
    std::array<VkVertexInputAttributeDescription, 3> attrs{};
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,
                offsetof(VolumeVertex, x)};
    attrs[1] = {1, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(Instance, x)};
    attrs[2] = {2, 1, VK_FORMAT_R32_SFLOAT, offsetof(Instance, radius)};

    PipelineBuilder increment;
    increment.set_shaders(volume_vert, null_frag)
        .set_vertex_input(bindings.data(), bindings.size(), attrs.data(),
                          attrs.size())
        .set_depth_test(true, false)
        .set_depth_compare(VK_COMPARE_OP_LESS)
        .set_cull_mode(VK_CULL_MODE_FRONT_BIT,
                       VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_color_write_mask(0)
        .set_stencil_ops(VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP,
                         VK_STENCIL_OP_INCREMENT_AND_WRAP,
                         VK_STENCIL_OP_KEEP, 0);
    increment.set_descriptor_set_layout(scene_ubo_layout);
    cast_increment_pipeline_ = increment.build(
        device, scene_render_pass, &cast_layout_);

    PipelineBuilder decrement;
    decrement.set_shaders(volume_vert, null_frag)
        .set_vertex_input(bindings.data(), bindings.size(), attrs.data(),
                          attrs.size())
        .set_depth_test(true, false)
        .set_depth_compare(VK_COMPARE_OP_LESS)
        .set_cull_mode(VK_CULL_MODE_BACK_BIT,
                       VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_color_write_mask(0)
        .set_stencil_ops(VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_KEEP,
                         VK_STENCIL_OP_DECREMENT_AND_WRAP,
                         VK_STENCIL_OP_KEEP, 0)
        .set_descriptor_set_layout(scene_ubo_layout);
    cast_decrement_pipeline_ = decrement.build_variant(
        device, scene_render_pass, cast_layout_);

    overlay_pipeline_ = PipelineBuilder()
        .set_shaders(overlay_vert, overlay_frag)
        .set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE,
                       VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_blend(true)
        .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                              VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT)
        .set_stencil_ops(VK_COMPARE_OP_EQUAL, VK_STENCIL_OP_KEEP,
                         VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, 0,
                         0xFF, 0x00)
        .build(device, scene_render_pass, &overlay_layout_);

    vkDestroyShaderModule(device, volume_vert, nullptr);
    vkDestroyShaderModule(device, null_frag, nullptr);
    vkDestroyShaderModule(device, overlay_vert, nullptr);
    vkDestroyShaderModule(device, overlay_frag, nullptr);

    spdlog::info("VisionRenderer: retail CastVision cylinder {} slices, "
                 "capacity {} circles", SLICES, MAX_CIRCLES);
}

void VisionRenderer::update(const sim::SimState& sim, u32 army,
                            u32 frame_index) {
    std::vector<sim::VisionVolumeCircle> circles;
    sim.collect_vision_volume_circles(army, circles);
    source_count_ = static_cast<u32>(circles.size());
    circle_count_ = std::min(source_count_, MAX_CIRCLES);
    min_radius_ = max_radius_ = 0.0f;
    if (!circles.empty()) {
        min_radius_ = circles.front().radius;
        for (const auto& circle : circles) {
            min_radius_ = std::min(min_radius_, circle.radius);
            max_radius_ = std::max(max_radius_, circle.radius);
        }
    }
    if (!instance_mapped_[frame_index] || circle_count_ == 0) return;
    auto* dst = static_cast<Instance*>(instance_mapped_[frame_index]);
    for (u32 i = 0; i < circle_count_; ++i)
        dst[i] = {circles[i].x, circles[i].z, circles[i].radius};
    if (source_count_ > MAX_CIRCLES) {
        static bool said = false;
        say_limit_once(said, "Vision circles", MAX_CIRCLES);
    }
}

void VisionRenderer::render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo,
                            u32 frame_index) const {
    if (!overlay_pipeline_) return;

    if (circle_count_ > 0 && cast_increment_pipeline_ &&
        cast_decrement_pipeline_ && vertices_.buffer && indices_.buffer &&
        instances_[frame_index].buffer) {
        const VkBuffer buffers[] = {vertices_.buffer,
                                    instances_[frame_index].buffer};
        const VkDeviceSize offsets[] = {0, 0};
        vkCmdBindVertexBuffers(cmd, 0, 2, buffers, offsets);
        vkCmdBindIndexBuffer(cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                cast_layout_, 0, 1, &scene_ubo, 0, nullptr);
        vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          cast_increment_pipeline_);
        cmd_draw_indexed(cmd, index_count_, circle_count_, 0, 0, 0);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          cast_decrement_pipeline_);
        cmd_draw_indexed(cmd, index_count_, circle_count_, 0, 0, 0);
    }

    vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      overlay_pipeline_);
    cmd_draw(cmd, 3, 1, 0, 0);
}

void VisionRenderer::destroy(VkDevice device, VmaAllocator allocator) {
    if (cast_increment_pipeline_)
        vkDestroyPipeline(device, cast_increment_pipeline_, nullptr);
    if (cast_decrement_pipeline_)
        vkDestroyPipeline(device, cast_decrement_pipeline_, nullptr);
    if (cast_layout_) vkDestroyPipelineLayout(device, cast_layout_, nullptr);
    if (overlay_pipeline_)
        vkDestroyPipeline(device, overlay_pipeline_, nullptr);
    if (overlay_layout_)
        vkDestroyPipelineLayout(device, overlay_layout_, nullptr);
    if (vertices_.buffer)
        vmaDestroyBuffer(allocator, vertices_.buffer, vertices_.allocation);
    if (indices_.buffer)
        vmaDestroyBuffer(allocator, indices_.buffer, indices_.allocation);
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        if (instances_[i].buffer)
            vmaDestroyBuffer(allocator, instances_[i].buffer,
                             instances_[i].allocation);
        instances_[i] = {};
        instance_mapped_[i] = nullptr;
    }
    vertices_ = {};
    indices_ = {};
    cast_increment_pipeline_ = VK_NULL_HANDLE;
    cast_decrement_pipeline_ = VK_NULL_HANDLE;
    cast_layout_ = VK_NULL_HANDLE;
    overlay_pipeline_ = VK_NULL_HANDLE;
    overlay_layout_ = VK_NULL_HANDLE;
    index_count_ = circle_count_ = source_count_ = 0;
    min_radius_ = max_radius_ = 0.0f;
}

} // namespace osc::renderer
