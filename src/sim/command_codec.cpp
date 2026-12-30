#include "sim/command_codec.hpp"

#include <cmath>
#include <cstring>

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
        return true;
    }
    return false;
}

} // namespace

void put_u8(std::vector<u8>& b, u8 v) { b.push_back(v); }
void put_u32(std::vector<u8>& b, u32 v) {
    b.push_back(static_cast<u8>(v & 0xFF));
    b.push_back(static_cast<u8>((v >> 8) & 0xFF));
    b.push_back(static_cast<u8>((v >> 16) & 0xFF));
    b.push_back(static_cast<u8>((v >> 24) & 0xFF));
}
void put_f32(std::vector<u8>& b, f32 v) {
    u32 bits;
    std::memcpy(&bits, &v, sizeof(bits));
    put_u32(b, bits);
}
void put_str(std::vector<u8>& b, const std::string& s) {
    put_u32(b, static_cast<u32>(s.size()));
    b.insert(b.end(), s.begin(), s.end());
}

void write_command(std::vector<u8>& b, const ScheduledCommand& c,
                   CommandLayout layout) {
    put_u32(b, c.exec_tick);
    put_u32(b, c.source);
    put_u8(b, static_cast<u8>((c.clear_existing ? 1 : 0) | (c.command.for_products ? 2 : 0) |
                              (c.command.blip != 0 ? 4 : 0) | (c.command.in_formation ? 8 : 0) |
                              (c.count != 1 ? 16 : 0)));
    put_u8(b, static_cast<u8>(c.command.type));
    put_f32(b, c.command.target_pos.x);
    put_f32(b, c.command.target_pos.y);
    put_f32(b, c.command.target_pos.z);
    put_u32(b, c.command.target_id);
    put_u32(b, c.command.command_id);
    if (c.count != 1) put_u32(b, c.count);
    // One text per order: a script order names no blueprint.
    put_str(b, c.command.type == CommandType::Script ? c.command.script_params
                                                     : c.command.blueprint_id);
    if (layout == CommandLayout::WithFormation) {
        put_str(b, c.command.formation_name);
        put_f32(b, c.command.formation_heading);
    }
    put_u32(b, static_cast<u32>(c.unit_ids.size()));
    for (u32 id : c.unit_ids) put_u32(b, id);
}

bool read_command(ByteReader& r, ScheduledCommand& c, CommandLayout layout) {
    c.exec_tick = r.read_u32();
    c.source = r.read_u32();
    const u8 how = r.read_u8();
    c.clear_existing = (how & 1) != 0;
    c.command.for_products = (how & 2) != 0;
    c.command.in_formation = (how & 8) != 0;
    c.command.type = static_cast<CommandType>(r.read_u8());
    auto& pos = c.command.target_pos;
    pos.x = r.read_f32();
    pos.y = r.read_f32();
    pos.z = r.read_f32();
    c.command.target_id = r.read_u32();
    c.command.blip = (how & 4) != 0 ? c.command.target_id : 0;
    c.command.command_id = r.read_u32();
    c.count = (how & 16) != 0 ? r.read_u32() : 1;
    (c.command.type == CommandType::Script ? c.command.script_params
                                           : c.command.blueprint_id) =
        r.read_text(r.read_u32());
    if (layout == CommandLayout::WithFormation) {
        c.command.formation_name = r.read_text(r.read_u32());
        c.command.formation_heading = r.read_f32();
    }
    const u32 units = r.read_u32();
    if (!r.ok() || !r.can_hold(units, sizeof(u32)) || c.count > kMostAtOnce ||
        !is_command_type(c.command.type) || !std::isfinite(pos.x) ||
        !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
        !std::isfinite(c.command.formation_heading))
        return false;
    c.unit_ids.resize(units);
    for (u32& id : c.unit_ids) id = r.read_u32();
    return true;
}

} // namespace osc::sim
