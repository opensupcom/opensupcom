#include "sim/replay.hpp"

#include "sim/command_codec.hpp"

#include <algorithm>
#include <stdexcept>

namespace osc::sim {

namespace {

CommandLayout layout_of(u32 version) {
    return version >= 2 ? CommandLayout::WithFormation
                        : CommandLayout::WithoutFormation;
}

} // namespace

std::vector<u8> Replay::serialize() const {
    if (version != 1 && version != kVersion)
        throw std::invalid_argument("unsupported replay version");
    if (version == 1) {
        for (const auto &c : commands)
            if (!c.command.formation_name.empty() || c.command.formation_heading != 0)
                throw std::invalid_argument("replay v1 cannot represent formation orders");
    }
    std::vector<u8> b;
    b.push_back('O');
    b.push_back('S');
    b.push_back('C');
    b.push_back('R');
    put_u32(b, version);
    put_u32(b, final_tick);
    put_u32(b, command_delay);
    put_str(b, victory_condition);
    put_u32(b, static_cast<u32>(commands.size()));
    for (const auto& c : commands) write_command(b, c, layout_of(version));
    return b;
}

bool Replay::deserialize(const std::vector<u8>& bytes, Replay& out,
                         std::string_view name) {
    out = Replay{};
    ByteReader r(bytes);
    if (r.read_text(4) != "OSCR") {
        reject_file("Replay", name, "bad magic");
        return false;
    }
    Replay read;
    read.version = r.read_u32();
    if (!r.ok() || (read.version != 1 && read.version != kVersion)) {
        reject_file("Replay", name, "unsupported version {}", read.version);
        return false;
    }
    read.final_tick = r.read_u32();
    read.command_delay = r.read_u32();
    read.victory_condition = r.read_text(r.read_u32());
    const u32 count = r.read_u32();
    if (!r.ok() || !r.can_hold(count, kSmallestCommand)) {
        reject_file("Replay", name, "{} commands do not fit in {} bytes", count,
                    bytes.size());
        return false;
    }
    read.commands.resize(count);
    for (auto& c : read.commands) {
        if (!read_command(r, c, layout_of(read.version))) {
            reject_file("Replay", name, "command {} of {} is damaged",
                        &c - read.commands.data() + 1, count);
            return false;
        }
    }
    out = std::move(read);
    return true;
}

} // namespace osc::sim
