#include "renderer/range_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "core/profiler.hpp"
#include "renderer/camera.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/shader_utils.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace osc::renderer {

namespace {

using Piece = RangeOutline::Piece;
constexpr u32 SLICES = RangeOutline::SLICES;

/// A corner of a whole ring: range.fx's vertex, with its two coefficients in one number.
struct TubeVertex {
    f32 x, y, z;
    f32 outer;
};
/// A corner of a piece of one: at its first or its second end, how high, and on which circle.
struct PieceVertex {
    f32 second, y, outer;
};

/// range.fx's radii, before the vertex program that uses them.
struct Push {
    f32 color[4];
    f32 inner_width, outer_width;
    u32 part;
    u32 pad = 0;
};
constexpr u32 ENCLOSED = 0, INNER_LINE = 1, OUTER_LINE = 2;

constexpr f32 BOTTOM_Y = -256.0f, TOP_Y = 256.0f;   // 0xea2c0c, 0xea2c08
constexpr u32 COUNT = RangeOutline::MOST, MARK = 0x80; // range.fx's two halves
constexpr VkShaderStageFlags BOTH =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

/// What lies between two corners of a ring, from its bottom to its top: the numbers of the
/// eight corners, at the first end and then at the second. Closed, and wound as VisionRenderer's
/// cylinder: outwards.
void add_sides(std::vector<u16>& to, u16 bi, u16 bn, u16 Bi, u16 Bn, u16 ti, u16 tn, u16 Ti, u16 Tn) {
    to.insert(to.end(), {bi, Bi, Bn, bi, Bn, bn});
    to.insert(to.end(), {ti, Tn, Ti, ti, tn, Tn});
    to.insert(to.end(), {Bi, Ti, Bn, Bn, Ti, Tn});
    to.insert(to.end(), {bi, bn, ti, bn, tn, ti});
}

} // namespace

void RangeRenderer::init(VkDevice device, VmaAllocator allocator,
                         VkCommandPool pool, VkQueue queue,
                         VkRenderPass scene_pass,
                         VkDescriptorSetLayout scene_ubo) {
    device_ = device;
    allocator_ = allocator;

    const auto upload = [&](const auto& list, VkBufferUsageFlags usage) {
        return upload_buffer(device, allocator, pool, queue, list.data(),
                             list.size() * sizeof(list[0]), usage);
    };
    // Four circles: inner and outer, below and above.
    std::vector<TubeVertex> tube_corners;
    for (const f32 y : {BOTTOM_Y, TOP_Y})
        for (const f32 outer : {0.0f, 1.0f})
            for (u32 i = 0; i < SLICES; ++i) {
                const f32 a = 6.28318530717958647692f * static_cast<f32>(i) / SLICES;
                tube_corners.push_back({std::cos(a), y, std::sin(a), outer});
            }
    std::vector<u16> tube_sides;
    for (u32 i = 0; i < SLICES; ++i) {
        const auto at = [&](u32 on, u32 slice) { return static_cast<u16>(on * SLICES + slice % SLICES); };
        add_sides(tube_sides, at(0, i), at(0, i + 1), at(1, i), at(1, i + 1), at(2, i), at(2, i + 1), at(3, i),
                  at(3, i + 1));
    }
    std::vector<PieceVertex> piece_corners;
    for (const f32 y : {BOTTOM_Y, TOP_Y})
        for (const f32 outer : {0.0f, 1.0f})
            for (const f32 second : {0.0f, 1.0f}) piece_corners.push_back({second, y, outer});
    std::vector<u16> piece_sides;
    add_sides(piece_sides, 0, 1, 2, 3, 4, 5, 6, 7);
    // And a wall at each end. Where two pieces meet they are the same two triangles.
    piece_sides.insert(piece_sides.end(), {0, 6, 2, 0, 4, 6, 3, 7, 1, 1, 7, 5});
    tube_ = {upload(tube_corners, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
             upload(tube_sides, VK_BUFFER_USAGE_INDEX_BUFFER_BIT), static_cast<u32>(tube_sides.size())};
    piece_ = {upload(piece_corners, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT),
              upload(piece_sides, VK_BUFFER_USAGE_INDEX_BUFFER_BIT), static_cast<u32>(piece_sides.size())};

    auto tube = compile_glsl(device, shaders::range_tube_vert, "range_tube.vert", true);
    auto piece = compile_glsl(device, shaders::range_piece_vert, "range_piece.vert", true);
    auto screen = compile_glsl(device, shaders::range_screen_vert,
                               "range_screen.vert", true);
    auto color = compile_glsl(device, shaders::range_color_frag,
                              "range_color.frag", false);
    if (tube && piece && screen && color) {
        const auto cast = [&](VkShaderModule program, u32 vertex_size, VkFormat vertex) {
            const std::array<VkVertexInputBindingDescription, 2> bindings{{
                {0, vertex_size, VK_VERTEX_INPUT_RATE_VERTEX},
                {1, sizeof(Piece), VK_VERTEX_INPUT_RATE_INSTANCE}}};
            const std::array<VkVertexInputAttributeDescription, 3> attributes{{
                {0, 0, vertex, 0},
                {1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Piece, x)},
                {2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Piece, from)}}};
            // The front faces that lie behind the ground are taken off again, and both are
            // counted in one draw.
            PipelineBuilder b;
            b.set_shaders(program, color)
                .set_vertex_input(bindings.data(), bindings.size(), attributes.data(),
                                  program == piece ? 3 : 2)
                .set_depth_test(true, false)
                .set_depth_compare(VK_COMPARE_OP_LESS)
                .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_color_write_mask(0)
                .set_stencil_ops(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_ZERO,
                                 VK_STENCIL_OP_DECREMENT_AND_WRAP, VK_STENCIL_OP_KEEP, 0xFF, MARK, COUNT)
                .set_back_depth_fail(VK_STENCIL_OP_INCREMENT_AND_WRAP)
                .set_push_constant(sizeof(Push), BOTH)
                .set_descriptor_set_layout(scene_ubo);
            return layout_ ? b.build_variant(device, scene_pass, layout_)
                           : b.build(device, scene_pass, &layout_);
        };
        tube_.cast = cast(tube, sizeof(TubeVertex), VK_FORMAT_R32G32B32A32_SFLOAT);
        piece_.cast = cast(piece, sizeof(PieceVertex), VK_FORMAT_R32G32B32_SFLOAT);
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
        if (layout_) {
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
            burn_ = over_all(VK_COMPARE_OP_NOT_EQUAL, VK_STENCIL_OP_ZERO, 0, COUNT, COUNT)
                        .build_variant(device, scene_pass, layout_);
            wipe_ = over_all(VK_COMPARE_OP_ALWAYS, VK_STENCIL_OP_ZERO, 0, 0xFF, 0xFF)
                        .set_color_write_mask(0)
                        .build_variant(device, scene_pass, layout_);
        }
    }
    for (auto module : {tube, piece, screen, color})
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (!tube_.cast || !piece_.cast || !mask_ || !fill_ || !burn_ || !wipe_)
        spdlog::error("RangeRenderer: no pipelines; there will be no range rings");
}

