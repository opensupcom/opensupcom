// What the performance overlay says of the match and of the computer is what they say.
#include "app/overlay_context.hpp"
#include "core/frame_meter.hpp"
#include "core/game_state.hpp"
#include "lua/lua_state.hpp"
#include "lua/scenario_loader.hpp"
#include "sim/army_brain.hpp"
#include "sim/sim_state.hpp"

#include <catch2/catch_test_macros.hpp>
#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/ranges.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <thread>

#ifndef _WIN32
#include <unistd.h>
#endif

using Facts = std::vector<std::string>;

namespace {

bool has(const Facts& facts, const std::string& fact) {
    return std::find(facts.begin(), facts.end(), fact) != facts.end();
}

struct Match {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
};

} // namespace

TEST_CASE("performance overlay: the line of the match", "[overlay]") {
    Match match;
    osc::GameStateManager state;
    osc::lua::ScenarioMetadata scenario;
    for (const osc::u32 size : {256u, 512u, 1024u, 4096u}) {
        scenario.map_width = size;
        scenario.map_height = size / 2;
        const auto facts = osc::match_facts(match.sim, state, scenario, "A map");
        CHECK(facts.front() == "A map");
        CHECK(has(facts, fmt::format("{} x {} km", size / 50, size / 2 / 50)));
        CHECK(facts.size() == 3); // the clock, and nothing that is as usual
    }
    CHECK(osc::match_facts(match.sim, state, scenario, "").size() == 2);

    REQUIRE(state.ask_game_speed(3));
    state.set_paused(true, nullptr);
    match.sim.set_cheats_enabled(true);
    const auto facts = osc::match_facts(match.sim, state, scenario, "A map");
    CHECK(has(facts, "speed +3"));
    CHECK(has(facts, "paused"));
    CHECK(has(facts, "cheats on"));
}

TEST_CASE("performance overlay: the line of the armies counts those that play",
          "[overlay]") {
    Match match;
    auto& sim = match.sim;
    const char* const ai[] = {"", "adaptive", "rush", "adaptive", ""};
    for (const char* key : ai) {
        auto& army = sim.add_army(fmt::format("ARMY_{}", sim.army_count() + 1), "Somebody");
        army.set_ai_personality(key);
        army.set_unit_cap(500);
    }
    sim.add_army("NEUTRAL_CIVILIAN", "civilian", true).set_unit_cap(7);

    auto facts = osc::army_facts(sim);
    CHECK(facts == Facts{"5 armies", "3 AI (2 adaptive, 1 rush)", "unit cap 500 each"});
    for (const auto& fact : facts) CHECK(fact.find("Somebody") == std::string::npos);
    sim.army_at(2)->set_ai_personality("adaptive");
    CHECK(has(osc::army_facts(sim), "3 AI (adaptive)")); // all of them the same
    sim.army_at(2)->set_unit_cap(1000);
    CHECK(has(osc::army_facts(sim), "unit cap 500 to 1000"));
}

TEST_CASE("performance overlay: the line of the computer", "[overlay]") {
    const auto& machine = osc::platform::machine();
    const auto facts = osc::machine_facts(machine, machine.chip);
    INFO(fmt::format("{}", fmt::join(facts, ", ")));
    CHECK_FALSE(has(facts, "")); // what is not known is left out
    CHECK(std::count(facts.begin(), facts.end(), machine.chip) == 1);
    // Another chip for the pictures is said besides.
    CHECK(has(osc::machine_facts(machine, "Another chip"), "Another chip"));
#ifdef __APPLE__
    CHECK(machine.system.rfind("macOS ", 0) == 0);
    CHECK(machine.model.find("Mac") != std::string::npos);
    CHECK(machine.model.find('(') == std::string::npos);
    CHECK(std::accumulate(machine.cores.begin(), machine.cores.end(), 0) ==
          static_cast<int>(std::thread::hardware_concurrency()));
#endif
#ifndef _WIN32
    const double bytes = static_cast<double>(sysconf(_SC_PHYS_PAGES)) *
                         static_cast<double>(sysconf(_SC_PAGE_SIZE));
    CHECK(machine.memory == fmt::format("{:.0f} GB", bytes / (1 << 30)));
    char host[256] = {};
    REQUIRE(gethostname(host, sizeof host - 1) == 0);
    for (const auto& fact : facts) {
        CHECK((std::strlen(host) < 4 || fact.find(host) == std::string::npos));
        for (const auto& home : osc::platform::home_folders())
            CHECK(fact.find(home) == std::string::npos);
    }
#endif
}

TEST_CASE("performance overlay: what holds the computer back is said only when it does",
          "[overlay]") {
    using State = osc::platform::MachineState;
    CHECK(osc::strain_facts({}).empty());
    CHECK(osc::strain_facts({State::Heat::Normal, true, true}).size() == 2);
    // Each step of the heat has words of its own.
    Facts words;
    for (const auto heat : {State::Heat::Warm, State::Heat::Hot, State::Heat::Critical}) {
        const auto facts = osc::strain_facts({heat, false, false});
        REQUIRE(facts.size() == 1);
        CHECK_FALSE(has(words, facts.front()));
        words.push_back(facts.front());
    }
}

TEST_CASE("performance overlay: its lines are no wider than it is", "[overlay]") {
    using osc::renderer::PerformanceOverlay;
    const auto letters = [](std::string_view text) { // each character one wide
        return static_cast<float>(std::count_if(
            text.begin(), text.end(), [](char c) { return (c & 0xC0) != 0x80; }));
    };
    const Facts facts{"Somewhere", "20 x 20 km", "1:02:03", "speed +3", "paused"};
    for (const float width : {12.0f, 25.0f, 40.0f, 200.0f}) {
        const auto lines = PerformanceOverlay::wrapped(facts, width, letters);
        for (const auto& line : lines) CHECK(letters(line) <= width);
        CHECK(fmt::format("{}", fmt::join(lines, " ")) == fmt::format("{}", fmt::join(facts, ", ")));
    }
    CHECK(PerformanceOverlay::wrapped(facts, 200, letters).size() == 1);

    // A name that is too long alone is cut, between two characters and not in one.
    const std::string name = "\xC3\x85\xC3\x84\xC3\x96\xC3\x85\xC3\x84\xC3\x96"; // six letters
    CHECK(PerformanceOverlay::wrapped({name, "x"}, 5, letters) ==
          Facts{"\xC3\x85\xC3\x84\xC3\x96\xE2\x80\xA6,", "x"});
    const auto bytes = [](std::string_view text) { return static_cast<float>(text.size()); };
    CHECK(PerformanceOverlay::wrapped({name}, 8, bytes) ==
          Facts{"\xC3\x85\xC3\x84\xE2\x80\xA6"}); // there is room for half a letter more
}

TEST_CASE("performance overlay: it closes with the match", "[overlay]") {
    using osc::FrameMeter;
    auto& meter = FrameMeter::instance();
    osc::GameStateManager state;
    for (const auto next : {osc::GameState::FRONT_END, osc::GameState::LOADING}) {
        state.transition_to(osc::GameState::GAME, nullptr);
        meter.show(FrameMeter::Show::Chart);
        state.transition_to(osc::GameState::SCORE, nullptr);
        CHECK(meter.shown() == FrameMeter::Show::Chart);
        state.transition_to(next, nullptr);
        CHECK(meter.shown() == FrameMeter::Show::Nothing);
    }
}
