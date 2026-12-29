#include "renderer/selection_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "renderer/camera.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/mesh_cache.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>

extern "C" {
#include <lua.h>
}

namespace osc::renderer {

namespace {

// lua/RenderSelectParams.lua, which both games ship with the values the engine starts with (exe
// 0x00fb7ce0).
constexpr f32 SIZE_FUDGE = 1.85f;     // ren_SelectionSizeFudge
constexpr f32 HEIGHT_FUDGE = 0.12f;   // ren_SelectionHeightFudge
constexpr f32 UNIT_SCALE = 0.75f;     // ren_UnitSelectionScale
constexpr f32 MIN_PIXELS = 3.0f;      // ren_SelectBracketMinPixelSize
constexpr f32 BRACKET_SIZE = 0.2f;    // ren_SelectBracketSize

constexpr char PLAYER[] =
    "/textures/ui/common/game/selection/selection_brackets_player.dds";
constexpr char HIGHLIGHTED[] =
    "/textures/ui/common/game/selection/"
    "selection_brackets_player_highlighted.dds";
constexpr char ENEMY[] =
    "/textures/ui/common/game/selection/selection_brackets_enemy.dds";
constexpr char NEUTRAL[] =
    "/textures/ui/common/game/selection/selection_brackets_neutral.dds";

Vector3 plus(const Vector3& a, const Vector3& b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

} // namespace

SelectionShape read_selection_shape(const std::string& blueprint_id,
                                    lua_State* L) {
    SelectionShape out;
    if (!L) return out;
    const int top = lua_gettop(L);
    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (lua_istable(L, -1)) {
        lua_pushstring(L, blueprint_id.c_str());
        lua_rawget(L, -2);
        if (lua_istable(L, -1)) {
            const auto number = [&](const char* name, f32 unless = 0.0f) {
                lua_pushstring(L, name);
                lua_rawget(L, top + 2);
                const f32 value = lua_isnumber(L, -1)
                    ? static_cast<f32>(lua_tonumber(L, -1)) : unless;
                lua_pop(L, 1);
                return value;
            };
            // One that is left out is 1 (exe 0x00518892); 0 asks for the mesh's.
            out = {number("SelectionSizeX", 1.0f), number("SelectionSizeZ", 1.0f),
                   number("SelectionThickness"),
                   {number("SelectionCenterOffsetX"),
                    number("SelectionCenterOffsetY"),
                    number("SelectionCenterOffsetZ")}};
        }
    }
    lua_settop(L, top);
    return out;
}

std::array<BracketVertex, 24> selection_brackets(const SelectionShape& shape,
                                                 Vector3 box_centre,
                                                 Vector3 box_half,
                                                 const RenderTransform& at,
                                                 f32 ogrids_per_pixel) {
    const f32 x = shape.size_x > 0.0f ? shape.size_x * UNIT_SCALE
                                      : box_half.x * SIZE_FUDGE;
    const f32 z = shape.size_z > 0.0f ? shape.size_z * UNIT_SCALE
                                      : box_half.z * SIZE_FUDGE;
    const f32 longer = std::max(x, z);
    f32 thickness =
        std::fabs(shape.thickness) > 1e-5f ? shape.thickness : BRACKET_SIZE;
    if (longer > 0.0f && longer * thickness < MIN_PIXELS * ogrids_per_pixel)
        thickness = MIN_PIXELS * ogrids_per_pixel / longer;
    const f32 reach = thickness * longer;

    const auto turned = [&](const Vector3& v) {
        return sim::quat_rotate(at.orientation, v);
    };
    Vector3 centre = plus(at.position, turned(box_centre));
    centre.y = at.position.y + HEIGHT_FUDGE;
    centre = plus(centre, turned(shape.offset));

    std::array<BracketVertex, 24> out;
    size_t n = 0;
    constexpr f32 kCorners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    for (const auto& [sx, sz] : kCorners) {
        const auto corner = [&](f32 cx, f32 cz) {
            const Vector3 p = plus(
                centre, turned({sx * x + cx * reach, 0, sz * z + cz * reach}));
            // Each piece is a quarter of the picture.
            return BracketVertex{p.x, p.y, p.z, 0.25f * (2.0f + sx + cx),
                                 0.25f * (2.0f + sz + cz)};
        };
        const BracketVertex quad[4] = {corner(-1, -1), corner(1, -1),
                                       corner(1, 1), corner(-1, 1)};
        for (const int i : {0, 1, 2, 0, 2, 3}) out[n++] = quad[i];
    }
    return out;
}

std::optional<Marked> marked(const sim::SimState& sim, i32 army, u32 id,
                             const RenderTransformInterpolator& at) {
    const auto* blip = sim.recon_presentation_for(id, army);
    if (blip && !blip->seen_in_vision()) return std::nullopt;
    if (blip && blip->presentation() == sim::BlipSnapshot::Presentation::FrozenStructure)
        return Marked{blip->blueprint_id, blip->mesh_override,
                      {blip->scale_x, blip->scale_y, blip->scale_z},
                      {blip->last_known_position, blip->last_known_orientation}, blip->entity_army};
    const auto* e = sim.entity_registry().find(id);
    if (!e || !e->is_unit() || e->destroyed()) return std::nullopt;
    return Marked{e->blueprint_id(), e->mesh_override(),
                  {e->scale_x(), e->scale_y(), e->scale_z()}, at.transform(*e), e->army()};
}

void SelectionRenderer::init(VkDevice device, VmaAllocator allocator,
                             VkRenderPass pass, VkDescriptorSetLayout texture,
                             VkDescriptorSetLayout scene, VkSampler clamp) {
    clamp_ = clamp;
    const auto vertex =
        compile_glsl(device, shaders::selection_vert, "selection.vert", true);
    const auto fragment =
        compile_glsl(device, shaders::selection_frag, "selection.frag", false);
    if (!vertex || !fragment)
        throw std::runtime_error("selection shader compilation failed");
    const VkVertexInputBindingDescription binding{
        0, sizeof(BracketVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(BracketVertex, x)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(BracketVertex, u)}};
    // primbatcher.fx TAlphaBlendLinearSample over the device defaults.
    pipeline_ = PipelineBuilder()
        .set_shaders(vertex, fragment)
        .set_vertex_input(&binding, 1, attributes, 2)
        .set_depth_test(true, true)
        .set_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                           VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
        .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                              VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_descriptor_set_layout(texture)
        .add_descriptor_set_layout(scene)
        .build(device, pass, &layout_);
    vkDestroyShaderModule(device, vertex, nullptr);
    vkDestroyShaderModule(device, fragment, nullptr);
    if (!pipeline_) throw std::runtime_error("selection pipeline failed");

    for (u32 i = 0; i < FRAMES; ++i) {
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = MAX_ENTITIES * VERTICES * sizeof(BracketVertex);
        buffer.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocation.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(allocator, &buffer, &allocation,
                            &buffers_[i].buffer, &buffers_[i].allocation,
                            &info) != VK_SUCCESS)
            throw std::runtime_error("selection buffer allocation failed");
        mapped_[i] = info.pMappedData;
    }
}

VkDescriptorSet SelectionRenderer::texture(TextureCache& textures,
                                           const char* path) {
    auto& kept = textures_[path];
    if (!kept)
        if (const auto* loaded = textures.get(path))
            kept = textures.descriptor_with_sampler(loaded, clamp_);
    return kept;
}

void SelectionRenderer::update(const sim::SimState& sim,
                               const std::set<u32>* selected, u32 hovered,
                               i32 army, const RenderTransformInterpolator& at,
                               MeshCache& meshes, TextureCache& textures,
                               const Camera& camera, f32 aspect,
                               f32 screen_width, lua_State* L, u32 frame) {
    draws_.clear();
    const auto pixels = camera.pixel_plane(std::max(screen_width, 1.0f), aspect);
    auto* out = static_cast<BracketVertex*>(mapped_[frame]);
    u32 used = 0;
    const auto add = [&](const Marked& unit) {
        if (used >= MAX_ENTITIES) {
            static bool said = false;
            say_limit_once(said, "Selection brackets", MAX_ENTITIES);
            return;
        }
        const auto& [blueprint, other_mesh, size, transform, owner] = unit;
        auto shape = shapes_.find(blueprint);
        if (shape == shapes_.end())
            shape = shapes_.emplace(blueprint, read_selection_shape(blueprint, L)).first;
        // The box of its finest mesh, at the size it is drawn.
        Vector3 centre{}, half{};
        const GPUMesh* mesh = nullptr;
        if (!other_mesh.empty())
            mesh = meshes.get_lod(other_mesh, 0.0f, L);
        if (!mesh) mesh = meshes.get_lod(blueprint, 0.0f, L);
        if (mesh) {
            const f32 us = meshes.render_uniform_scale(
                blueprint, other_mesh, mesh->uniform_scale, L);
            const f32 scale[3] = {size[0] * us, size[1] * us, size[2] * us};
            const auto middle = [&](int i) {
                return 0.5f * (mesh->bounds_min[i] + mesh->bounds_max[i]) *
                       scale[i];
            };
            const auto reach = [&](int i) {
                return 0.5f * (mesh->bounds_max[i] - mesh->bounds_min[i]) *
                       scale[i];
            };
            centre = {middle(0), middle(1), middle(2)};
            half = {reach(0), reach(1), reach(2)};
        }
        const auto& p = transform.position;
        const auto brackets = selection_brackets(shape->second, centre, half, transform,
                                                 lod_metric(pixels, p.x, p.y, p.z));
        std::memcpy(out + used * VERTICES, brackets.data(), sizeof(brackets));
        ++used;
    };

    if (selected && !selected->empty()) {
        if (const auto picture = texture(textures, PLAYER)) {
            for (const u32 id : *selected)
                if (const auto unit = marked(sim, army, id, at)) add(*unit);
            if (used) draws_.push_back({picture, 0, used});
        }
    }
    // The unit under the mouse, unless it already has them.
    if (hovered && !(selected && selected->contains(hovered))) {
        const auto unit = marked(sim, army, hovered, at);
        if (!unit) return;
        const char* path = NEUTRAL;
        if (army >= 0 && sim.is_ally(army, unit->army)) path = HIGHLIGHTED;
        else if (army >= 0 && sim.is_enemy(army, unit->army)) path = ENEMY;
        if (const auto picture = texture(textures, path)) {
            const u32 first = used;
            add(*unit);
            if (used > first) draws_.push_back({picture, first, 1});
        }
    }
}

void SelectionRenderer::render(VkCommandBuffer cmd, VkDescriptorSet scene,
                               u32 frame) const {
    if (draws_.empty() || !scene) return;
    const VkDeviceSize offset = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffers_[frame].buffer, &offset);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 1, 1,
                            &scene, 0, nullptr);
    for (const auto& draw : draws_) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_,
                                0, 1, &draw.texture, 0, nullptr);
        cmd_draw(cmd, draw.count * VERTICES, 1, draw.first * VERTICES, 0);
    }
}

u32 SelectionRenderer::drawn() const {
    u32 total = 0;
    for (const auto& draw : draws_) total += draw.count;
    return total;
}

void SelectionRenderer::destroy(VkDevice device, VmaAllocator allocator) {
    if (pipeline_) vkDestroyPipeline(device, pipeline_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device, layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    for (auto& buffer : buffers_) {
        if (buffer.buffer)
            vmaDestroyBuffer(allocator, buffer.buffer, buffer.allocation);
        buffer = {};
    }
    draws_.clear();
    textures_.clear();
}

} // namespace osc::renderer
