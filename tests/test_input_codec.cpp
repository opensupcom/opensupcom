// What players send as bytes and back, for the network and for replays, and the values of Lua in it.

#include "sample_inputs.hpp"

#include "core/byte_reader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>

using namespace osc;
using namespace osc::sim;
using namespace osc::test;
using lua::LuaValue;

TEST_CASE("Every kind of input is the same after a way through bytes", "[replay]") {
    for (const auto& input : all_kinds()) {
        CAPTURE(input.what.index());
        const auto bytes = bytes_of(input);
        ByteReader r(bytes);
        SimInput got;
        REQUIRE(read_input(r, got));
        CHECK(r.remaining() == 0);
        CHECK(got.source == input.source);
        CHECK(got.unit_ids == input.unit_ids);
        REQUIRE(got.what.index() == input.what.index());
        CHECK(bytes_of(got) == bytes);
        for (size_t length = 0; length < bytes.size(); ++length) {
            ByteReader cut(bytes.data(), length);
            CHECK_FALSE(read_input(cut, got));
        }
    }

    const auto bytes = bytes_of(an_order());
    ByteReader r(bytes);
    SimInput got;
    REQUIRE(read_input(r, got));
    const auto& order = std::get<SimInput::Order>(got.what);
    CHECK_FALSE(order.clear_existing);
    CHECK(order.count == 5);
    CHECK(order.command.type == CommandType::BuildMobile);
    CHECK(order.command.target_pos.x == 123.4375f);
    CHECK(std::signbit(order.command.target_pos.z));
    CHECK(order.command.target_id == 41);
    CHECK(order.command.blip == 41);
    CHECK(order.command.command_id == 6);
    CHECK(order.command.blueprint_id == "ueb0101");
    CHECK(order.command.formation_name == "AttackFormation");
    CHECK(order.command.formation_heading == 123.5f);
    CHECK(order.command.in_formation);
    CHECK(order.command.for_products);
}

TEST_CASE("A value of Lua is the same after a way through bytes", "[replay]") {
    std::vector<u8> bytes;
    lua::write_lua_value(bytes, a_table());
    ByteReader r(bytes);
    LuaValue got;
    REQUIRE(lua::read_lua_value(r, got));
    CHECK(got == a_table()); // its order as well
}

TEST_CASE("A value that Lua would not take is refused", "[replay][hostile]") {
    const auto read = [](const LuaValue& v) {
        std::vector<u8> bytes;
        lua::write_lua_value(bytes, v);
        ByteReader r(bytes);
        LuaValue got;
        return lua::read_lua_value(r, got);
    };
    CHECK_FALSE(read(LuaValue::Table{{LuaValue(), true}}));
    CHECK_FALSE(read(LuaValue::Table{{std::numeric_limits<f64>::quiet_NaN(), true}}));
    CHECK_FALSE(read(LuaValue::Table{{LuaValue::Table{}, true}}));

    LuaValue deep = LuaValue::Table{};
    for (int i = 1; i < lua::kMaxLuaValueDepth; ++i) deep = LuaValue::Table{{"in", deep}};
    CHECK(read(deep));
    CHECK_FALSE(read(LuaValue::Table{{"in", deep}}));
}
