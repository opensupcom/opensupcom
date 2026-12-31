#!/usr/bin/env python3
"""Fixtures for audit_sim_writes.py: what it has to see, and what it must not take for a write."""
import pathlib
import sys
import tempfile

from audit_sim_writes import places

SIM = '''
class SimState {
public:
    SimState(lua_State* L);
    Unit* find(u32 id) const;
    ArmyBrain& economy() { return economy_; }
    const ArmyBrain& economy() const { return economy_; }
    void route_command(const std::vector<u32>& unit_ids,
                       const UnitCommand& command, bool clear_existing);
    void send_input(SimInput input);
    void set_seed(u64 s) { if (s) { sim_random_.seed(s); } seeded_ = true; }
    static void increment() { ++generation_; }
    lua_State* lua_state() const { return L_; }
};
class Unit : public Entity {
public:
    void set_paused(bool on);
    // void only_said();
    bool is_paused() const { return paused_; }
};
class Helper { void rewind(); };
'''
UI = '''
class GameStateManager { public: void set_paused(bool on); };
'''
CASES = [
    ("an order beside the gate", "sim->route_command(ids, cmd, true);", {"route_command"}),
    ("one that is broken over two lines", "sim_state\n    ->set_seed(3);", {"set_seed"}),
    ("the gate", "sim->send_input({ids, order});", set()),
    ("only looking", "if (sim->find(3)->is_paused()) return sim->economy();", set()),
    ("a unit is paused", "auto* unit = check_unit(L, 1);\nunit->set_paused(true);", {"set_paused"}),
    ("a unit in a parameter", "void stop(sim::Unit& u) { u.set_paused(true); }", {"set_paused"}),
    ("the game is paused", "mgr->set_paused(true);", set()),
    ("the scripts of the simulation", "lua_State* theirs = sim.lua_state();", {"lua_state"}),
    ("a comment and a text", '// sim->route_command(x)\nlog("sim->route_command(x)");', set()),
    ("no part of the match", "helper->rewind();", set()),
]


def main() -> int:
    wrong = 0
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        for name in ("src/sim", "src/ui", "src/core"):
            (root / name).mkdir(parents=True)
        (root / "src/sim/sim_state.hpp").write_text(SIM, encoding="utf-8")
        (root / "src/core/game_state.hpp").write_text(UI, encoding="utf-8")
        for what, text, want in CASES:
            (root / "src/ui/dialog.cpp").write_text(text, encoding="utf-8")
            got = {name for _, name in places(root)}
            if got != want:
                print(f"FAIL {what}: {sorted(got)}, wanted {sorted(want)}")
                wrong += 1
    print(f"{'FAIL' if wrong else 'PASS'}: {len(CASES) - wrong} of {len(CASES)}")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
