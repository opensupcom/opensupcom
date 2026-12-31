#include "app/replay_file.hpp"

#include "core/byte_reader.hpp"
#include "core/byte_writer.hpp"
#include "sim/command_codec.hpp"

#include <spdlog/fmt/fmt.h>

#include <algorithm>
#include <utility>

namespace osc {
namespace {

constexpr std::string_view kMagic = "OSCR";

enum class Record : u8 { Input = 1, Checksum = 2, End = 3 };

void put_i32(std::vector<u8>& b, i32 v) { put_u32(b, static_cast<u32>(v)); }

std::string read_str(ByteReader& r) { return r.read_text(r.read_u32()); }

/// `count` of them, each of at least `smallest` bytes. They come one by one, so that a number that
/// is not true makes no room for so many.
template <typename T, typename Read>
bool read_list(ByteReader& r, std::vector<T>& list, size_t smallest, Read&& read) {
    const u32 count = r.read_u32();
    if (!r.can_hold(count, smallest)) return false;
    for (u32 i = 0; i < count; ++i) {
        T one{};
        if (!read(one)) return false;
        list.push_back(std::move(one));
    }
    return r.ok();
}

// Each `const auto& [...]` below names all fields of its struct: with another one it does not
// compile, and nothing that a match begins with can be forgotten here.

void put_option(std::vector<u8>& b, const std::string& key, const lua::GameOptionValue& value) {
    const auto& [type, string, number, boolean, table] = value;
    put_str(b, key);
    put_u8(b, static_cast<u8>(type));
    switch (type) {
    case lua::GameOptionValue::Type::String: return put_str(b, string);
    case lua::GameOptionValue::Type::Number: return put_f64(b, number);
    case lua::GameOptionValue::Type::Boolean: return put_u8(b, boolean);
    case lua::GameOptionValue::Type::Table: return lua::write_lua_value(b, table);
    }
}

bool read_option(ByteReader& r, std::string& key, lua::GameOptionValue& value) {
    key = read_str(r);
    value.type = static_cast<lua::GameOptionValue::Type>(r.read_u8());
    switch (value.type) {
    case lua::GameOptionValue::Type::String: value.string_value = read_str(r); return r.ok();
    case lua::GameOptionValue::Type::Number: value.number_value = r.read_f64(); return r.ok();
    case lua::GameOptionValue::Type::Boolean: value.bool_value = r.read_u8() != 0; return r.ok();
    case lua::GameOptionValue::Type::Table: return lua::read_lua_value(r, value.table_value);
    }
    return false;
}

void put_army(std::vector<u8>& b, const lua::ArmySlotConfig& army) {
    const auto& [configured, human, faction, team, slot, player_color, army_color, handicap,
                 ai_personality, player_name, army_name, others] = army;
    put_u8(b, configured);
    put_u8(b, human);
    for (const int number : {faction, team, slot, player_color, army_color, handicap}) put_i32(b, number);
    for (const auto& text : {ai_personality, player_name, army_name}) put_str(b, text);
    lua::write_lua_value(b, others);
}

bool read_army(ByteReader& r, lua::ArmySlotConfig& army) {
    army.configured = r.read_u8() != 0;
    army.human = r.read_u8() != 0;
    for (int* number : {&army.faction, &army.team, &army.slot, &army.player_color, &army.army_color,
                        &army.handicap})
        *number = r.read_i32();
    for (std::string* text : {&army.ai_personality, &army.player_name, &army.army_name})
        *text = read_str(r);
    return lua::read_lua_value(r, army.others);
}

void put_config(std::vector<u8>& b, const lua::SessionConfig& config) {
    const auto& [scenario, mission, options, slots, ai_armies, ai_personality, max_armies] = config;
    put_str(b, scenario);
    put_u8(b, mission.has_value());
    if (mission) lua::write_lua_value(b, *mission);

    const auto& [configured, values, restricted_categories] = options;
    put_u8(b, configured);
    put_u32(b, static_cast<u32>(values.size()));
    for (const auto& [key, value] : values) put_option(b, key, value);
    put_u32(b, static_cast<u32>(restricted_categories.size()));
    for (const auto& category : restricted_categories) put_str(b, category);

    put_u32(b, static_cast<u32>(slots.size()));
    for (const auto& army : slots) put_army(b, army);
    put_u32(b, static_cast<u32>(ai_armies.size()));
    for (const int army : ai_armies) put_i32(b, army);
    put_str(b, ai_personality);
    put_i32(b, max_armies);
}

bool read_config(ByteReader& r, lua::SessionConfig& config) {
    config.scenario = read_str(r);
    if (r.read_u8() != 0 && !lua::read_lua_value(r, config.mission.emplace())) return false;

    config.options.configured = r.read_u8() != 0;
    const bool read =
        read_list(r, config.options.values, 4 + 1 + 1,
                  [&](auto& option) { return read_option(r, option.first, option.second); }) &&
        read_list(r, config.options.restricted_categories, 4,
                  [&](std::string& category) { return category = read_str(r), r.ok(); }) &&
        read_list(r, config.slots, 2 + 6 * 4 + 3 * 4 + 1,
                  [&](lua::ArmySlotConfig& army) { return read_army(r, army); }) &&
        read_list(r, config.ai_armies, 4, [&](int& army) { return army = r.read_i32(), r.ok(); });
    config.ai_personality = read_str(r);
    config.max_armies = r.read_i32();
    return read && r.ok();
}

bool read_head(ByteReader& r, ReplayHead& head) {
    head.version = read_str(r);
    head.commit = read_str(r);
    head.faf = r.read_u8() != 0;
    head.game = read_str(r);
    for (u32* number : {&head.scripts, &head.map, &head.seed, &head.players, &head.ticks_between_collections})
        *number = r.read_u32();
    return read_config(r, head.config) && head.ticks_between_collections > 0;
}

std::vector<u8> record(Record kind, u32 tick, const std::vector<u8>& body) {
    std::vector<u8> b;
    put_u8(b, static_cast<u8>(kind));
    put_u32(b, tick);
    put_u32(b, static_cast<u32>(body.size()));
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

/// False at the end, and where the file makes no sense any more.
bool read_record(ByteReader& r, Replay& replay) {
    const auto kind = static_cast<Record>(r.read_u8());
    const u32 tick = r.read_u32();
    const u32 length = r.read_u32();
    if (!r.ok() || length > r.remaining()) return false;
    const size_t end = r.position() + length;

    // A checksum comes on its tick, and everything else between two of them.
    const u64 next = replay.checksums.size() * u64{kTicksPerChecksum};
    if (kind == Record::Checksum ? tick != next : tick < replay.last_tick || tick >= next) return false;

    switch (kind) {
    case Record::Input: {
        Replay::Input one{tick, {}};
        if (!sim::read_input(r, one.input) || r.position() != end) return false;
        replay.inputs.push_back(std::move(one));
        break;
    }
    case Record::Checksum: {
        sim::SyncParts parts;
        for (u32& part : parts.of) part = r.read_u32();
        if (!r.ok() || r.position() != end) return false;
        replay.checksums.push_back(parts);
        break;
    }
    case Record::End: {
        const u8 why = r.read_u8();
        if (!r.ok() || r.position() != end || why < 1 || why > 2) return false;
        replay.end = static_cast<Replay::End>(why);
        break;
    }
    default: return false;
    }
    replay.last_tick = tick;
    return kind != Record::End;
}

} // namespace

std::vector<u8> replay_head(const ReplayHead& head) {
    const auto& [version, commit, faf, game, scripts, map, seed, players, ticks_between_collections,
                 config] = head;
    std::vector<u8> body;
    put_str(body, version);
    put_str(body, commit);
    put_u8(body, faf);
    put_str(body, game);
    for (const u32 number : {scripts, map, seed, players, ticks_between_collections}) put_u32(body, number);
    put_config(body, config);

    std::vector<u8> b(kMagic.begin(), kMagic.end());
    put_u32(b, kReplayFormat);
    put_u32(b, static_cast<u32>(body.size()));
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

std::vector<u8> replay_input(u32 tick, const sim::SimInput& input) {
    std::vector<u8> body;
    sim::write_input(body, input);
    return record(Record::Input, tick, body);
}

std::vector<u8> replay_checksum(u32 tick, const sim::SyncParts& parts) {
    std::vector<u8> body;
    for (const u32 part : parts.of) put_u32(body, part);
    return record(Record::Checksum, tick, body);
}

std::vector<u8> replay_end(u32 tick, Replay::End end) {
    return record(Record::End, tick, {static_cast<u8>(end)});
}

Result<Replay> read_replay(const std::vector<u8>& bytes, std::string_view name) {
    ByteReader r(bytes);
    if (r.read_text(kMagic.size()) != kMagic)
        return Error(fmt::format("{} is no replay of OpenSupcom", name));
    const u32 format = r.read_u32();
    if (r.ok() && format != kReplayFormat)
        return Error(fmt::format("{} is a replay of format {}, and this version of OpenSupcom knows format {}",
                                 name, format, kReplayFormat));
    const u32 length = r.read_u32();
    const size_t end = r.position() + std::min<size_t>(length, r.remaining());
    Replay replay;
    if (!r.ok() || !read_head(r, replay.head) || r.position() != end)
        return Error(fmt::format("{} is damaged: how the match begins cannot be read", name));
    while (read_record(r, replay)) {}
    return replay;
}

} // namespace osc
