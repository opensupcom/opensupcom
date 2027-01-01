#include "config/command_line.hpp"

#include "config/host_config.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>

namespace osc::cli {

namespace {

constexpr Option test(std::string_view name, Needs needs, std::string_view help) {
    return {name, Kind::Flag, Group::Test, needs, true, "", help};
}

/// A tool that prints or measures and ends, with nobody watching.
constexpr Option report(std::string_view name, Kind kind, Needs needs,
                        std::string_view value, std::string_view help) {
    return {name, kind, Group::Report, needs, true, value, help};
}

constexpr Option fixture(std::string_view name, Kind kind, std::string_view value,
                         std::string_view help, double min = 0, double max = 0) {
    return {name, kind, Group::Capture, Needs::CaptureFrames, false, value, help, min, max};
}

constexpr double kFrames = 10'000'000;

} // namespace

const std::vector<Option>& options() {
    using enum Kind;
    using enum Group;
    static const std::vector<Option> table = {
        {"--help", Flag, Game, Needs::Nothing, false, "", "show this"},
        {"--help-tests", Flag, Game, Needs::Nothing, false, "", "show the tests as well"},
        {"--fa-path", Text, Game, Needs::Nothing, false, "folder",
         "the Forged Alliance installation"},
        {"--faf-data", Text, Game, Needs::Nothing, false, "folder",
         "the FAF data folder"},
        {"--content-profile", Text, Game, Needs::Nothing, false, "retail|faf",
         "which of the two to play"},
        {"--setup", Flag, Game, Needs::Nothing, false, "",
         "begin with the setup screen: which folders, and with FAF or without"},
        {"--init", Text, Game, Needs::Nothing, false, "file",
         "init script, instead of the one that goes with the profile"},
        {"--config", Text, Game, Needs::Nothing, false, "file",
         "settings file, instead of the player's own"},
        {"--log-level", Text, Game, Needs::Nothing, false, "level",
         "trace, debug, info (default), warn or error"},
        {"--match-thread", Text, Game, Needs::Nothing, false, "on|off",
         "calculate the match beside the drawing (default: off)"},
        {"--match-begin-later", Text, Game, Needs::Nothing, false, "ms",
         "with that: how long a beat waits for orders before it begins (0 to 90)"},
        {"--map", Text, Game, Needs::Nothing, false, "path",
         "start on this *_scenario.lua, not in the main menu"},
        {"--ticks", Int, Game, Needs::Nothing, false, "n",
         "run n ticks without a window, then end", 0, 1'000'000},
        {"--seed", Seed, Game, Needs::Nothing, false, "n",
         "random seed of the game (default: the clock; fixed without a visible window)"},
        {"--army-factions", IntList, Game, Needs::Map, false, "1,2,...",
         "faction of each army on --map, 1 to 4", 1, 4},
        {"--army-teams", IntList, Game, Needs::Map, false, "2,3,...",
         "team of each army on --map; those of a team are allies, 1 is without one", 1, 9},
        {"--difficulty", Int, Game, Needs::Map, false, "n",
         "when --map is a mission: 1 easy, 2 normal (default), 3 hard", 1, 3},
        {"--faction", Int, Game, Needs::Map, false, "n",
         "when --map is a mission: play as 1 UEF (default), 2 Aeon, 3 Cybran", 1, 3},
        {"--victory", Text, Game, Needs::Map, false, "name",
         "how --map is won: demoralization (default), domination, eradication or sandbox"},
        {"--record", Text, Game, Needs::Nothing, false, "file",
         "write the match into this file, for --replay"},
        {"--no-fow", Flag, Game, Needs::Nothing, false, "", "show the whole map"},
        {"--no-fog", Flag, Game, Needs::Nothing, false, "", "the same as --no-fow"},
        {"--no-decals", Flag, Game, Needs::Nothing, false, "", "do not draw decals"},
        {"--no-water", Flag, Game, Needs::Nothing, false, "", "do not draw water"},
        {"--auto-skirmish", Flag, Game, Needs::NoMap, false, "",
         "start a 1v1 against the AI from the menu"},
        {"--auto-lobby", Flag, Game, Needs::NoMap, false, "",
         "open the skirmish lobby from the menu"},

        {"--window-mode", Text, Window, Needs::Nothing, false, "mode",
         "windowed or fullscreen"},
        {"--width", Text, Window, Needs::Nothing, false, "n", "width of the window"},
        {"--height", Text, Window, Needs::Nothing, false, "n", "height of the window"},
        {"--hidden-window", Flag, Window, Needs::Nothing, false, "",
         "draw without showing it (what fills itself in or ends by itself does)"},
        {"--show-window", Flag, Window, Needs::Nothing, false, "",
         "show the window of a capture"},

        {"--capture-frames", IntList, Capture, Needs::Nothing, false, "a,b,...",
         "save those frames as pictures, then end", 0, kFrames},
        {"--capture-dir", Text, Capture, Needs::Nothing, false, "folder",
         "where to (default: capture)"},
        {"--camera-x", Real, Capture, Needs::Nothing, false, "n", "camera: where it looks"},
        {"--camera-z", Real, Capture, Needs::Nothing, false, "n", "camera: where it looks"},
        {"--camera-dist", Real, Capture, Needs::Nothing, false, "n", "camera: distance"},
        {"--camera-target-dist", Real, Capture, Needs::Nothing, false, "n",
         "camera: distance to ease to, as the wheel does"},
        {"--camera-yaw", Real, Capture, Needs::Nothing, false, "radians", "camera: turn"},
        {"--camera-pitch", Real, Capture, Needs::Nothing, false, "radians",
         "camera: tilt, instead of the one that goes with the distance"},
        {"--camera-fov", Real, Capture, Needs::Nothing, false, "radians",
         "camera: field of view, likewise"},
        {"--camera-pan-x", Real, Capture, Needs::Nothing, false, "n",
         "camera: move by this each frame"},
        {"--camera-pan-z", Real, Capture, Needs::Nothing, false, "n",
         "camera: move by this each frame"},
        {"--camera-pan-frame", Int, Capture, Needs::Nothing, false, "n",
         "camera: move once instead, before frame n", 0, kFrames},
        fixture("--capture-unit", Text, "blueprint", "put this unit at the camera"),
        fixture("--capture-unit-disable-shield", Flag, "", "switch its shield off"),
        fixture("--capture-unit-move-x", Real, "n", "send it there"),
        fixture("--capture-unit-move-z", Real, "n", "send it there"),
        fixture("--capture-unit-kill-frame", Int, "n", "kill it at frame n", 0, kFrames),
        fixture("--capture-build", Text, "blueprint", "build this at the camera"),
        fixture("--capture-fell-trees", Real, "radius", "fell the trees at the camera", 0, 10'000),
        fixture("--capture-beam-duel", Flag, "", "a beam weapon that fires, at the camera"),
        fixture("--capture-map-paint", Flag, "", "FAF's lines, circles and squares"),
        fixture("--capture-formation-drag", Text, "blueprint", "eight units, a dragged formation"),
        fixture("--capture-formation-scale", Int, "1|2", "pixels per point there (default: 2)", 1, 2),
        fixture("--capture-quit-dialog", Flag, "", "the quit dialog"),
        fixture("--capture-lobby", Flag, "", "the skirmish lobby"),
        fixture("--capture-lobby-launch", Flag, "", "the skirmish lobby, launched"),
        {"--audio-voice-probe", Flag, Capture, Needs::Nothing, false, "",
         "count the voices of each frame in <capture-dir>/voices.tsv"},
        {"--first-run-frames", Int, Capture, Needs::Nothing, false, "n",
         "end the setup screen after n frames", 0, kFrames},
        {"--first-run-autoapply", Text, Capture, Needs::Nothing, false, "folder",
         "fill in the setup screen with this installation"},
        {"--first-run-autoapply-faf", Text, Capture, Needs::Nothing, false, "folder",
         "and with this FAF data folder"},
        {"--first-run-click", Text, Capture, Needs::Nothing, false, "names",
         "click these widgets of the setup screen, with commas between them"},
        {"--first-run-back", Flag, Capture, Needs::Nothing, false, "",
         "leave the setup screen with its button Back, with --setup"},

        {"--lan", Flag, Network, Needs::Nothing, false, "",
         "keep the menu's entries for multiplayer, which is not finished"},
        {"--lan-window-host", Flag, Network, Needs::Nothing, false, "", "host a LAN game"},
        {"--lan-window-join", Text, Network, Needs::Nothing, false, "address", "join one"},
        {"--mp-port", Int, Network, Needs::Nothing, false, "n",
         "port of a LAN game or test (default: 47624)", 1, 65'535},
        report("--mp-host", Flag, Needs::Nothing, "", "two programs in step over a socket: the first"),
        report("--mp-join", Text, Needs::Nothing, "address", "the second"),
        report("--lan-host", Flag, Needs::Nothing, "", "the LAN lobby between two programs: the first"),
        report("--lan-join", Text, Needs::Nothing, "address", "the second"),
        {"--mp-frames", Int, Report, Needs::Nothing, true, "n", "how long those run", 1, kFrames},
        {"--mp-drop-at", Int, Report, Needs::Nothing, true, "n", "leave at frame n", 0, kFrames},
        report("--mp-desync", Flag, Needs::Nothing, "", "make the two differ"),

        report("--replay", Text, Needs::Nothing, "file",
               "play a recorded match again without a window and compare: 0 the same, 1 not, 2 cannot be played"),
        report("--ai-skirmish", Flag, Needs::Map, "", "AI armies play --map without a window"),
        {"--ai-armies", Int, Report, Needs::Map, false, "n",
         "play --map as a match of n armies, all of them computers (with --ai-skirmish: 2)", 2, 8},
        {"--ai-personality", Text, Report, Needs::Map, false, "name",
         "which AI (default: adaptive; one ending in cheat gets double income)"},
        {"--baseline", Flag, Report, Needs::Skirmish, false, "", "print the state every 50 ticks"},
        {"--sync-digest", Flag, Report, Needs::Skirmish, false, "", "print the sync hash every 50 ticks"},
        {"--pictures", Flag, Report, Needs::Skirmish, false, "",
         "take a picture of every tick, as for drawing it, and compare it every 50 with one made anew"},
        {"--profile", Flag, Report, Needs::Nothing, false, "", "measure, and print a summary at the end"},
        {"--instrument", Flag, Report, Needs::Nothing, false, "",
         "note every missing global and method (smoke_report.txt)"},
        {"--builder-debug", Flag, Report, Needs::Nothing, false, "", "log what the AI's builders decide"},
        report("--ownership-report", Flag, Needs::NoMap, "", "which globals are ours and which the game's"),
        report("--dump-bindings", Flag, Needs::Nothing, "", "every global and method we register"),
        report("--dump-bindings-live", Text, Needs::Nothing, "file", "the same after start-up, to a file"),
        report("--dump-stubs", Flag, Needs::Nothing, "", "those that are stubs"),
        report("--dump-deprecated", Flag, Needs::Nothing, "", "those the shipped Lua defines itself"),
        {"--contract-file", Text, Report, Needs::Nothing, false, "file",
         "what --contract-test and --contract-selftest check"},
        {"--deprecation-evidence", Text, Report, Needs::Nothing, false, "file",
         "who called a deprecated binding"},
        {"--loader-manifest", Text, Report, Needs::Nothing, false, "file",
         "which file every script came from"},

        test("--platoon-test", Needs::Map, "platoons: make, assign, move, fork, disband"),
        test("--threat-test", Needs::Map, "threat queries and platoon targets"),
        test("--path-test", Needs::Map, "paths round obstacles, terrain height"),
        test("--enhance-test", Needs::Map, "a commander's enhancement, ordered through IssueScript"),
        test("--airwreck-test", Needs::Map, "what dies in the air leaves its wreck on the ground"),
        test("--airmove-test", Needs::Map, "no aircraft stands still in the air"),
        test("--buildsite-test", Needs::Map, "the AI builds on allowed layers and in range"),
        test("--mapbounds-test", Needs::Map, "ground and sea units stay on the map"),
        test("--buildbeam-test", Needs::Map, "a build beam ends with the building"),
        test("--kennel-test", Needs::Map, "FAF's kennel rebuilds its pod"),
        test("--cargovet-test", Needs::Map, "GetCargo and GetVeterancyValue"),
        test("--carrierstorage-test", Needs::Map, "units stored in a carrier"),
        test("--buildperm-test", Needs::Map, "orders for units of no category"),
        test("--vetfeed-test", Needs::Map, "kills and experience per kill"),
        test("--meshpath-test", Needs::Map, "every mesh blueprint finds its model"),
        test("--meshscale-test", Needs::Map, "a unit keeps its scale when its mesh changes"),
        test("--unitsound-test", Needs::Map, "sounds of a unit"),
        test("--smoke-test", Needs::Map, "every Lua global and method, then paths and building sites"),
        test("--full-smoke-test", Needs::Map, "a whole game from menu to score"),
        test("--draw-test", Needs::Map, "both commanders die at once"),
        test("--stress-test", Needs::Map, "10000 ticks of AI against AI"),
        test("--deathweapon-test", Needs::Map, "3x3 generators blow each other up"),
        test("--weaponclass-test", Needs::Map, "every weapon has its script class"),
        test("--destroyvfx-test", Needs::Map, "Destroy() makes no explosion of its own"),
        test("--overcharge-test", Needs::Map, "overcharge"),
        test("--typeclass-test", Needs::Map, "a script class under another name is found"),
        test("--silo-fire-test", Needs::Map, "nuke and missile orders fire the counted weapon"),
        test("--magazine-test", Needs::Map, "CanFire asks the silo"),
        test("--aim-test", Needs::Map, "turrets turn to the target before they fire"),
        test("--lead-test", Needs::Map, "aiming ahead of a moving target"),
        test("--buildaim-test", Needs::Map, "a commander turns to what it builds"),
        test("--aa-test", Needs::Map, "hits against aircraft, by weapon and speed"),
        test("--vision-test", Needs::Map, "sight, radar types, VizMarker"),
        test("--factory-requeue-test", Needs::Map, "a factory's repeating queue"),
        test("--work-replacement-test", Needs::Map, "a new order replaces the work"),
        test("--airbuild-test", Needs::Map, "an aircraft being built stays on the pad"),
        test("--aircrash-test", Needs::Map, "a shot aircraft falls once"),
        test("--collider-test", Needs::Map, "CreateCollisionDetector fires once per entry"),
        test("--tmd-test", Needs::Map, "missile defence"),
        test("--beam-damage-test", Needs::Map, "damage of continuous beams"),
        test("--artillery-test", Needs::Map, "artillery"),
        test("--naval-test", Needs::Map, "ships"),
        test("--construction-test", Needs::Map, "a building does not work before it is finished"),
        test("--buildrestrict-test", Needs::Map, "build restrictions, FAF's support factories"),
        test("--createunit-crash-test", Needs::Map, "CreateUnit of an unknown blueprint raises"),
        test("--flatten-test", Needs::Map, "buildings level the ground"),
        test("--tarmac-test", Needs::Map, "buildings lay tarmac"),
        test("--acuupgrade-test", Needs::Map, "a commander's enhancements through the panel"),
        test("--gameover-beat-test", Needs::Map, "the beat goes on while paused"),
        test("--beatclock-test", Needs::Map, "GetSystemTimeSeconds is fine enough"),
        test("--simrate-test", Needs::Map, "GetSimRate, paused and at speed"),
        test("--keymap-test", Needs::Nothing, "key names and the default keys"),
        test("--deshadow-test", Needs::Map, "shipped Lua is not shadowed by ours"),
        test("--hudui-test", Needs::Map, "the interface in a game"),
        test("--pump-cadence-test", Needs::Nothing, "beats per frame in the test loops"),
        test("--lobby-flow-test", Needs::NoMap, "Skirmish button to a hosted lobby"),
        test("--faf-launch-test", Needs::NoMap, "FAF's lobby launches a game"),
        test("--reload-select-test", Needs::NoMap, "a commander is clicked after a launch"),
        test("--phantom-army-test", Needs::NoMap, "an empty lobby slot has no army"),
        test("--build-click-test", Needs::NoMap, "a click on a factory's build button"),
        test("--assist-test", Needs::NoMap, "right click on a builder gives Guard"),
        test("--liveunits-test", Needs::NoMap, "the interface on live units"),
        test("--clicks-test", Needs::NoMap, "as many orders as clicks on a picture"),
        test("--orders-test", Needs::NoMap, "order keys, selection keys, order buttons"),
        test("--start-test", Needs::NoMap, "a new player's way from the menu into a match"),
        test("--mission-test", Needs::NoMap, "a mission from its briefing, and all six as asked for"),
        test("--campaign-flow-test", Needs::NoMap, "from the menu through a mission and into the next"),
        test("--mission-play-test", Needs::Map, "the mission of --map to its end, by its objectives"),
        test("--session-test", Needs::NoMap, "what a session may touch and what it leaves"),
        test("--linebuild-test", Needs::NoMap, "dragging places a line of buildings"),
        test("--uipanels-test", Needs::NoMap, "build queue and economy bars"),
        test("--combo-test", Needs::NoMap, "a drop-down list"),
        test("--dispatch-test", Needs::NoMap, "which control gets a click"),
        test("--lobby-ai-test", Needs::NoMap, "the AI choices of a lobby slot"),
        test("--gameui-test", Needs::NoMap, "the shipped game interface is built"),
        test("--dialog-skin-test", Needs::NoMap, "a dialog has its buttons"),
        test("--uiutil-restart-test", Needs::NoMap, "Restart Game, and the LAN dialog's buttons"),
        test("--contract-test", Needs::Nothing, "every binding against --contract-file"),
        test("--acu-path-test", Needs::Skirmish,
             "a commander's enhancement inside an AI game"),
        test("--deathstats-probe", Needs::Map, "kills and losses in the statistics"),
        test("--contract-selftest", Needs::Nothing, "the contract checker itself"),
        test("--conformance", Needs::Nothing, "every binding with hostile arguments"),
    };
    return table;
}

const Option* find(std::string_view name) {
    for (const auto& option : options())
        if (option.name == name) return &option;
    return nullptr;
}

std::string usage(bool with_tests) {
    std::string out =
        "OpenSupcom, an open-source engine for Supreme Commander: Forged Alliance\n\n"
        "  opensupcom [options]\n";
    size_t tests = 0;
    const char* const titles[] = {"The game", "Window", "Pictures", "Network",
                                  "Tools", "Tests (they need no window and end by themselves)"};
    for (const Group group : {Group::Game, Group::Window, Group::Capture,
                              Group::Network, Group::Report, Group::Test}) {
        if (group == Group::Test && !with_tests) continue;
        out += "\n" + std::string(titles[static_cast<int>(group)]) + ":\n";
        for (const auto& option : options()) {
            if (option.group != group) continue;
            std::string line = "  " + std::string(option.name);
            if (!option.value.empty()) line += " <" + std::string(option.value) + ">";
            line.resize(std::max<size_t>(line.size() + 2, 36), ' ');
            out += line + std::string(option.help);
            if (option.needs == Needs::Map) out += " [with --map]";
            if (option.needs == Needs::Skirmish) out += " [with --ai-skirmish]";
            if (option.needs == Needs::CaptureFrames) out += " [with --capture-frames]";
            if (option.needs == Needs::NoMap) out += " [without --map]";
            out += '\n';
        }
    }
    for (const auto& option : options()) tests += option.group == Group::Test;
    if (!with_tests)
        out += "\n" + std::to_string(tests) + " tests are left out: --help-tests\n";
    return out;
}

namespace {

bool real_number(const std::string& text, double& out) {
    char* end = nullptr;
    errno = 0;
    out = std::strtod(text.c_str(), &end);
    return !text.empty() && !std::isspace(static_cast<unsigned char>(text[0])) &&
           *end == '\0' && std::isfinite(out);
}

bool is_integer(const std::string& text) {
    const size_t digits = text.find_first_of("+-") == 0 ? 1 : 0;
    return text.size() > digits &&
           text.find_first_not_of("0123456789", digits) == std::string::npos;
}

std::vector<std::string> split(const std::string& text) {
    std::vector<std::string> parts(1);
    for (const char c : text) {
        if (c == ',') parts.emplace_back();
        else parts.back() += c;
    }
    return parts;
}

std::string plain(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", value);
    return std::abs(value) < 1e15 && value == std::floor(value)
               ? std::to_string(static_cast<long long>(value)) : text;
}

/// Empty, or why `value` is not one for this option.
std::string complaint(const Option& option, const std::string& value) {
    const auto number = [&](const std::string& text, bool integer) -> std::string {
        double v = 0;
        if ((integer && !is_integer(text)) || !real_number(text, v))
            return "'" + text + "' is not a " + (integer ? "whole number" : "number");
        if (option.min < option.max && (v < option.min || v > option.max))
            return text + " is not between " + plain(option.min) + " and " +
                   plain(option.max);
        return {};
    };
    switch (option.kind) {
        case Kind::Flag:
        case Kind::Text:
            return {};
        case Kind::Int:
            return number(value, true);
        case Kind::Real:
            return number(value, false);
        case Kind::IntList:
            for (const auto& part : split(value))
                if (auto why = number(part, true); !why.empty()) return why;
            return {};
        case Kind::Seed: {
            char* end = nullptr;
            errno = 0;
            std::strtoull(value.c_str(), &end, 0);
            if (value.empty() || value[0] < '0' || value[0] > '9' || *end || errno)
                return "'" + value + "' is not a number of 64 bits";
            return {};
        }
    }
    return {};
}

/// The options that src/config reads itself. What is wrong with their values
/// is said there, together with where a value came from.
bool is_setting(std::string_view name) {
    const auto& fields = config::field_registry();
    return std::any_of(fields.begin(), fields.end(),
                       [&](const auto& field) { return field.cli_flag == name; });
}

[[noreturn]] void misread(std::string_view name) {
    std::fprintf(stderr, "opensupcom: the program reads %.*s in a way the table in "
                         "command_line.cpp does not know\n",
                 static_cast<int>(name.size()), name.data());
    std::abort();
}

const Option& row(std::string_view name) {
    const Option* option = find(name);
    if (!option) misread(name);
    return *option;
}

} // namespace

CommandLine::CommandLine(int argc, const char* const* argv, bool ask_first) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i] ? argv[i] : "";
        if (!arg.starts_with("--") || arg == "--") {
            others_.emplace_back(arg);
            continue;
        }
        const Option* option = find(arg);
        if (!option) {
            errors_.push_back("there is no option " + std::string(arg));
            continue;
        }
        if (option->kind == Kind::Flag) {
            given_.insert_or_assign(option->name, "");
            continue;
        }
        // The next option is not a value: `--map --ticks 10` has none for --map.
        const std::string_view next = i + 1 < argc && argv[i + 1] ? argv[i + 1] : "--";
        if (next.starts_with("--") || (next.empty() && !is_setting(option->name))) {
            errors_.push_back(std::string(arg) + " needs a value: <" +
                              std::string(option->value) + ">");
            continue;
        }
        ++i;
        if (auto why = complaint(*option, std::string(next)); !why.empty())
            errors_.push_back(std::string(arg) + ": " + why);
        else
            given_.insert_or_assign(option->name, next);
    }
    check_needs(ask_first);
}

