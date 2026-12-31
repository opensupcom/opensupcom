#include "sim/sim_state.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <cstdio>
#include <memory>

// With --poses it prints where the two units are instead, bit for bit.
int main(int argc, char**) {
    const bool poses = argc > 1;
    lua_State* L = lua_open();
    if (!L) return 2;

    {
        // Before lua_close, because it has references into the Lua state.
        osc::sim::SimState sim(L, nullptr);
        sim.set_seed(0x161);
        sim.add_army("ARMY_1", "ARMY_1");
        sim.add_army("ARMY_2", "ARMY_2");
        sim.set_alliance(0, 1, osc::sim::Alliance::Enemy); // as the scripts of a skirmish do
        for (int army = 0; army < 2; ++army) {
            auto unit = std::make_unique<osc::sim::Unit>();
            unit->set_army(army);
            // Without it nothing is mobile, and no order to move is taken.
            unit->set_motion_type("RULEUMT_Land");
            unit->set_max_speed(5.0f);
            unit->set_health(1000.0f);
            unit->set_max_health(1000.0f);
            unit->set_position({static_cast<osc::f32>(army * 20), 0, 0});
            sim.entity_registry().register_entity(std::move(unit));
        }

        osc::sim::ScheduledCommand scheduled;
        scheduled.exec_tick = 5;
        scheduled.source = 0;
        scheduled.unit_ids = {1};
        scheduled.command.type = osc::sim::CommandType::Move;
        scheduled.command.target_pos = {30, 0, 10};
        sim.command_scheduler().submit(std::move(scheduled));
        sim.create_economy_event(1, 10, 20, 8);

        for (int tick = 0; tick <= 100; ++tick) {
            if (poses) {
                for (osc::u32 id = 1; id <= 2; ++id) {
                    const auto* e = sim.entity_registry().find(id);
                    if (!e) continue;
                    const auto& at = e->position();
                    const auto& q = e->orientation();
                    std::printf("POSE tick=%d unit=%u %a %a %a %a %a health=%a\n", tick, id,
                                at.x, at.y, at.z, q.y, q.w, e->health());
                }
            } else if ((tick % 10) == 0) {
                const auto d = sim.compute_sync_digest();
                std::printf(
                "SYNC tick=%u total=%016llx clock_rng_ids=%016llx "
                "armies=%016llx scheduler=%016llx entities=%016llx "
                "unit_orders=%016llx weapons=%016llx "
                "economy_events=%016llx lua_state=%016llx\n",
                sim.tick_count(),
                static_cast<unsigned long long>(d.aggregate()),
                static_cast<unsigned long long>(d.clock_rng_ids),
                static_cast<unsigned long long>(d.armies),
                static_cast<unsigned long long>(d.scheduler),
                static_cast<unsigned long long>(d.entities),
                static_cast<unsigned long long>(d.unit_orders),
                static_cast<unsigned long long>(d.weapons),
                static_cast<unsigned long long>(d.economy_events),
                    static_cast<unsigned long long>(d.lua_state));
            }
            if (tick != 100) sim.tick();
        }
    }

    lua_close(L);
    return 0;
}