void RangeRenderer::destroy() {
    if (!device_) return;
    for (auto* p : {&tube_.cast, &piece_.cast, &mask_, &fill_, &burn_, &wipe_}) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    layout_ = VK_NULL_HANDLE;
    const auto free = [&](AllocatedBuffer& b) {
        if (b.buffer) vmaDestroyBuffer(allocator_, b.buffer, b.allocation);
        b = {};
    };
    for (Body* body : {&tube_, &piece_}) {
        free(body->vertices);
        free(body->indices);
    }
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) free_rooms(i, 0);
    groups_.clear();
}

void RangeRenderer::free_rooms(u32 frame, size_t keep) {
    auto& rooms = rooms_[frame];
    for (; rooms.size() > keep; rooms.erase(rooms.begin()))
        vmaDestroyBuffer(allocator_, rooms.front().buffer.buffer, rooms.front().buffer.allocation);
}

void RangeRenderer::update(const std::vector<RangeRingGroup>& groups,
                           u32 frame_index) {
    frame_ = frame_index;
    groups_ = groups;
    used_ = 0;
    // Nothing in flight reads this frame's buffers: its fence was waited for. The last one is the
    // largest.
    free_rooms(frame_, 1);
}

bool RangeRenderer::put(VkCommandBuffer cmd, const std::vector<Piece>& pieces, u32& first) {
    const u32 count = static_cast<u32>(pieces.size());
    auto& rooms = rooms_[frame_];
    if (rooms.empty() || rooms.back().pieces - used_ < count) {
        Room room;
        room.pieces = std::max({1024u, 2 * count, rooms.empty() ? 0 : 2 * rooms.back().pieces});
        VkBufferCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ci.size = VkDeviceSize{room.pieces} * sizeof(Piece);
        ci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT |
                      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(allocator_, &ci, &alloc, &room.buffer.buffer,
                            &room.buffer.allocation, &info) != VK_SUCCESS)
            return false;
        room.mapped = info.pMappedData;
        rooms.push_back(room);
        used_ = 0;
        const VkDeviceSize start = 0;
        vkCmdBindVertexBuffers(cmd, 1, 1, &room.buffer.buffer, &start);
    }
    std::copy(pieces.begin(), pieces.end(), static_cast<Piece*>(rooms.back().mapped) + used_);
    first = std::exchange(used_, used_ + count);
    return true;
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
    view.margin = camera.distance() / 2048;
    view.small = camera.distance() / 24;
    return view;
}