void CommandLine::check_needs(bool ask_first) {
    const auto needs = [&](const Option& option, bool met, const char* what) {
        if (!met) errors_.push_back(std::string(option.name) + " " + what);
    };
    for (const auto& [name, value] : given_) {
        const Option& option = row(name);
        switch (option.needs) {
            case Needs::Nothing:
                break;
            case Needs::Map:
                needs(option, has("--map"), "needs --map <path>");
                break;
            case Needs::NoMap:
                needs(option, !has("--map"), "starts from the main menu: leave out --map");
                break;
            case Needs::CaptureFrames:
                needs(option, has("--capture-frames"), "needs --capture-frames <a,b,...>");
                break;
            case Needs::Skirmish:
                needs(option, has("--ai-skirmish"), "needs --ai-skirmish");
                break;
        }
    }
    if (has("--replay") && has("--map"))
        errors_.push_back("--replay has its own map: leave out --map");
    if (has("--capture-frames") && (unattended() || integer("--ticks", 0) > 0))
        errors_.push_back("--capture-frames needs a window to draw in: leave out "
                          "--ticks and the tests");
    if (screen() != Screen::Shown || has("--show-window")) return;
    // Nobody would have wanted these windows on their screen.
    for (const auto& [name, value] : given_)
        needs(row(name), row(name).group != Group::Capture ||
                             row(name).needs == Needs::CaptureFrames, // said above
              "is for pictures: add --capture-frames <a,b,...>, or --show-window to watch");
    if (ask_first)
        errors_.push_back("this would open a window, and OSC_NO_WINDOW is set: add "
                          "--ticks <n>, --capture-frames <a,b,...> or --show-window");
}

