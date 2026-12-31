// A command line that means something else than it says is refused.

#include "config/command_line.hpp"
#include "config/host_config.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

using osc::cli::CommandLine;
using osc::cli::Group;
using osc::cli::Kind;
using osc::cli::Needs;
using osc::cli::Screen;

namespace {

CommandLine parse(std::vector<const char*> args) {
    args.insert(args.begin(), "opensupcom");
    return CommandLine(static_cast<int>(args.size()), args.data());
}

/// The one thing that is wrong with it, or how many things are.
std::string error(const std::vector<const char*>& args) {
    const auto errors = parse(args).errors();
    return errors.size() == 1 ? errors[0]
                              : std::to_string(errors.size()) + " errors";
}

const char* const kMap = "/maps/SCMP_009/SCMP_009_scenario.lua";

/// The options that --help or --help-tests prints.
std::set<std::string> printed(bool with_tests) {
    std::set<std::string> names;
    std::istringstream lines(osc::cli::usage(with_tests));
    for (std::string line; std::getline(lines, line);)
        if (line.starts_with("  --")) names.insert(line.substr(2, line.find(' ', 2) - 2));
    return names;
}

/// The options that the files behind ctest hand to the engine: what follows the
/// engine in a command, and every `--...-test` wherever it is put together. What
/// follows a .py is for that tool.
std::set<std::string> given_by_ctest() {
    namespace fs = std::filesystem;
    const fs::path root = OSC_SOURCE_DIR;
    std::vector<fs::path> files = {root / "tests" / "CMakeLists.txt"};
    for (const char* folder : {"tests", "tools"})
        for (const auto& entry : fs::directory_iterator(root / folder))
            if (entry.path().extension() == ".cmake" || entry.path().extension() == ".sh")
                files.push_back(entry.path());

    static const std::regex option("--[a-z0-9][a-z0-9-]*"), keyword("[A-Z]+(_[A-Z]+)*");
    std::set<std::string> given;
    for (const auto& file : files) {
        enum { Nobody, Engine, Tool } reader = Nobody;
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            for (std::string word; words >> word && !word.starts_with('#');) {
                if (word.find(".py") != std::string::npos) reader = Tool;
                else if (reader != Tool && (word.find("ENGINE") != std::string::npos ||
                                            word.find("$<TARGET_FILE:opensupcom>") != std::string::npos))
                    reader = Engine;
                else if (reader == Engine && std::regex_match(word, keyword)) reader = Nobody;
                std::smatch m;
                if (std::regex_search(word, m, option) &&
                    (reader == Engine || (reader == Nobody && m.str().ends_with("-test"))))
                    given.insert(m.str());
                if (word.ends_with(')')) reader = Nobody;
            }
            // A line of a shell script ends its command, unless it says otherwise.
            if (file.extension() == ".sh" && !line.ends_with('\\')) reader = Nobody;
        }
    }
    return given;
}

} // namespace

TEST_CASE("Command line: what is not an option ends the run", "[cli]") {
    CHECK(error({"--pitch", "0.9"}) == "there is no option --pitch");
    CHECK(error({"--map=/maps/x"}) == "there is no option --map=/maps/x");
    // What zsh makes of an unquoted $EXTRA: one argument.
    CHECK(error({"--map /maps/x"}) == "there is no option --map /maps/x");
    CHECK(parse({"--one", "--two"}).errors().size() == 2);
}

TEST_CASE("Command line: a value has to be there", "[cli]") {
    CHECK(error({"--map"}) == "--map needs a value: <path>");
    CHECK(error({"--ticks", "10", "--map"}) == "--map needs a value: <path>");
    // "--ticks" is no map.
    CHECK(error({"--map", "--ticks", "10"}) == "--map needs a value: <path>");
    CHECK(error({"--map", ""}) == "--map needs a value: <path>");
    // An empty folder is src/config's to complain about: it knows whether the
    // folder may be left empty.
    CHECK(parse({"--faf-data", ""}).errors().empty());
}

