#include "app/replay.hpp"

#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "core/game_profile.hpp"
#include "core/log.hpp"
#include "core/profiler.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/mp_net_state.hpp"
#include "lua/sync_channel.hpp"
#include "renderer/renderer.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string_view>

namespace osc {
namespace {

namespace fs = std::filesystem;

/// Of the names of these files and what is in them, in the order of the names.
u32 checksum_of(const vfs::VirtualFileSystem& vfs, std::string_view folder,
                std::initializer_list<std::string_view> endings, u32 so_far) {
    u32 h = so_far;
    const auto mix = [&h](u8 byte) { h = (h ^ byte) * 16777619u; }; // FNV-1a
    for (const auto ending : endings) {
        auto files = vfs.find_files(folder, ending);
        std::sort(files.begin(), files.end());
        for (const auto& file : files) {
            for (const char c : file) mix(static_cast<u8>(c));
            const u32 crc = vfs.checksum(file).value_or(0);
            for (int shift = 0; shift < 32; shift += 8) mix(static_cast<u8>(crc >> shift));
        }
    }
    return h;
}

constexpr u32 kNoFiles = 2166136261u;

/// What the simulation of any match reads: scripts, blueprints, bones and animations. Not the texts
/// of a language, nor the maps and mods that are there and have no part in the match.
u32 scripts_checksum(const vfs::VirtualFileSystem& vfs) {
    static u64 generation = 0;
    static u32 known = 0;
    if (known == 0 || generation != vfs.generation()) {
        generation = vfs.generation();
        known = kNoFiles;
        for (const char* folder : {"/lua", "/schook", "/effects", "/env", "/meshes", "/projectiles",
                                   "/props", "/units"})
            known = checksum_of(vfs, folder, {"*.lua", "*.bp", "*.scm", "*.sca"}, known);
    }
    return known;
}

u32 map_checksum(const vfs::VirtualFileSystem& vfs, const std::string& scenario) {
    return checksum_of(vfs, scenario.substr(0, scenario.rfind('/')), {"*.lua", "*.scmap"}, kNoFiles);
}

std::string time_of(u32 tick) {
    const u32 seconds = static_cast<u32>(tick * sim::SimState::SECONDS_PER_TICK);
    return fmt::format("{}:{:02}", seconds / 60, seconds % 60);
}

std::string name_of(const ReplayHead& head) {
    return fmt::format("OpenSupcom {} ({})", head.version, head.commit.substr(0, 8));
}

} // namespace

// -- Recording --

struct ReplayRecorder::File {
    fs::path path;
    std::ofstream out;
    size_t bytes = 0, inputs = 0;
};

ReplayRecorder::ReplayRecorder(const fs::path& file, const ReplayHead& head, const sim::SimState& sim)
    : file_(std::make_unique<File>()) {
    std::error_code ec; // the file says it, if there is no folder
    if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
    file_->path = file;
    file_->out.open(file, std::ios::binary | std::ios::trunc);
    write(replay_head(head));
    ticked(sim);
    if (file_) spdlog::info("The match is written down in {}", file.string());
}

ReplayRecorder::~ReplayRecorder() {
    write(replay_end(last_tick_, game_over_ ? Replay::End::GameOver : Replay::End::Left));
    if (file_)
        spdlog::info("The match is in {}: {} ticks, {} inputs, {} bytes", file_->path.string(), last_tick_,
                     file_->inputs, file_->bytes);
}

void ReplayRecorder::write(const std::vector<u8>& bytes) {
    if (!file_) return;
    PROFILE_ZONE("Replay::write");
    file_->out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file_->out.flush(); // to the system, which has it also when this program crashes
    file_->bytes += bytes.size();
    if (file_->out) return;
    spdlog::warn("The match goes on, but it cannot be written down any more: {} takes nothing",
                 file_->path.string());
    file_.reset();
}

void ReplayRecorder::sent(u32 tick, const sim::SimInput& input) {
    if (!file_ || left_) return;
    ++file_->inputs;
    write(replay_input(tick, input));
}

void ReplayRecorder::ticked(const sim::SimState& sim) {
    if (left_) return;
    last_tick_ = sim.tick_count();
    game_over_ = sim.game_ended();
    if (!file_ || last_tick_ % kTicksPerChecksum != 0) return;
    PROFILE_ZONE("Replay::checksum");
    write(replay_checksum(last_tick_, sim.compute_sync_parts()));
}

bool ReplayRecorder::copy_to(const fs::path& file) const {
    if (!file_) return false;
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    if (fs::equivalent(file_->path, file, ec)) return false;
    if (!fs::copy_file(file_->path, file, fs::copy_options::overwrite_existing, ec)) {
        spdlog::warn("The match cannot be copied to {}: {}", file.string(), ec.message());
        return false;
    }
    const auto end = replay_end(last_tick_, game_over_ ? Replay::End::GameOver : Replay::End::Left);
    std::ofstream out(file, std::ios::binary | std::ios::app);
    out.write(reinterpret_cast<const char*>(end.data()), static_cast<std::streamsize>(end.size()));
    out.flush();
    if (out) spdlog::info("The match up to tick {} is in {} as well", last_tick_, file.string());
    return out.good();
}

ReplayHead head_of_match(const BootContext& ctx, const lua::SessionConfig& config, u32 players,
                         const sim::SimState& sim) {
    const auto begin = std::chrono::steady_clock::now();
    ReplayHead head;
    head.version = log::version();
    head.commit = log::build_stamp();
    head.faf = game_profile() == GameProfile::FafExe;
    head.game = ctx.game;
    head.scripts = scripts_checksum(ctx.vfs);
    const auto between = std::chrono::steady_clock::now();
    head.map = map_checksum(ctx.vfs, config.scenario);
    head.seed = sim.seed();
    head.players = players;
    head.ticks_between_collections = sim.ticks_between_collections();
    head.config = config;
    using ms = std::chrono::duration<double, std::milli>;
    spdlog::info("Checksum of the scripts and blueprints {:08x} ({:.0f} ms), of the map {:08x} ({:.0f} ms)",
                 head.scripts, ms(between - begin).count(), head.map,
                 ms(std::chrono::steady_clock::now() - between).count());
    return head;
}

void record_match(const BootContext& ctx, const lua::SessionConfig& config, u32 players) {
    fs::path file = ctx.record_file;
    // The original asks the table that it was started with, and SinglePlayerLaunch.lua says
    // createReplay = false for a mission (exe 0x00892bb8, 0x00891d22).
    if (file.empty() && !renderer::is_headless() && !config.mission)
        file = lua::last_replay_file(ctx.ui_lua_state.raw());
    if (file.empty()) return;
    if (lua::mp_net_state().transport_ready) {
        spdlog::info("A match on a LAN is not written down");
        return;
    }
    auto& sim = *ctx.sim_state;
    sim.set_recorder(std::make_unique<ReplayRecorder>(file, head_of_match(ctx, config, players, sim), sim));
}

std::string record_file(const cli::CommandLine& args) { return args.text("--record"); }

// -- Playing --

namespace {

/// What whoever reads the log calls each part of a match.
constexpr std::array<const char*, sim::SyncParts::Count> kPartNames = {
    "chance and what was made",
    "mass and energy",
    "places and health",
    "orders",
    "weapons",
    "scripts",
};

} // namespace

void ReplayPlayer::compare(const sim::SimState& sim) {
    const u32 tick = sim.tick_count();
    if (parted_ || tick % kTicksPerChecksum != 0) return;
    const size_t at = tick / kTicksPerChecksum;
    if (at >= replay_.checksums.size()) return;
    const sim::SyncParts here = sim.compute_sync_parts(), &recorded = replay_.checksums[at];
    const bool scripts_agree = here.of[sim::SyncParts::Scripts] == recorded.of[sim::SyncParts::Scripts];
    if (here.together() != recorded.together()) {
        parted_ = tick;
        for (size_t part = 0; part < sim::SyncParts::Count; ++part) {
            // Who watches another army than the player did has other threads all the time.
            if (part == sim::SyncParts::Scripts && !scripts_agreed_) continue;
            (here.of[part] == recorded.of[part] ? same_ : other_).push_back(kPartNames[part]);
        }
    }
    scripts_agreed_ = scripts_agree;
}

void ReplayPlayer::tick(sim::SimState& sim) {
    if (sim.tick_count() == 0) compare(sim);
    for (; next_input_ < replay_.inputs.size() && replay_.inputs[next_input_].tick <= sim.tick_count();
         ++next_input_)
        sim.take_input(replay_.inputs[next_input_].input);
    sim.tick();
    compare(sim);
}

std::string ReplayPlayer::how_it_parted() const {
    if (!parted_) return "";
    std::string text =
        fmt::format("From tick {} on ({}) this is not the match that was recorded", *parted_, time_of(*parted_));
    if (*parted_ > 0) text += fmt::format(", and at tick {} it still was", *parted_ - kTicksPerChecksum);
    text += fmt::format(". What differs: {}.", fmt::join(other_, ", "));
    if (!same_.empty()) text += fmt::format(" What is still the same: {}.", fmt::join(same_, ", "));
    return text;
}

bool ReplayPlayer::over(const sim::SimState& sim) const { return sim.tick_count() >= replay_.last_tick; }

void ReplayPlayer::log_end(const sim::SimState& sim) const {
    if (parted_)
        spdlog::error("{}", how_it_parted());
    else if (over(sim))
        spdlog::info("The replay is the match that was recorded, to its last tick {} ({}): {} inputs, {} "
                     "checksums. {}",
                     replay_.last_tick, time_of(replay_.last_tick), replay_.inputs.size(),
                     replay_.checksums.size(),
                     replay_.end == Replay::End::GameOver ? "The game was over."
                     : replay_.end == Replay::End::Left   ? "The player left."
                                                          : "The recording breaks off there.");
    else
        spdlog::info("The replay is the match that was recorded, and ends at tick {} of {}", sim.tick_count(),
                     replay_.last_tick);
}

std::string what_is_missing(const BootContext& ctx, const ReplayHead& recorded) {
    if (recorded.faf != (game_profile() == GameProfile::FafExe))
        return fmt::format("it was played with {}, and this is {}", recorded.game, ctx.game);
    if (!ctx.vfs.file_exists(recorded.config.scenario))
        return fmt::format("its map {} is not there", recorded.config.scenario);
    return "";
}

std::string what_is_different(const ReplayHead& recorded, const ReplayHead& here) {
    std::string what;
    if (recorded.version != here.version || recorded.commit != here.commit)
        what += fmt::format(" It was recorded with {}, and this is {}.", name_of(recorded), name_of(here));
    if (recorded.game != here.game)
        what += fmt::format(" It was played with {}, and this is {}.", recorded.game, here.game);
    else if (recorded.scripts != here.scripts)
        what += fmt::format(" Scripts or blueprints of {} are not the same here.", here.game);
    if (recorded.map != here.map) what += " The map is not the same here.";
    return what;
}

/// `name` is what the errors call it.
static Result<Replay> open_replay(const fs::path& file, const std::string& name) {
    std::ifstream in(file, std::ios::binary);
    const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!in) return Error(name + " cannot be opened");
    return read_replay(bytes, name);
}