Screen CommandLine::screen() const {
    if (unattended() || integer("--ticks", 0) > 0) return Screen::None;
    const bool hidden = has("--hidden-window") || has("--capture-frames") ||
                        has("--first-run-frames") || has("--first-run-autoapply") ||
                        has("--first-run-back");
    return hidden && !has("--show-window") ? Screen::Hidden : Screen::Shown;
}

bool CommandLine::has(std::string_view name) const {
    row(name);
    return given_.contains(name);
}

std::string CommandLine::text(std::string_view name, std::string_view otherwise) const {
    if (row(name).kind != Kind::Text) misread(name);
    const auto it = given_.find(name);
    return it == given_.end() ? std::string(otherwise) : it->second;
}

double CommandLine::number(std::string_view name, double otherwise) const {
    if (row(name).kind != Kind::Real) misread(name);
    const auto it = given_.find(name);
    return it == given_.end() ? otherwise : std::strtod(it->second.c_str(), nullptr);
}

int CommandLine::integer(std::string_view name, int otherwise) const {
    if (row(name).kind != Kind::Int) misread(name);
    const auto it = given_.find(name);
    return it == given_.end() ? otherwise
                              : static_cast<int>(std::strtol(it->second.c_str(), nullptr, 10));
}

std::uint64_t CommandLine::seed(std::string_view name) const {
    if (row(name).kind != Kind::Seed) misread(name);
    const auto it = given_.find(name);
    return it == given_.end() ? 0 : std::strtoull(it->second.c_str(), nullptr, 0);
}

