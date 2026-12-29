#include "renderer/command_graph.hpp"

extern "C" {
#include <lua.h>
}
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace osc::renderer {
namespace {
using V = std::array<f32, 3>;
V add(V a, V b) { return {a[0]+b[0], a[1]+b[1], a[2]+b[2]}; }
V sub(V a, V b) { return {a[0]-b[0], a[1]-b[1], a[2]-b[2]}; }
V mul(V a, f32 t) { return {a[0]*t, a[1]*t, a[2]*t}; }
f32 length(V a) { return std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]); }
V normalized(V a) {
    const auto n = length(a);
    return n > 0 ? mul(a, 1/n) : V{};
}
// Leaves one value. Field by field up the chain, as in retail. A mod's chain may go in a
// circle.
bool inherited(lua_State* L, int params, const char* name, const char* field) {
    std::set<std::string> seen;
    std::string current = name;
    while (seen.insert(current).second) {
        lua_pushstring(L, current.c_str()); lua_gettable(L, params);
        if (!lua_istable(L, -1)) {
            lua_pop(L, 1);
            if (current == "default") return false;
            current = "default";
            continue;
        }
        lua_pushstring(L, field); lua_gettable(L, -2);
        if (!lua_isnil(L, -1)) { lua_remove(L, -2); return true; }
        lua_pop(L, 1);
        lua_pushstring(L, "inherit_from"); lua_gettable(L, -2);
        std::string next = lua_isstring(L, -1) ? lua_tostring(L, -1) : "default";
        lua_pop(L, 2);
        if (current == "default") return false;
        current = std::move(next);
    }
    return false;
}
}

CommandGraph build_command_graph(const std::vector<CommandQueue>& queues,
                                 u64 under_mouse, const std::set<u64>& hovered,
                                 int max_node_units) {
    CommandGraph g;
    std::map<u64, u32> starts, orders;
    std::map<std::pair<u32, u32>, u32> lines;
    std::map<u32, f32> together; // how many units a start is the middle of
    const auto connect = [&](u32 from, u32 to, bool lit) {
        const auto [line, made] = lines.try_emplace({from, to}, static_cast<u32>(g.edges.size()));
        if (made) g.edges.push_back({from, to});
        auto& edge = g.edges[line->second];
        ++edge.units;
        if (lit) edge.look = CommandLook::Highlight;
    };
    for (const auto& queue : queues) {
        if (queue.orders.empty()) continue;
        const auto [start, first] =
            starts.try_emplace(queue.orders.front().id, static_cast<u32>(g.nodes.size()));
        if (first) g.nodes.emplace_back();
        u32 at = start->second;
        g.nodes[at].place = add(g.nodes[at].place, queue.position);
        together[at] += 1;
        // The way to the order under the mouse is lit, and all of the way of the units that
        // have an order of the unit under it.
        bool lit = std::any_of(queue.orders.begin(), queue.orders.end(), [&](const auto& o) {
            return o.id == under_mouse || hovered.contains(o.id);
        });
        std::optional<u32> round;
        for (const auto& order : queue.orders) {
            if (!order.name) continue;
            const auto [known, made] = orders.try_emplace(order.id, static_cast<u32>(g.nodes.size()));
            const u32 node = known->second;
            if (made) g.nodes.push_back({order.id, order.name, order.place, {}, 0, CommandLook::Normal, order.ferry});
            if (order.id == under_mouse || hovered.contains(order.id))
                g.nodes[node].look = CommandLook::Highlight;
            else if (queue.selected)
                g.nodes[node].look = CommandLook::Selected;
            g.nodes[node].selected |= queue.selected;
            if (!round && order.goes_round) round = node;
            if (order.id == under_mouse) lit = false;
            connect(at, node, lit);
            at = node;
        }
        if (round && *round != at) connect(at, *round, lit);
    }
    for (const auto& [node, units] : together) g.nodes[node].place = mul(g.nodes[node].place, 1 / units);

    std::vector<std::pair<f32, f32>> counts(g.nodes.size()); // units that come, that go
    for (auto& edge : g.edges) {
        const f32 units = static_cast<f32>(std::min(static_cast<int>(edge.units), max_node_units));
        const auto way = mul(normalized(sub(g.nodes[edge.to].place, g.nodes[edge.from].place)), units);
        counts[edge.from].second += units;
        counts[edge.to].first += units;
        for (const u32 end : {edge.from, edge.to}) g.nodes[end].direction = add(g.nodes[end].direction, way);
        if (edge.look == CommandLook::Normal) edge.look = g.nodes[edge.to].look;
    }
    for (size_t i = 0; i < g.nodes.size(); ++i) {
        auto& node = g.nodes[i];
        node.direction = length(node.direction) > 1e-6f ? normalized(node.direction) : V{};
        node.size = std::sqrt(std::max(counts[i].first, counts[i].second));
    }
    return g;
}