TEST_CASE("Command line: a number has to be one, and in range", "[cli]") {
    CHECK(error({"--ticks", "10x"}) == "--ticks: '10x' is not a whole number");
    CHECK(error({"--ticks", "1.5"}) == "--ticks: '1.5' is not a whole number");
    CHECK(error({"--ticks", "-1"}) == "--ticks: -1 is not between 0 and 1000000");
    CHECK(error({"--mp-port", "70000"}) == "--mp-port: 70000 is not between 1 and 65535");
    CHECK(error({"--camera-x", "left"}) == "--camera-x: 'left' is not a number");
    CHECK(error({"--camera-x", "nan"}) == "--camera-x: 'nan' is not a number");
    CHECK(error({"--capture-frames", "60,,90"}) == "--capture-frames: '' is not a whole number");
    CHECK(error({"--map", kMap, "--army-factions", "1,5"}) ==
          "--army-factions: 5 is not between 1 and 4");
    CHECK(error({"--seed", "0x"}) == "--seed: '0x' is not a number of 64 bits");
    CHECK(error({"--seed", "18446744073709551616"}) ==
          "--seed: '18446744073709551616' is not a number of 64 bits");
}

TEST_CASE("Command line: good values are read back", "[cli]") {
    const auto args = parse({"--map", kMap, "--camera-x", "-12.5", "--camera-pan-frame",
                             "7", "--capture-frames", "180,60", "--seed", "0xFFFFFFFFFFFFFFFF",
                             "--army-factions", "1,4", "--army-teams", "2,3", "--victory", "sandbox"});
    REQUIRE(args.errors().empty());
    CHECK(args.text("--map") == kMap);
    CHECK(args.number("--camera-x", 0) == -12.5);
    CHECK(args.number("--camera-z", 3) == 3);
    CHECK(args.integer("--camera-pan-frame", -1) == 7);
    CHECK(args.list("--capture-frames") == std::vector<int>{180, 60});
    CHECK(args.list("--army-factions") == std::vector<int>{1, 4});
    CHECK(args.list("--army-teams") == std::vector<int>{2, 3});
    CHECK(args.text("--victory") == "sandbox");
    CHECK(args.seed("--seed") == ~std::uint64_t{0});
    CHECK_FALSE(args.unattended());
    CHECK(args.tests().empty());

    const auto twice = parse({"--map", "/maps/other.lua", "--ticks", "5", "--map", kMap, "--ticks", "7"});
    REQUIRE(twice.errors().empty());
    CHECK(twice.text("--map") == kMap);
    CHECK(twice.integer("--ticks", 0) == 7);
}

TEST_CASE("Command line: retail's switches pass through", "[cli]") {
    // As the FAF client starts the game; HasCommandLineArg reads them.
    const auto args = parse({"/init", "init_faf.lua", "/nobugreport", "-psn_0_12345",
                             "/clan", "ABC", "--", "--no-fow"});
    CHECK(args.errors().empty());
    CHECK_FALSE(args.fog_of_war());
}

TEST_CASE("Command line: a test that cannot run is refused", "[cli]") {
    CHECK(error({"--aa-test"}) == "--aa-test needs --map <path>");
    CHECK(error({"--combo-test", "--map", kMap}) ==
          "--combo-test starts from the main menu: leave out --map");
    CHECK(error({"--map", kMap, "--replay", "x"}) == "--replay has its own map: leave out --map");
    CHECK(error({"--map", kMap, "--acu-path-test"}) == "--acu-path-test needs --ai-skirmish");
    CHECK(error({"--ai-armies", "4", "--ticks", "5"}) == "--ai-armies needs --map <path>");
    CHECK(error({"--map", kMap, "--capture-unit", "uel0001"}) ==
          "--capture-unit needs --capture-frames <a,b,...>");
    CHECK(error({"--map", kMap, "--capture-frames", "60", "--ticks", "5"}) ==
          "--capture-frames needs a window to draw in: leave out --ticks and the tests");
    CHECK(error({"--map", kMap, "--capture-frames", "60", "--aa-test"}) ==
          "--capture-frames needs a window to draw in: leave out --ticks and the tests");
    // Every test in the table says what it needs, and is refused without it.
    for (const auto& option : osc::cli::options()) {
        if (option.group != Group::Test) continue;
        INFO(option.name);
        CHECK(option.kind == Kind::Flag);
        const std::string name(option.name);
        const bool alone = parse({name.c_str()}).errors().empty();
        CHECK(alone == (option.needs == Needs::Nothing || option.needs == Needs::NoMap));
        const bool on_map = parse({name.c_str(), "--map", kMap}).errors().empty();
        CHECK(on_map == (option.needs == Needs::Nothing || option.needs == Needs::Map));
    }
}

