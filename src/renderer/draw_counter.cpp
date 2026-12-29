#include "renderer/draw_counter.hpp"

#include <utility>

namespace osc::renderer {
namespace {

DrawCount counted;

void add(u32 triangles, u32 instances) {
    ++counted.calls;
    counted.triangles += u64{triangles} * instances;
}

VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer cmd, u32 vertices, u32 instances,
                                u32 first_vertex, u32 first_instance) {
    add(vertices / 3, instances);
    vkCmdDraw(cmd, vertices, instances, first_vertex, first_instance);
}

VKAPI_ATTR void VKAPI_CALL draw_strip(VkCommandBuffer cmd, u32 vertices, u32 instances,
                                      u32 first_vertex, u32 first_instance) {
    add(vertices > 2 ? vertices - 2 : 0, instances);
    vkCmdDraw(cmd, vertices, instances, first_vertex, first_instance);
}

VKAPI_ATTR void VKAPI_CALL draw_indexed(VkCommandBuffer cmd, u32 indices, u32 instances,
                                        u32 first_index, i32 vertex_offset,
                                        u32 first_instance) {
    add(indices / 3, instances);
    vkCmdDrawIndexed(cmd, indices, instances, first_index, vertex_offset, first_instance);
}

} // namespace

void count_draws(bool on) {
    cmd_draw = on ? draw : vkCmdDraw;
    cmd_draw_strip = on ? draw_strip : vkCmdDraw;
    cmd_draw_indexed = on ? draw_indexed : vkCmdDrawIndexed;
    counted = {};
}

DrawCount take_draw_count() { return std::exchange(counted, {}); }

} // namespace osc::renderer