bool read_command_style(lua_State* L, int params, const char* command,
                        unsigned state, CommandStyle& out) {
    if (!L || !lua_istable(L, params) || state > 2) return false;
    if (params < 0) params = lua_gettop(L) + params + 1;
    const int top = lua_gettop(L);
    CommandStyle candidate;
    auto number = [&](const char* field, f32& v) {
        if (!inherited(L, params, command, field)) return false;
        const bool ok = lua_isnumber(L, -1);
        if (ok) v = static_cast<f32>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        return ok && std::isfinite(v);
    };
    bool ok = inherited(L, params, command, "orderline_texture");
    if (ok) {
        ok = lua_isstring(L, -1);
        if (ok) candidate.texture = lua_tostring(L, -1);
        lua_pop(L, 1);
    }
    static constexpr const char* colors[] = {
        "orderline_color", "orderline_selected_color", "orderline_highlight_color"};
    static constexpr const char* glows[] = {
        "orderline_glow", "orderline_selected_glow", "orderline_highlight_glow"};
    ok = ok && number("orderline_uv_aspect_ratio", candidate.aspect) &&
         number("orderline_anim_rate", candidate.rate) && number(glows[state], candidate.glow);
    if (ok) {
        ok = inherited(L, params, command, colors[state]);
        if (ok) {
            const char* s = lua_tostring(L, -1);
            const std::string color = s ? s : "";
            ok = color.size() == 8 && color.find_first_not_of("0123456789aAbBcCdDeEfF") == std::string::npos;
            if (ok) {
                const auto argb = std::strtoul(color.c_str(), nullptr, 16);
                candidate.color = {f32((argb>>16)&255)/255, f32((argb>>8)&255)/255,
                                   f32(argb&255)/255, f32((argb>>24)&255)/255};
            }
        }
    }
    lua_settop(L, top);
    if (ok) out = std::move(candidate);
    return ok;
}

bool read_command_width(lua_State* L, int module, unsigned units, f32& width) {
    if (!L || !lua_istable(L, module)) return false;
    if (module < 0) module = lua_gettop(L) + module + 1;
    const int top = lua_gettop(L);
    lua_pushstring(L, "CalculateWaypointLineWidth"); lua_gettable(L, module);
    lua_pushnumber(L, units);
    const bool ok = lua_pcall(L, 1, 1, 0) == 0 && lua_isnumber(L, -1);
    if (ok) width = static_cast<f32>(lua_tonumber(L, -1));
    lua_settop(L, top);
    return ok && std::isfinite(width) && width >= 0;
}

bool read_waypoint_style(lua_State* L, int params, const char* command,
                         unsigned state, CommandStyle& out, f32& scale) {
    if (!L || !lua_istable(L, params) || state > 2) return false;
    if (params < 0) params = lua_gettop(L) + params + 1;
    const int top = lua_gettop(L);
    CommandStyle result;
    bool ok = inherited(L, params, command, "waypoint_texture");
    if (ok) {
        ok = lua_isstring(L, -1);
        if (ok) result.texture = lua_tostring(L, -1);
        lua_pop(L, 1);
    }
    static constexpr const char* colors[] = {
        "waypoint_color", "waypoint_selected_color", "waypoint_highlight_color"};
    static constexpr const char* scales[] = {
        "waypoint_scale", "waypoint_selected_scale", "waypoint_highlight_scale"};
    if (ok && (ok = inherited(L, params, command, colors[state]))) {
        const char* s = lua_tostring(L, -1);
        const std::string color = s ? s : "";
        ok = color.size()==8 && color.find_first_not_of("0123456789abcdefABCDEF")==std::string::npos;
        if (ok) {
            const auto argb = std::strtoul(color.c_str(), nullptr, 16);
            result.color = {f32((argb>>16)&255)/255, f32((argb>>8)&255)/255,
                            f32(argb&255)/255, f32((argb>>24)&255)/255};
        }
        lua_pop(L, 1);
    }
    if (ok && (ok = inherited(L, params, command, scales[state]))) {
        ok = lua_isnumber(L, -1);
        if (ok) scale = f32(lua_tonumber(L, -1));
        ok = ok && std::isfinite(scale) && scale >= 0;
    }
    lua_settop(L, top);
    if (ok) out = std::move(result);
    return ok;
}