TEST_CASE("Command line: nobody watches a test", "[cli]") {
    // These open no window.
    std::set<std::string> tests;
    for (const auto& option : osc::cli::options()) {
        INFO(option.name);
        if (option.name.ends_with("-test")) CHECK(option.group == Group::Test);
        if (option.group != Group::Test) continue;
        tests.emplace(option.name);
        CHECK(option.unattended);
    }
    // They are what --help-tests prints beyond --help, no more and no fewer.
    auto help = printed(false);
    for (const auto& name : tests) {
        INFO(name);
        CHECK(help.insert(name).second);
    }
    CHECK(help == printed(true));
    CHECK(parse({"--map", kMap, "--naval-test"}).unattended());
    CHECK(parse({"--map", kMap, "--ai-skirmish"}).unattended());
    CHECK_FALSE(parse({"--map", kMap}).unattended());
}

TEST_CASE("Command line: the table has every option that ctest gives the engine", "[cli]") {
    // A row that is gone, or a table that is empty or half read, would leave the
    // case above with fewer tests to look at and just as content.
    const auto given = given_by_ctest();
    REQUIRE_FALSE(given.empty());
    const auto& table = osc::cli::options();
    for (const auto& name : given) {
        INFO(name);
        const auto row = std::find_if(table.begin(), table.end(),
                                      [&name](const auto& option) { return option.name == name; });
        CHECK(row != table.end());
        if (row != table.end() && name.ends_with("-test")) CHECK(row->group == Group::Test);
    }
}

TEST_CASE("Command line: a window opens for a player and for --show-window", "[cli]") {
    // What may stand on the command line of a run that opens a window by itself.
    // Everything else is a test, a tool or a capture. A new option that belongs
    // here is added by hand; one that is forgotten opens no window.
    const std::set<std::string_view> played = {
        "--profile", "--instrument", "--builder-debug", "--ai-personality",
        "--contract-file", "--deprecation-evidence", "--loader-manifest",
        "--lan", "--lan-window-host", "--lan-window-join", "--mp-port"};
    CHECK(parse({}).screen() == Screen::Shown);
    CHECK(parse({"--map", kMap}).screen() == Screen::Shown);
    CHECK(parse({"--map", kMap, "--ticks", "10"}).screen() == Screen::None);
    for (const auto& option : osc::cli::options()) {
        INFO(option.name);
        const std::string name(option.name);
        std::vector<const char*> alone = {name.c_str()};
        if (option.kind == Kind::IntList) alone.push_back("1");
        else if (option.kind == Kind::Text) alone.push_back("x");
        else if (option.kind != Kind::Flag) alone.push_back("2");
        const auto with = [&](std::vector<const char*> more) {
            more.insert(more.begin(), alone.begin(), alone.end());
            return parse(more);
        };
        if (option.group == Group::Test || option.unattended) {
            CHECK(with({}).screen() == Screen::None);
            CHECK(with({"--map", kMap}).screen() == Screen::None);
            CHECK(with({"--show-window"}).screen() == Screen::None);
        } else if (option.name != "--show-window" && option.group != Group::Game &&
                   option.group != Group::Window && !played.contains(option.name)) {
            const auto args = with({});
            CHECK((args.screen() != Screen::Shown || !args.errors().empty()));
        }
        // With OSC_NO_WINDOW nothing opens one unasked, and nothing that opens
        // none is refused for it.
        std::vector<const char*> full = alone;
        full.insert(full.begin(), "opensupcom");
        const CommandLine asked(static_cast<int>(full.size()), full.data(), true);
        const auto free = with({});
        if (option.name == "--show-window") CHECK(asked.errors().empty());
        else if (asked.screen() == Screen::Shown) CHECK_FALSE(asked.errors().empty());
        else CHECK(asked.errors() == free.errors());
    }
    CHECK(error({"--map", kMap, "--camera-x", "100"}) ==
          "--camera-x is for pictures: add --capture-frames <a,b,...>, or --show-window to watch");
    CHECK(parse({"--camera-x", "100", "--show-window"}).errors().empty());
    CHECK(parse({"--first-run-autoapply", "/x"}).screen() == Screen::Hidden);
    CHECK(parse({"--setup"}).screen() == Screen::Shown);
    CHECK(parse({"--setup", "--first-run-back"}).screen() == Screen::Hidden);
    CHECK(parse({"--capture-frames", "60"}).screen() == Screen::Hidden);
    CHECK(parse({"--capture-frames", "60", "--show-window"}).screen() == Screen::Shown);
}

