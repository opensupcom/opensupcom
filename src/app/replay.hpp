#pragma once

#include "app/replay_file.hpp"
#include "core/result.hpp"
#include "sim/match_recorder.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osc::cli {
class CommandLine;
}
namespace osc::sim {
class SimState;
}

namespace osc {

struct BootContext;

/// Writes a match into a file as it is played, so that the file is good up to there whatever ends
/// the program. Its end is that of the match.
class ReplayRecorder final : public sim::MatchRecorder {
public:
    /// Over the file that is there. `sim` has begun and played no tick yet.
    ReplayRecorder(const std::filesystem::path& file, const ReplayHead& head, const sim::SimState& sim);
    ~ReplayRecorder() override;

    void sent(u32 tick, const sim::SimInput& input) override;
    void ticked(const sim::SimState& sim) override;
    void left() override { left_ = true; }
    /// Not over its own file, and with an end, as if the player had left here.
    bool copy_to(const std::filesystem::path& file) const override;

private:
    struct File;
    void write(const std::vector<u8>& bytes);

    std::unique_ptr<File> file_;
    u32 last_tick_ = 0;
    bool game_over_ = false;
    bool left_ = false;
};

/// Plays a match from its recording. The match has been started by start_sim, from the same.
class ReplayPlayer {
public:
    explicit ReplayPlayer(Replay replay) : replay_(std::move(replay)) {}
    const ReplayHead& head() const { return replay_.head; }

    /// What the players had sent before the next tick, and that tick.
    void tick(sim::SimState& sim);
    /// Nothing more was recorded.
    bool over(const sim::SimState& sim) const;
    /// The first tick with another checksum: from there, or up to nine ticks before, it is not the
    /// match any more that was recorded.
    std::optional<u32> parted() const { return parted_; }
    /// When, and which parts of the match differed there: for whoever looks for the reason.
    std::string how_it_parted() const;
    /// One or the other: there is no further tick.
    bool finished(const sim::SimState& sim) const { return parted_ || over(sim); }
    /// How it ended, for the log.
    void log_end(const sim::SimState& sim) const;

private:
    void compare(const sim::SimState& sim);

    const Replay replay_;
    size_t next_input_ = 0;
    std::optional<u32> parted_;
    std::vector<const char*> other_, same_; ///< the parts of the match, when it has parted
    bool scripts_agreed_ = true;            ///< at the last checksum
};

/// The recordings that a window plays.
struct ReplayScreen {
    std::optional<Replay> asked;          ///< by LaunchReplaySession; the frame loop starts it
    std::unique_ptr<ReplayPlayer> player; ///< of the match on the screen, null when that is no replay
};
/// That of the match on the screen, or null.
ReplayPlayer* replay_on_screen(const BootContext& ctx);

/// LaunchReplaySession: reads the file, for the frame loop to start. What the player reads if it
/// cannot be played, and "" if it can.
std::string ask_for_replay(const BootContext& ctx, const std::string& file);

/// What the player reads when the match on the screen has become another one than the recorded.
std::string why_it_parted(const BootContext& ctx, const ReplayPlayer& player);

/// How a match begins that is to be recorded; the seed is that of `sim`.
ReplayHead head_of_match(const BootContext& ctx, const lua::SessionConfig& config, u32 players,
                         const sim::SimState& sim);

/// Why a match cannot be played here at all: the other game or its map is missing. "" if it can.
std::string what_is_missing(const BootContext& ctx, const ReplayHead& recorded);

/// What the recording was made with and is not the same here: sentences, each with a space before
/// it, or "".
std::string what_is_different(const ReplayHead& recorded, const ReplayHead& here);

/// Records the match that has begun, if it is one to be recorded: into the file of --record, or, with
/// a window, into the profile's LastGame. A match on a LAN is not, because what its players send by
/// other ways than orders stays on their own machines.
void record_match(const BootContext& ctx, const lua::SessionConfig& config, u32 players);

/// The file of --record, "" without it.
std::string record_file(const cli::CommandLine& args);

/// The file of --replay, if it was asked for. False when it cannot be read; the log says why.
bool replay_from(const cli::CommandLine& args, std::optional<Replay>& replay);

/// --replay, when the match has begun: plays it to the end and compares. Returns the exit code.
int play_replay(const BootContext& ctx, const Replay& replay);

} // namespace osc
