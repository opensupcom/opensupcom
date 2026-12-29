#include "renderer/square_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "map/terrain.hpp"
#include "renderer/build_squares.hpp"
#include "renderer/camera.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace osc::renderer {

namespace {
constexpr f32 OVER_GROUND = 0.1f; // EXE 0xe4cea4
constexpr f32 WIDTH = 0.15f;      // EXE 0xea2bec: of a line, in ogrids
constexpr int PIECES = 10;        // of a side on the ground (0x00455d60)

f32 height_over(const map::Terrain& terrain, f32 x, f32 z) {
    return (terrain.has_water() ? terrain.get_surface_height(x, z)
                                : terrain.get_terrain_height(x, z)) + OVER_GROUND;
}
} // namespace

void add_square(std::vector<SquareVertex>& out, const BuildSquare& square, f32 width,
                const map::Terrain& terrain) {
    const auto& r = square.room;
    const f32 across = r.x1 - r.x0, down = r.z1 - r.z0;
    const f32 diagonal = std::hypot(across, down);
    if (!(diagonal > 0)) return;
    const f32 dx = across / diagonal * width * 0.5f, dz = down / diagonal * width * 0.5f;
    // The corners in turn, `away` 1 outside the square and -1 within.
    const auto corner = [&](int i, f32 away) {
        const bool right = i == 1 || i == 2, below = i >= 2;
        const f32 x = right ? r.x1 + away * dx : r.x0 - away * dx;
        const f32 z = below ? r.z1 + away * dz : r.z0 - away * dz;
        return SquareVertex{x, square.on_ground ? height_over(terrain, x, z) : square.at.y, z,
                            square.colour};
    };
    const int pieces = square.on_ground ? PIECES : 1;
    for (int i = 0; i < 4; ++i) {
        const SquareVertex from[2] = {corner(i, 1), corner(i, -1)};
        const SquareVertex to[2] = {corner((i + 1) % 4, 1), corner((i + 1) % 4, -1)};
        const auto at = [&](int line, int step) {
            const f32 t = static_cast<f32>(step) / static_cast<f32>(pieces);
            const auto &a = from[line], &b = to[line];
            return SquareVertex{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t),
                                std::lerp(a.z, b.z, t), a.colour};
        };
        for (int n = 0; n < pieces; ++n)
            out.insert(out.end(), {at(0, n), at(0, n + 1), at(1, n + 1),
                                   at(0, n), at(1, n + 1), at(1, n)});
    }
}

void SquareRenderer::init(VkDevice device, VmaAllocator allocator, VkRenderPass scene_pass,
                          VkDescriptorSetLayout scene_ubo) {
    device_ = device;
    buffer_.init(allocator, "building squares", sizeof(SquareVertex), 1024);
    auto vertex = compile_glsl(device, shaders::square_vert, "square.vert", true);
    auto fragment = compile_glsl(device, shaders::square_frag, "square.frag", false);
    if (vertex && fragment) {
        const VkVertexInputBindingDescription binding{0, sizeof(SquareVertex),
                                                      VK_VERTEX_INPUT_RATE_VERTEX};
        const VkVertexInputAttributeDescription attributes[] = {
            {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(SquareVertex, x)},
            {1, 0, VK_FORMAT_B8G8R8A8_UNORM, offsetof(SquareVertex, colour)}};
        pipeline_ = PipelineBuilder()
                        .set_shaders(vertex, fragment)
                        .set_vertex_input(&binding, 1, attributes, 2)
                        .set_depth_test(false, false)
                        .set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                                           VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
                        // Alpha is how much the scene glows, and stays.
                        .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                              VK_COLOR_COMPONENT_B_BIT)
                        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                        .set_descriptor_set_layout(scene_ubo)
                        .build(device, scene_pass, &layout_);
    }
    for (auto module : {vertex, fragment})
        if (module) vkDestroyShaderModule(device, module, nullptr);
    if (!pipeline_) spdlog::error("SquareRenderer: no pipeline; buildings have no squares");
}

void SquareRenderer::destroy() {
    if (!device_) return;
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    buffer_.destroy();
    drawn_ = 0;
}

void SquareRenderer::update(const std::vector<BuildSquare>& squares,
                            const map::Terrain& terrain, const Camera& camera, f32 view_width,
                            f32 min_pixels, u32 frame) {
    vertices_.clear();
    const auto pixels = camera.pixel_plane(std::max(view_width, 1.0f));
    for (const auto& s : squares) {
        const f32 y = s.on_ground
            ? std::max(s.at.y, height_over(terrain, s.at.x, s.at.z)) : s.at.y;
        add_square(vertices_, s,
                   std::max(min_pixels * lod_metric(pixels, s.at.x, y, s.at.z), WIDTH), terrain);
    }
    drawn_ = vertices_.empty() ? 0 : buffer_.write<SquareVertex>(frame, vertices_) / 6 * 6;
}

void SquareRenderer::render(VkCommandBuffer cmd, VkDescriptorSet scene_ubo, u32 frame) const {
    if (!pipeline_ || drawn_ == 0) return;
    const VkBuffer buffer = buffer_.buffer(frame);
    const VkDeviceSize offset = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1, &scene_ubo, 0,
                            nullptr);
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
    cmd_draw(cmd, drawn_, 1, 0, 0);
}

} // namespace osc::renderer
