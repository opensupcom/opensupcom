#include "sim/command_codec.hpp"

#include <cmath>
#include <utility>

namespace osc::sim {

namespace {

/// No default, so the compiler points here when a command is added.
bool is_command_type(CommandType type) {
    switch (type) {
    case CommandType::Stop:
    case CommandType::Move:
    case CommandType::Attack:
    case CommandType::Guard:
    case CommandType::Patrol:
    case CommandType::BuildMobile:
    case CommandType::BuildFactory:
    case CommandType::Reclaim:
    case CommandType::Repair:
    case CommandType::Upgrade:
    case CommandType::Script:
    case CommandType::AggressiveMove:
    case CommandType::Capture:
    case CommandType::Dive:
    case CommandType::Enhance:
    case CommandType::TransportLoad:
    case CommandType::TransportUnload:
    case CommandType::Nuke:
    case CommandType::Tactical:
    case CommandType::Overcharge:
    case CommandType::Sacrifice:
    case CommandType::Teleport:
    case CommandType::Ferry:
    case CommandType::BuildSiloNuke:
    case CommandType::BuildSiloTactical:
    case CommandType::TransportReverseLoad:
    case CommandType::TransportUnloadSpecific:
    case CommandType::AssistMove:
    case CommandType::Dock:
    case CommandType::ChangeBuilds:
    case CommandType::Pause:
    case CommandType::SetTarget:
    case CommandType::Withdraw:
    case CommandType::AssistCommander:
    case CommandType::KillSelf:
    case CommandType::DestroySelf:
        return true;
    }
    return false;
}

void put_order(std::vector<u8>& b, const UnitCommand& command, bool clear_existing, u32 count) {
    put_u8(b, static_cast<u8>((clear_existing ? 1 : 0) | (command.for_products ? 2 : 0) |
                              (command.blip != 0 ? 4 : 0) | (command.in_formation ? 8 : 0) |
                              (count != 1 ? 16 : 0)));
    put_u8(b, static_cast<u8>(command.type));
    put_f32(b, command.target_pos.x);
    put_f32(b, command.target_pos.y);
    put_f32(b, command.target_pos.z);
    put_u32(b, command.target_id);
    put_u32(b, command.command_id);
    if (count != 1) put_u32(b, count);
    // One text per order: a script order names no blueprint.
    put_str(b, command.type == CommandType::Script ? command.script_params : command.blueprint_id);
    put_str(b, command.formation_name);
    put_f32(b, command.formation_heading);
}

bool read_order(ByteReader& r, UnitCommand& command, bool& clear_existing, u32& count) {
    const u8 how = r.read_u8();
    clear_existing = (how & 1) != 0;
    command.for_products = (how & 2) != 0;
    command.in_formation = (how & 8) != 0;
    command.type = static_cast<CommandType>(r.read_u8());
    auto& pos = command.target_pos;
    pos.x = r.read_f32();
    pos.y = r.read_f32();
    pos.z = r.read_f32();
    command.target_id = r.read_u32();
    command.blip = (how & 4) != 0 ? command.target_id : 0;
    command.command_id = r.read_u32();
    count = (how & 16) != 0 ? r.read_u32() : 1;
    (command.type == CommandType::Script ? command.script_params : command.blueprint_id) =
        r.read_text(r.read_u32());
    command.formation_name = r.read_text(r.read_u32());
    command.formation_heading = r.read_f32();
    return r.ok() && count <= kMostAtOnce && is_command_type(command.type) &&
           std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z) &&
           std::isfinite(command.formation_heading);
}

void put_units(std::vector<u8>& b, const std::vector<u32>& ids) {
    put_u32(b, static_cast<u32>(ids.size()));
    for (u32 id : ids) put_u32(b, id);
}

bool read_units(ByteReader& r, std::vector<u32>& ids) {
    const u32 count = r.read_u32();
    if (!r.ok() || !r.can_hold(count, sizeof(u32))) return false;
    ids.resize(count);
    for (u32& id : ids) id = r.read_u32();
    return true;
}

enum class Kind : u8 { Order = 1, Callback = 2, ProcessInfo = 3, Departure = 4 };

void put_what(std::vector<u8>& b, const SimInput::Order& order) {
    put_u8(b, static_cast<u8>(Kind::Order));
    put_order(b, order.command, order.clear_existing, order.count);
}
void put_what(std::vector<u8>& b, const SimInput::Callback& callback) {
    put_u8(b, static_cast<u8>(Kind::Callback));
    put_str(b, callback.name);
    lua::write_lua_value(b, callback.value);
}
void put_what(std::vector<u8>& b, const SimInput::ProcessInfo& info) {
    put_u8(b, static_cast<u8>(Kind::ProcessInfo));
    put_str(b, info.key);
    put_str(b, info.value);
}
void put_what(std::vector<u8>& b, const SimInput::Departure&) {
    put_u8(b, static_cast<u8>(Kind::Departure));
}

} // namespace

void write_command(std::vector<u8>& b, const ScheduledCommand& c) {
    put_u32(b, c.exec_tick);
    put_u32(b, c.source);
    put_order(b, c.command, c.clear_existing, c.count);
    put_units(b, c.unit_ids);
}

bool read_command(ByteReader& r, ScheduledCommand& c) {
    c.exec_tick = r.read_u32();
    c.source = r.read_u32();
    return read_order(r, c.command, c.clear_existing, c.count) && read_units(r, c.unit_ids);
}

void write_input(std::vector<u8>& b, const SimInput& input) {
    put_u32(b, input.source);
    put_units(b, input.unit_ids);
    std::visit([&](const auto& what) { put_what(b, what); }, input.what);
}

bool read_input(ByteReader& r, SimInput& input) {
    input.source = r.read_u32();
    if (!read_units(r, input.unit_ids)) return false;
    switch (static_cast<Kind>(r.read_u8())) {
    case Kind::Order: {
        SimInput::Order order;
        if (!read_order(r, order.command, order.clear_existing, order.count)) return false;
        input.what = std::move(order);
        return true;
    }
    case Kind::Callback: {
        SimInput::Callback callback;
        callback.name = r.read_text(r.read_u32());
        if (!lua::read_lua_value(r, callback.value)) return false;
        input.what = std::move(callback);
        return true;
    }
    case Kind::ProcessInfo: {
        SimInput::ProcessInfo info;
        info.key = r.read_text(r.read_u32());
        info.value = r.read_text(r.read_u32());
        input.what = std::move(info);
        return r.ok();
    }
    case Kind::Departure:
        input.what = SimInput::Departure{};
        return r.ok();
    }
    return false;
}

} // namespace osc::sim