f32 command_waypoint_extent(f32 pixel_world, f32 size, f32 scale,
                            f32 minimum, f32 maximum) {
    if (!(pixel_world > 0) || !(size > 0) || minimum > maximum) return 0;
    // The mark's size, its scale from the file, and then a limit in pixels (Moho 0x103eff28).
    return std::clamp(size*scale/pixel_world,minimum,maximum)*pixel_world;
}

std::vector<CommandVertex> command_waypoint(const V& p,f32 extent,const CommandStyle& s) {
    if (!(extent > 0)) return {};
    // Flat on the ground and not towards the camera (Moho 0x103f09d5).
    const CommandVertex a{{p[0]+extent,p[1],p[2]+extent},{1,1},s.color,0};
    const CommandVertex b{{p[0]+extent,p[1],p[2]-extent},{1,0},s.color,0};
    const CommandVertex c{{p[0]-extent,p[1],p[2]-extent},{0,0},s.color,0};
    const CommandVertex d{{p[0]-extent,p[1],p[2]+extent},{0,1},s.color,0};
    return {a,b,c,a,c,d};
}

f32 command_line_width(f32 a, f32 b, f32 lua_width, f32 scale) {
    return (std::max(2*a, 2*b) + lua_width) * scale;
}

f32 kept_line_width(f32 width, f32 built, f32 pixel_world, bool its_turn) {
    return std::abs(width - built) <= pixel_world * (its_turn ? .25f : 1.f) ? built : width;
}

std::vector<CommandVertex> command_ribbon(
    const V& a, const V& b, const V& ta, const V& tb,
    f32 width, unsigned segments, f32 smoothness,
    const CommandStyle& style, f32 time) {
    std::vector<CommandVertex> result;
    if (!(width > 0) || !std::isfinite(width)) return result;
    const auto delta = sub(b, a);
    const auto distance = length(delta);
    if (!(distance > 0)) return result;
    // Retail counts max(2, ui_CurveSegments + 1) points.
    segments = std::max(1u, segments);
    // A quarter of the way (exe 0x0082e758), at most ui_CurveSmoothness widths.
    const f32 tangent_scale = std::min(distance*.25f, smoothness*width);
    const auto m0 = mul(normalized(length(ta)>0 ? ta : delta), tangent_scale);
    const auto m1 = mul(normalized(length(tb)>0 ? tb : delta), tangent_scale);
    const f32 phase = time*style.rate;
    f32 u = 1 - (phase-std::floor(phase));
    // glow * 255 as a byte, and then a bitwise AND with the alpha (Moho 0x103f1187). It is no
    // product.
    const auto alpha_byte = unsigned(std::lround(std::clamp(style.color[3],0.f,1.f)*255));
    const auto glow_byte = unsigned(std::trunc(std::clamp(style.glow,0.f,1.f)*255));
    const f32 glow = f32(alpha_byte & glow_byte)/255;
    // The texture already moves on with the first point, although nothing is drawn there yet
    // (Moho 0x103f03fe).
    V previous{};
    CommandVertex left{}, right{};
    for (unsigned i=0; i<=segments; ++i) {
        const f32 t=f32(i)/segments, t2=t*t, t3=t2*t;
        const auto p=add(add(mul(a,2*t3-3*t2+1),mul(b,3*t2-2*t3)),
                         add(mul(m0,t3-2*t2+t),mul(m1,t3-t2)));
        const auto direction=normalized(add(add(mul(a,6*t2-6*t),mul(b,6*t-6*t2)),
                                            add(mul(m0,3*t2-4*t+1),mul(m1,3*t2-2*t))));
        const V side{direction[2]*width*.5f,0,-direction[0]*width*.5f};
        u += length(sub(p, previous))/width*style.aspect;
        CommandVertex next_left{add(p,side),{u,0},style.color,glow};
        CommandVertex next_right{sub(p,side),{u,1},style.color,glow};
        if (i) result.insert(result.end(), {left,right,next_right,left,next_right,next_left});
        left=next_left; right=next_right; previous=p;
    }
    return result;
}
} // namespace osc::renderer