std::vector<int> CommandLine::list(std::string_view name) const {
    if (row(name).kind != Kind::IntList) misread(name);
    std::vector<int> out;
    if (const auto it = given_.find(name); it != given_.end())
        for (const auto& part : split(it->second))
            out.push_back(static_cast<int>(std::strtol(part.c_str(), nullptr, 10)));
    return out;
}

bool CommandLine::unattended() const {
    return std::any_of(given_.begin(), given_.end(),
                       [](const auto& given) { return row(given.first).unattended; });
}

bool CommandLine::fog_of_war() const {
    return !has("--no-fow") && !has("--no-fog");
}

std::vector<std::string> CommandLine::lasting() const {
    std::vector<std::string> out;
    for (const std::string_view name :
         {"--fa-path", "--faf-data", "--content-profile", "--config", "--log-level", "--no-fow", "--no-fog",
          "--no-decals", "--no-water", "--window-mode", "--width", "--height", "--show-window", "--lan",
          "--match-thread", "--match-begin-later"}) {
        const auto it = given_.find(row(name).name);
        if (it == given_.end()) continue;
        out.emplace_back(name);
        const Option& option = row(name);
        if (option.kind == Kind::Flag) continue;
        const bool path = option.value == "folder" || option.value == "file";
        out.push_back(path && !it->second.empty() ? std::filesystem::absolute(it->second).string() : it->second);
    }
    out.insert(out.end(), others_.begin(), others_.end());
    return out;
}

std::vector<const Option*> CommandLine::tests() const {
    std::vector<const Option*> out;
    for (const auto& [name, value] : given_)
        if (const Option& option = row(name); option.group == Group::Test)
            out.push_back(&option);
    return out;
}

} // namespace osc::cli