bool replay_from(const cli::CommandLine& args, std::optional<Replay>& replay) {
    const std::string file = args.text("--replay");
    if (file.empty()) return true;
    auto read = open_replay(file, file);
    if (!read) {
        spdlog::error("The replay cannot be played: {}", read.error().message);
        return false;
    }
    replay = std::move(read.value());
    return true;
}

ReplayPlayer* replay_on_screen(const BootContext& ctx) {
    return ctx.replays ? ctx.replays->player.get() : nullptr;
}

std::string ask_for_replay(const BootContext& ctx, const std::string& file) {
    if (!ctx.replays) return "Without a window there are no replays";
    const std::string name = fs::path(file).stem().string();
    auto read = open_replay(file, name);
    if (!read) return read.error().message + ".";
    if (const auto missing = what_is_missing(ctx, read.value().head); !missing.empty())
        return fmt::format("{} cannot be played: {}.", name, missing);
    spdlog::info("The replay {} is asked for", file);
    ctx.replays->asked = std::move(read.value());
    return "";
}

std::string why_it_parted(const BootContext& ctx, const ReplayPlayer& player) {
    const auto different = what_is_different(
        player.head(), head_of_match(ctx, player.head().config, player.head().players, *ctx.sim_state));
    return fmt::format("The replay stops here, at {}, because from now on it would be another match.{}",
                       time_of(player.parted().value_or(0)),
                       different.empty() ? " That is a fault of OpenSupcom." : different);
}

int play_replay(const BootContext& ctx, const Replay& replay) {
    auto& sim = *ctx.sim_state;
    const auto different = what_is_different(
        replay.head, head_of_match(ctx, replay.head.config, replay.head.players, sim));
    if (!different.empty()) spdlog::warn("This may become another match.{}", different);

    ReplayPlayer player(replay);
    while (!player.over(sim) && !player.parted()) {
        player.tick(sim);
        // Nobody looks, but the scripts' table for the interface has to be emptied.
        lua::reset_sync(ctx.sim_lua_state->raw());
    }
    player.log_end(sim);
    if (!player.parted()) return 0;
    spdlog::error("{}", why_it_parted(ctx, player));
    return 1;
}

} // namespace osc
