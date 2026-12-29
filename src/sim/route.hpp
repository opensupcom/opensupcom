#pragma once

#include "core/math_types.hpp"
#include "core/types.hpp"
#include "map/footprint.hpp"
#include "map/path_search.hpp"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace osc::sim {

class SimState;
class Unit;

/// How a unit on the ground or the water follows its path (CAiPathNavigator). Addresses are
/// those of FAF's ForgedAlliance.exe; SupremeCommander.exe has the same code 0x6ad0 further on.
/// The path comes from the army's queue, a tick or more after it is asked for. Its entries may
/// lie far apart, so once a tick the unit looks for the furthest one it can reach in a straight
/// line. In formation only the leader searches, and the others make for their slots. Units in
/// the way are not part of a path; they are seen on the way, and the path round them starts
/// from there.
class Route {
public:
    explicit Route(const Unit& unit);
    ~Route();
    Route(const Route&) = delete;
    Route& operator=(const Route&) = delete;

    /// Go there. Nothing happens if it is on its way there already. Ours: it follows the old
    /// path until the new one is there; the original stands still.
    void go(SimState& sim, map::Ogrid goal);
    void stop();
    /// Go there behind a leader: no search is made (0x005b41b0, 0x005b4ab0).
    void go_behind(SimState& sim, map::Ogrid goal, u32 leader);
    /// The goal is one of a formation, and this unit leads it.
    void lead_formation() { in_formation_ = true, leader_ = unit_id(); }
    /// After either: stand for so many ticks before anything else (0x005b4670).
    void wait_first(u32 ticks);
    /// In formation, once a tick before update(): who leads now, 0 for nobody
    /// (0x005b51af); where the unit's own slot is; whether the leader has no way
    /// yet.
    void follow(u32 leader, const std::optional<Vector3>& slot, bool leader_waits) {
        told_ = {leader, slot, leader_waits};
    }
    bool in_formation() const { return in_formation_; }
    bool behind() const { return in_formation_ && leader_ != unit_id(); }
    /// Where its slot was when it last looked, if it is making for it.
    const std::optional<Vector3>& slot() const { return slot_; }
    /// It has not set out, or waits for its first path.
    bool thinking() const { return state_ == State::Waiting; }

    /// Once a tick, before the unit moves (0x005ae2d0).
    void update(SimState& sim);
    /// Something pushed it off its way (0x5a3b50 and the like). Not while it waits for its
    /// leader to have one (0x5a3e83; exe 0x005a98f0, 0x005aa953): it would look for a way
    /// round before it looks at its leader again, and wait for good.
    void interrupt() { interrupted_ = interrupted_ || !leader_waits_; }

    /// It has somewhere to go, or waits to hear.
    bool active() const { return state_ != State::Idle; }
    /// The order has ended without the unit standing on its goal.
    bool gave_up() const { return gave_up_; }

    /// The ogrid to steer for now; nothing while it waits where it is.
    std::optional<map::Ogrid> target() const;
    bool target_is_goal() const { return target_ == goal_; }
    map::Ogrid goal() const { return goal_; }

    /// Where its searches may go: within the playable area, for a unit that is
    /// inside it (0x005b0cf0..0x005b0db2).
    static map::PathRect bounds(const SimState& sim, const Unit& unit);

    const std::vector<map::PathCell>& path() const { return path_; }
    u32 requests() const { return requests_; }
    /// No way leads from where it stands to that goal: it has asked, and nothing has opened
    /// since.
    bool no_way_to(const SimState& sim, map::Ogrid goal) const;
    /// What the search answered last, and how many answers there have been. A path
    /// may be put together of several, with a joint where one ended short: from
    /// there the unit looks again.
    const std::vector<map::PathCell>& last_answer() const { return answer_; }
    u32 answers() const { return answers_; }

private:
    friend class SimState; // the sync digest
    enum class State : u8 {
        Idle,      // there, or done trying
        Waiting,   // for the first path
        Repathing, // for a way round, or for the time to ask for one
        Following,
    };
    /// Which units a search and a look ahead go round.
    enum class Heed : u8 {
        None = 0,     // an ordinary search
        Standing = 2, // those that have not moved since the last tick
        All = 3,
    };

    class Finder;

    void request(SimState& sim, Heed heed);  // 0x005adfe0
    void repath(SimState& sim, Heed heed);   // 0x005aec70
    void answer(const std::vector<map::PathCell>& found); // 0x005aeeb0
    bool skip_ahead(SimState& sim);          // 0x005af7e0
    int straight_run(SimState& sim);         // 0x005af360
    void ask(SimState& sim, map::Ogrid goal, Heed heed);
    void set_target(size_t entry);           // 0x005af6d0
    void drop(size_t entries);               // 0x005ad830
    /// The part of update() for who goes behind a leader (0x005ae652..0x005aeadb).
    /// True if that is all for this tick.
    bool to_slot(SimState& sim);
    void own_way(SimState& sim); // it asks for a path like anybody else
    void leave_formation();
    void finish(bool there);

    bool can_walk(SimState& sim, map::Ogrid from, map::Ogrid to) const; // 0x005af4e0
    bool clear_way_to(SimState& sim, map::Ogrid to) const;              // 0x005af5b0
    bool clear_between(SimState& sim, map::Ogrid from, map::Ogrid to) const; // 0x005af670

    const Unit& unit_;
    std::unique_ptr<Finder> finder_;
    State state_ = State::Idle;
    std::vector<map::PathCell> path_;
    map::Ogrid at_{};     // where the unit is
    map::Ogrid target_{}; // where it steers
    map::Ogrid goal_{};
    std::optional<map::Ogrid> next_goal_; // asked for while the queue still had the last one
    bool old_path_ = false; // `path_` leads to the goal before this one
    bool gave_up_ = false;
    /// From here to there the search found nothing nearer than where it began. An original
    /// that is told the same goal again makes the same search again (exe 0x005b4b9f).
    struct DeadEnd {
        map::Footprint body{};
        map::Ogrid from{-1, -1}, goal{-1, -1};
        map::PathRect bounds{};
        u64 openings = 0;
    } dead_end_;
    map::Ogrid blocked_at_{-1, -1}; // the entry the last failed repath was for
    int retries_ = 0;   // repaths that found nothing, three to
    int restarts_ = 0;  // a new start, of which there are three
    int retry_in_ = 0;  // ticks
    f32 progress_ = 0;  // look for the next entry when it is this near
    u32 last_look_ = 0; // tick
    int stood_ = 0;     // ticks on the very same spot
    bool start_clear_ = false; // it stood where it may stand, and nobody in it
    bool interrupted_ = false;
    bool heed_all_ = false;
    bool next_step_ = false; // the target is right beside it
    struct Told {
        u32 leader = 0;
        std::optional<Vector3> slot;
        bool leader_waits = false;
    };
    Told told_;                 // by follow(), last
    u32 unit_id() const;
    bool in_formation_ = false; // +0x90
    u32 leader_ = 0;            // who led when it last looked (+0x7c)
    bool leader_waits_ = false; // and stands until that one has a way (+0x91)
    std::optional<Vector3> slot_;   // +0x84, there if +0x92 is
    std::optional<u32> lost_on_;    // the tick its slot was out of reach (+0x78)
    u32 start_in_ = 0;          // ticks (+0x9c)
    Vector3 last_position_{};
    std::array<f32, 4> last_orientation_{};
    u32 requests_ = 0;
    std::vector<map::PathCell> answer_;
    u32 answers_ = 0;
};

} // namespace osc::sim