/// The parts of a group in the order in which they are drawn: first all that encloses, and every
/// batch by its places in the picture. False if no line of it is there.
bool RangeRenderer::arrange(const RangeOutline::Parts& parts, const RangeOutline::Look& look, const View& view) {
    sorted_.clear(), places_.clear(), batches_.clear();
    const auto sort = [&](u32 part, const RangeOutline::Shape& shape) {
        const auto radii = [&](const Piece& piece) -> std::array<f32, 2> {
            if (part == INNER_LINE) return {piece.inner, piece.inner + look.inner_width};
            return {part == OUTER_LINE ? piece.outer - look.outer_width : piece.inner,
                    part == OUTER_LINE ? piece.outer : piece.outer - look.outer_width};
        };
        for (const auto& [body, list] : {std::pair{&tube_, &shape.whole}, std::pair{&piece_, &shape.pieces}}) {
            u32 from = 0;
            for (const u32 to : list->batches) {
                const u32 first = static_cast<u32>(places_.size());
                if (look.everything) {
                    places_.push_back({0, 0, view.picture.width, view.picture.height,
                                       static_cast<u32>(sorted_.size()), to - from});
                    sorted_.insert(sorted_.end(), list->pieces.begin() + from, list->pieces.begin() + to);
                } else {
                    const auto& found = sorter_.sort(list->pieces, from, to, view.picture, sorted_, radii);
                    places_.insert(places_.end(), found.begin(), found.end());
                }
                from = to;
                if (places_.size() > first) batches_.push_back({body, part, first, static_cast<u32>(places_.size())});
            }
        }
    };
    sort(INNER_LINE, parts.inner);
    sort(OUTER_LINE, parts.outer);
    const auto lines = static_cast<std::ptrdiff_t>(batches_.size());
    if (lines == 0) return false;
    sort(ENCLOSED, parts.enclosed);
    std::rotate(batches_.begin(), batches_.begin() + lines, batches_.end());
    return true;
}

void RangeRenderer::render(VkCommandBuffer cmd, const View& view) {
    if (groups_.empty() || !wipe_) return;
    PROFILE_ZONE("Render::ranges");

    const VkDeviceSize start = 0;
    if (!rooms_[frame_].empty())
        vkCmdBindVertexBuffers(cmd, 1, 1, &rooms_[frame_].back().buffer.buffer, &start);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1,
                            &view.scene_ubo, 0, nullptr);
    const auto within = [&](i32 x, i32 y, u32 width, u32 height) {
        const VkRect2D part{{x, y}, {width, height}};
        vkCmdSetScissor(cmd, 0, 1, &part);
    };
    for (const auto& g : groups_) {
        RangeOutline::Look look;
        look.inner_width = view.inner_width(g.inner);
        look.outer_width = view.outer_width(g.outer);
        look.margin = view.margin;
        look.small = view.small;
        look.everything = view.everything || view.fill;
        look.ground = view.ground_at;
        const auto& parts = outline_.find(g.rings, view.whole_map ? g.rings.size() : g.in_view, look);
        if (!arrange(parts, look, view)) continue;
        u32 first = 0;
        if (!put(cmd, sorted_, first)) break;

        Push push{};
        std::copy(g.color.begin(), g.color.end(), push.color);
        push.inner_width = look.inner_width;
        push.outer_width = look.outer_width;
        const auto over_all = [&](VkPipeline pipeline, u32 reference) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, reference);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(push), &push);
            within(0, 0, view.picture.width, view.picture.height);
            cmd_draw(cmd, 3, 1, 0, 0);
        };
        bool filled = !view.fill;
        for (const Batch& batch : batches_) {
            if (batch.part != ENCLOSED && !std::exchange(filled, true)) {
                constexpr f32 WHITE[4] = {1.0f, 1.0f, 1.0f, 0.125f}; // RangeFill
                std::copy(std::begin(WHITE), std::end(WHITE), push.color);
                over_all(fill_, 0xFF);
                std::copy(g.color.begin(), g.color.end(), push.color);
            }
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0xFF);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, batch.body->cast);
            vkCmdBindVertexBuffers(cmd, 0, 1, &batch.body->vertices.buffer, &start);
            vkCmdBindIndexBuffer(cmd, batch.body->indices.buffer, 0, VK_INDEX_TYPE_UINT16);
            push.part = batch.part;
            vkCmdPushConstants(cmd, layout_, BOTH, 0, sizeof(push), &push);
            for (u32 i = batch.from; i < batch.to; ++i) {
                const RangePlace& place = places_[i];
                within(place.x, place.y, place.width, place.height);
                cmd_draw_indexed(cmd, batch.body->index_count, place.count, 0, 0, first + place.first);
            }
            if (batch.part == ENCLOSED) over_all(mask_, MARK);
            else over_all(burn_, 0);
        }
        over_all(wipe_, 0);
    }
    within(0, 0, view.picture.width, view.picture.height);
}

} // namespace osc::renderer