TEST_CASE("Command line: what goes along when the program starts itself again", "[cli]") {
    using Line = std::vector<std::string>;
    CHECK(parse({}).lasting().empty());
    // On Windows a whole path has a drive.
    const std::string whole = std::filesystem::absolute("/a b/config.json").string();
    CHECK(parse({"--config", whole.c_str(), "--log-level", "debug"}).lasting() ==
          Line{"--config", whole, "--log-level", "debug"});
    // The last one counts, as it did for this run, and the original's own go along as they are.
    CHECK(parse({"--width", "800", "--lan", "/nomusic", "--width", "900", "/log", "x.sclog"}).lasting() ==
          Line{"--width", "900", "--lan", "/nomusic", "/log", "x.sclog"});
    // A match, pictures and what the setup screen is to decide do not; nor that screen itself, which whoever
    // asks for it puts there.
    CHECK(parse({"--map", kMap, "--seed", "1", "--record", "/r", "--capture-frames", "1", "--capture-dir", "/c",
                 "--init", "/i.lua", "--setup", "--no-fow"}).lasting() == Line{"--no-fow"});
    // No test, whatever is added to the table.
    for (const auto& option : osc::cli::options()) {
        if (option.group != Group::Test && option.group != Group::Report && option.group != Group::Capture) continue;
        INFO(option.name);
        const std::string name(option.name);
        CHECK(parse({name.c_str(), option.kind == Kind::Flag ? "/x" : "1"}).lasting() ==
              (option.kind == Kind::Flag ? Line{"/x"} : Line{}));
    }
    // The next one may have another working folder: an app has none of its own.
    const auto config = parse({"--config", "here.json"}).lasting();
    REQUIRE(config.size() == 2);
    CHECK(std::filesystem::path(config[1]) == std::filesystem::absolute("here.json"));
}

TEST_CASE("Command line: fog of war is on unless it is switched off", "[cli]") {
    CHECK(parse({}).fog_of_war());
    CHECK_FALSE(parse({"--no-fow"}).fog_of_war());
    CHECK_FALSE(parse({"--no-fog"}).fog_of_war());
}

TEST_CASE("Command line: one table, and --help prints it", "[cli]") {
    std::set<std::string_view> names;
    const std::string all = osc::cli::usage(true), usual = osc::cli::usage(false);
    for (const auto& option : osc::cli::options()) {
        INFO(option.name);
        CHECK(names.insert(option.name).second);
        CHECK(option.name.starts_with("--"));
        CHECK_FALSE(option.help.empty());
        CHECK(option.value.empty() == (option.kind == Kind::Flag));
        const std::string line = "\n  " + std::string(option.name) + " ";
        CHECK(all.find(line) != std::string::npos);
        CHECK((usual.find(line) == std::string::npos) == (option.group == Group::Test));
    }
    // src/config reads its settings from the same command line. Each has its row here, with a
    // value, or it would be refused as unknown.
    for (const auto& field : osc::config::field_registry()) {
        if (field.cli_flag.empty()) continue;
        INFO(field.cli_flag);
        const auto* option = osc::cli::find(field.cli_flag);
        REQUIRE(option);
        CHECK(option->kind == Kind::Text);
    }
}
