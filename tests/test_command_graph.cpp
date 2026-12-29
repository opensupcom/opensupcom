#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <cmath>
#include "renderer/command_graph.hpp"
#include "lua/lua_state.hpp"
extern "C" {
#include <lua.h>
}
using namespace osc::renderer;
using Catch::Approx;

TEST_CASE("command styles resolve Lua inheritance and state", "[command-graph]") {
    osc::lua::LuaState lua;
    REQUIRE(lua.do_string(R"(
        params={default={orderline_texture='generic',orderline_uv_aspect_ratio=.7,
            orderline_anim_rate=.3,orderline_selected_color='80402010',
            orderline_selected_glow=.09},engineering={inherit_from='default',
            orderline_selected_color='ccffeedd'},build={inherit_from='engineering'},
            patrol={orderline_texture='arrow'},bad={inherit_from='bad'}}
        waypoint={CalculateWaypointLineWidth=function(n) return n*3+.25 end}
    )").ok());
    auto* L=lua.raw(); lua_getglobal(L,"params");
    const int top=lua_gettop(L);
    CommandStyle style;
    REQUIRE(read_command_style(L,-1,"build",1,style));
    CHECK(style.texture=="generic");
    CHECK(style.color[0]==Approx(1));
    CHECK(style.color[3]==Approx(204.f/255));
    CHECK(style.glow==Approx(.09));
    REQUIRE(read_command_style(L,-1,"patrol",1,style));
    CHECK(style.texture=="arrow");
    CHECK(style.aspect==Approx(.7));
    CHECK_FALSE(read_command_style(L,-1,"bad",1,style));
    CHECK(lua_gettop(L)==top);
    lua_getglobal(L,"waypoint");
    float width=0;
    REQUIRE(read_command_width(L,-1,4,width));
    CHECK(width==Approx(12.25)); // callback, NOT a copied sqrt(count)
}

TEST_CASE("native ribbon width responds to zoom and Lua count", "[command-graph]") {
    CHECK(command_line_width(.1,.2,3,1)==Approx(3.4));
    CHECK(command_line_width(.2,.1,3,2)==Approx(6.8));
    // A line is built anew for a width one can see: a quarter of a pixel, one of it
    // while too many others want the same.
    CHECK(kept_line_width(3.02f,3,.1f,true)==3.f);
    CHECK(kept_line_width(2.98f,3,.1f,true)==3.f);
    CHECK(kept_line_width(3.05f,3,.1f,true)==3.05f);
    CHECK(kept_line_width(3.05f,3,.1f,false)==3.f);
    CHECK(kept_line_width(3.2f,3,.1f,false)==3.2f);
    CommandStyle style; style.aspect=.25; style.rate=.5;
    style.color={0,1,1,.8}; style.glow=.06;
    const std::array<float,3> a{0,5,0},b{20,5,0},x{1,0,0};
    auto mesh=command_ribbon(a,b,x,x,2,32,35,style,0);
    REQUIRE(mesh.size()==32*6);
    CHECK(mesh.front().position[0]==Approx(0));
    CHECK(mesh.front().position[1]==Approx(5));
    CHECK(mesh.front().position[2]==Approx(-1));
    CHECK(mesh[1].position[2]==Approx(1));
    CHECK(mesh.back().position[0]==Approx(20));
    CHECK(mesh.back().uv[0]-mesh.front().uv[0]==Approx(20.f/2*.25));
    auto next=command_ribbon(a,b,x,x,2,32,35,style,.5);
    CHECK(next.front().uv[0]-mesh.front().uv[0]==Approx(-.25));
    CHECK(next.front().position==mesh.front().position);
    CHECK(mesh.front().glow==Approx(float(204 & 15)/255));
    CHECK(command_ribbon(a,a,x,x,2,32,35,style,0).empty());
    CHECK(command_ribbon(a,b,x,x,0,32,35,style,0).empty());
}

TEST_CASE("ribbon bends along normalized node tangents", "[command-graph]") {
    CommandStyle style; style.aspect=1;
    auto mesh=command_ribbon({0,0,0},{10,0,10},{1,0,0},{0,0,1},2,4,35,style,0);
    REQUIRE(mesh.size()==24);
    // The middle between the left and the right side. How the line leaves its ends says how it
    // is spread.
    const auto& p=mesh[2].position;
    const auto& q=mesh[5].position;
    CHECK(std::abs((p[0]+q[0]-p[2]-q[2])*.5f)>0.1f);
    for(const auto& v:mesh) CHECK(v.position[1]==Approx(0));
}

TEST_CASE("waypoint extent uses weighted node count and pixel clamp", "[command-graph]") {
    CHECK(command_waypoint_extent(.1,1,1,7,100)==Approx(1));
    CHECK(command_waypoint_extent(.1,4,2,7,100)==Approx(8));
    CHECK(command_waypoint_extent(.1,100,1,7,100)==Approx(10));
    CHECK(command_waypoint_extent(2,1,1,7,100)==Approx(14));
    CommandStyle style; style.color={1,1,1,.5};
    auto quad=command_waypoint({3,4,5},2,style);
    REQUIRE(quad.size()==6);
    CHECK(quad[0].position==std::array<float,3>{5,4,7});
    CHECK(quad[2].position==std::array<float,3>{1,4,3});
    CHECK(quad[0].uv==std::array<float,2>{1,1});
}

namespace {
CommandQueue::Order order(osc::u64 id, const char* name, float x, float z, bool round = false) {
    return {id, name, {x, 0, z}, round, false};
}
/// "0-1x2" for a line from node 0 to node 1 with two units.
std::string lines(const CommandGraph& g) {
    std::string out;
    for (const auto& e : g.edges)
        out += std::to_string(e.from) + "-" + std::to_string(e.to) + "x" + std::to_string(e.units) + " ";
    return out;
}
}

TEST_CASE("units with one order share a line from their middle", "[command-graph]") {
    const std::vector<CommandQueue::Order> both{order(7, "Move", 100, 0), order(8, "Attack", 100, 50)};
    const auto g = build_command_graph(
        {{{0, 0, -10}, false, both}, {{0, 0, 10}, false, both}, {{50, 0, 0}, false, {order(8, "Attack", 100, 50)}}},
        0, {}, 1);
    // Two where units are, two orders; the third unit joins at its first order.
    REQUIRE(g.nodes.size() == 4);
    CHECK(lines(g) == "0-1x2 1-2x2 3-2x1 ");
    CHECK(g.nodes[0].order == 0);
    CHECK(g.nodes[0].name == nullptr);
    CHECK(g.nodes[0].place == std::array<float, 3>{0, 0, 0});
    CHECK(g.nodes[1].order == 7);
    // The lines through the first mark come from -x and leave along z.
    CHECK(g.nodes[1].direction[0] == Approx(std::sqrt(.5f)));
    CHECK(g.nodes[1].direction[2] == Approx(std::sqrt(.5f)));
    // ui_CommandGraphMaxNodeUnits limits what a line counts for a mark.
    CHECK(g.nodes[1].size == Approx(1));
    CHECK(g.nodes[2].size == Approx(std::sqrt(2.f)));
    CHECK(build_command_graph({{{0, 0, -10}, false, both}, {{0, 0, 10}, false, both}}, 0, {}, 9).nodes[1].size ==
          Approx(std::sqrt(2.f)));
}

TEST_CASE("orders that go round have a line back, hidden ones no mark", "[command-graph]") {
    const auto patrol = build_command_graph(
        {{{0, 0, 0}, false, {order(1, "Move", 5, 0), order(2, "Patrol", 10, 0, true), order(3, "Patrol", 10, 10, true)}}},
        0, {}, 1);
    CHECK(lines(patrol) == "0-1x1 1-2x1 2-3x1 3-2x1 ");
    // One alone, and what is not shown.
    CHECK(lines(build_command_graph({{{0, 0, 0}, false, {order(4, "Guard", 5, 0, true)}}}, 0, {}, 1)) == "0-1x1 ");
    const auto script = build_command_graph(
        {{{0, 0, 0}, false, {order(5, nullptr, 0, 0), order(6, "Move", 5, 0)}}}, 0, {}, 1);
    CHECK(lines(script) == "0-1x1 ");
    CHECK(build_command_graph({{{0, 0, 0}, true, {order(5, nullptr, 0, 0)}}}, 0, {}, 1).edges.empty());
    for (int hidden : {1, 3, 5, 6, 7, 27, 28, 30, 31, 33}) CHECK_FALSE(command_is_drawn(hidden));
    for (int shown : {2, 4, 8, 10, 14, 15, 16, 17, 19, 20, 21, 22, 24, 34, 35, 39}) CHECK(command_is_drawn(shown));
}

TEST_CASE("selected, and lit under the mouse", "[command-graph]") {
    const std::vector<CommandQueue> units{
        {{0, 0, 0}, false, {order(1, "Move", 5, 0), order(2, "Move", 9, 0), order(3, "Move", 12, 0)}},
        {{0, 0, 5}, true, {order(4, "Move", 5, 5)}}};
    const auto looks = [](const CommandGraph& g) {
        std::string out;
        for (const auto& e : g.edges) out += "nsh"[static_cast<unsigned>(e.look)];
        for (const auto& n : g.nodes) if (n.name) out += "NSH"[static_cast<unsigned>(n.look)];
        return out;
    };
    CHECK(looks(build_command_graph(units, 0, {}, 1)) == "nnns" "NNNS");
    // The way to the mark, and the mark; and all of a unit's orders.
    CHECK(looks(build_command_graph(units, 2, {}, 1)) == "hhns" "NHNS");
    CHECK(looks(build_command_graph(units, 0, {1, 2, 3}, 1)) == "hhhs" "HHHS");
}
