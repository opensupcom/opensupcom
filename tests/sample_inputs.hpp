#pragma once

#include "sim/command_codec.hpp"

#include <string>
#include <vector>

// Made-up inputs of every kind, for the tests of their bytes and of replays.

namespace osc::test {

inline lua::LuaValue a_table() {
    using lua::LuaValue;
    LuaValue::Table inner{{1.0, true}, {2.0, false}, {-7.25, "x"}};
    // Not in the order of the keys, and with a zero in a text.
    return LuaValue::Table{{"To", 2.0}, {"From", LuaValue()}, {"a", std::string("o\0e", 3)}, {"Args", inner}};
}

inline sim::SimInput an_order() {
    using namespace sim;
    UnitCommand command;
    command.type = CommandType::BuildMobile;
    command.target_pos = {123.4375f, 17.5f, -0.0f};
    command.target_id = 41;
    command.blueprint_id = "ueb0101";
    command.command_id = 6;
    command.formation_name = "AttackFormation";
    command.formation_heading = 123.5f;
    command.in_formation = true;
    command.for_products = true;
    command.blip = 41;
    return {3, {7, 8, 0xfffffff0}, SimInput::Order{command, false, 5}};
}

inline std::vector<sim::SimInput> all_kinds() {
    using namespace sim;
    UnitCommand script;
    script.type = CommandType::Script;
    script.script_params = "TaskName = 'GiveTask'";
    UnitCommand stop;
    stop.type = CommandType::Stop;
    return {an_order(),
            {0, {1}, SimInput::Order{script, true}},
            {0, {}, SimInput::Order{stop}},
            {1, {5, 6}, SimInput::Callback{"GiveUnitsToPlayer", a_table()}},
            {1, {}, SimInput::Callback{"Nothing", {}}},
            {0, {9}, SimInput::ProcessInfo{"CustomName", "\xc3\x85sa's"}},
            {2, {}, SimInput::Departure{}}};
}

inline std::vector<u8> bytes_of(const sim::SimInput& input) {
    std::vector<u8> b;
    sim::write_input(b, input);
    return b;
}

} // namespace osc::test
