#pragma once

#include "sim/unit_command.hpp"

#include <string_view>

namespace osc::sim {

/// Retail's names for an order. `command` is EUnitCommandType (0x00558c5f) without its prefix,
/// the name that IssueCommand and OnCommandIssued use; `number` is its value there, which FAF's
/// scripts compare. `cap` is the ERuleBPUnitCommandCaps name (0x00526842) whose button asks for
/// it (0x00827af0), or null.
/// An order that is missing here does nothing, so the caps without a row are listed below with
/// their reason.
struct CommandName {
    CommandType type;
    int number;
    const char* command;
    const char* cap;
};

inline constexpr CommandName kCommandNames[] = {
    {CommandType::Stop,               1, "Stop",              "RULEUCC_Stop"},
    {CommandType::Move,               2, "Move",              "RULEUCC_Move"},
    {CommandType::Dive,               3, "Dive",              "RULEUCC_Dive"},
    {CommandType::BuildSiloTactical,  5, "BuildSiloTactical", "RULEUCC_SiloBuildTactical"},
    {CommandType::BuildSiloNuke,      6, "BuildSiloNuke",     "RULEUCC_SiloBuildNuke"},
    {CommandType::BuildFactory,       7, "BuildFactory",      nullptr},
    {CommandType::BuildMobile,        8, "BuildMobile",       nullptr},
    {CommandType::Attack,            10, "Attack",            "RULEUCC_Attack"},
    {CommandType::Nuke,              12, "Nuke",              "RULEUCC_Nuke"},
    {CommandType::Tactical,          13, "Tactical",          "RULEUCC_Tactical"},
    {CommandType::Teleport,          14, "Teleport",          "RULEUCC_Teleport"},
    {CommandType::Guard,             15, "Guard",             "RULEUCC_Guard"},
    {CommandType::Patrol,            16, "Patrol",            "RULEUCC_Patrol"},
    {CommandType::Ferry,             17, "Ferry",             "RULEUCC_Ferry"},
    {CommandType::Reclaim,           19, "Reclaim",           "RULEUCC_Reclaim"},
    {CommandType::Repair,            20, "Repair",            "RULEUCC_Repair"},
    {CommandType::Capture,           21, "Capture",           "RULEUCC_Capture"},
    {CommandType::TransportLoad,     22, "TransportLoadUnits",   "RULEUCC_CallTransport"},
    {CommandType::TransportReverseLoad, 23, "TransportReverseLoadUnits", nullptr},
    {CommandType::TransportUnload,   24, "TransportUnloadUnits", "RULEUCC_Transport"},
    {CommandType::TransportUnloadSpecific, 25, "TransportUnloadSpecificUnits", nullptr},
    {CommandType::Upgrade,           27, "Upgrade",           nullptr},
    {CommandType::Script,            28, "Script",            "RULEUCC_Script"},
    {CommandType::AssistCommander,   29, "AssistCommander",   nullptr},
    {CommandType::KillSelf,          30, "KillSelf",          nullptr},
    {CommandType::DestroySelf,       31, "DestroySelf",       nullptr},
    {CommandType::Sacrifice,         32, "Sacrifice",         "RULEUCC_Sacrifice"},
    {CommandType::Pause,             33, "Pause",             nullptr},
    {CommandType::Overcharge,        34, "OverCharge",        "RULEUCC_Overcharge"},
    {CommandType::AggressiveMove,    35, "AggressiveMove",    nullptr},
    {CommandType::AssistMove,        37, "AssistMove",        nullptr},
    {CommandType::Dock,              39, "Dock",              nullptr},
};

/// The caps that are not an order our sim can carry out. `command` is what
/// retail's mapping answers for them.
struct RefusedOrder {
    const char* cap;
    const char* command;
    const char* reason;
};

inline constexpr RefusedOrder kRefusedOrders[] = {
    {"RULEUCC_RetaliateToggle", "None", "a mode; the panel sets it with SetFireState"},
    {"RULEUCC_Pause", "Pause", "the panel sets it with SetPaused, at once and not in turn"},
    {"RULEUCC_Dock", "None", "issued by IssueDockCommand, which chooses the pads itself"},
    {"RULEUCC_SpecialAction", "SpecialAction", "the sim has no such command"},
};

constexpr const CommandName* find_command_by_cap(std::string_view cap) {
    for (const auto& c : kCommandNames)
        if (c.cap && cap == c.cap) return &c;
    return nullptr;
}

/// What a queued order is called where scripts look at a queue. The order alone
/// decides, not its type: one given in formation has a name of its own, and an
/// upgrade of the commander is retail's Script order with a task's name on it.
inline CommandName describe_command(const UnitCommand& cmd) {
    if (cmd.type == CommandType::Enhance)
        return {cmd.type, 28, "Script", "RULEUCC_Script"};
    if (!cmd.formation_name.empty()) switch (cmd.type) {
        case CommandType::Move:
            if (!cmd.in_formation) break;
            return {cmd.type, 4, "FormMove", nullptr};
        case CommandType::Attack: return {cmd.type, 11, "FormAttack", nullptr};
        case CommandType::Patrol: return {cmd.type, 18, "FormPatrol", nullptr};
        case CommandType::AggressiveMove:
            if (!cmd.in_formation) break;
            return {cmd.type, 36, "FormAggressiveMove", nullptr};
        default: break;
    }
    for (const auto& c : kCommandNames)
        if (c.type == cmd.type) return c;
    return {cmd.type, 0, "None", nullptr};
}

constexpr const CommandName* find_command_by_name(std::string_view command) {
    for (const auto& c : kCommandNames)
        if (command == c.command) return &c;
    return nullptr;
}

constexpr const RefusedOrder* find_refused_order(std::string_view cap) {
    for (const auto& r : kRefusedOrders)
        if (cap == r.cap) return &r;
    return nullptr;
}

} // namespace osc::sim
