// The log a player sends with a bug report: the one of the match that went
// wrong, with what we would have to ask for, and without who they are.

#include <catch2/catch_test_macros.hpp>

#include "content/game_version.hpp"
#include "core/game_profile.hpp"
#include "core/game_state.hpp"
#include "core/log.hpp"
#include "lua/mp_net_state.hpp"
#include "platform/system_facts.hpp"

#include <spdlog/sinks/ostream_sink.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string text_of(const fs::path& file) {
    std::ifstream in(file); // as text: on Windows the lines end in "\r\n"
    return {std::istreambuf_iterator<char>(in), {}};
}

fs::path fresh(const char* name) {
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "player-log" / name;
    fs::remove_all(dir);
    return dir;
}

/// One start of the game that logs `line` and ends.
void play(const fs::path& dir, const std::string& line, bool watched = true) {
    osc::log::start(dir, watched, spdlog::level::info, "a test", {});
    spdlog::info("{}", line);
    osc::log::shutdown();
}

/// What is logged while it lives.
struct Listen {
    std::ostringstream text;
    std::shared_ptr<spdlog::logger> before = spdlog::default_logger();
    Listen() {
        spdlog::set_default_logger(std::make_shared<spdlog::logger>(
            "listen", std::make_shared<spdlog::sinks::ostream_sink_mt>(text)));
    }
    ~Listen() { spdlog::set_default_logger(before); }
};

/// The part of a 32-bit Windows program that program_version() reads: one
/// section at 0x1000 with a double, the format and the call that prints them.
std::string program(double major, unsigned patch, bool wide) {
    const auto number = [](unsigned v) {
        std::string s(4, '\0');
        for (int i = 0; i < 4; i++) s[size_t(i)] = char(v >> (8 * i) & 255);
        return s;
    };
    constexpr unsigned kBase = 0x400000, kAddress = 0x1000, kOffset = 0x200;
    std::string file(0x400, '\0');
    const auto put = [&file](size_t at, const std::string& s) { file.replace(at, s.size(), s); };
    put(0x3c, number(0x80));                  // where the header is
    put(0x80 + 6, std::string(1, '\1'));      // one section
    put(0x80 + 20, std::string(1, '\x60'));   // size of the optional header
    put(0x80 + 24 + 28, number(kBase));
    put(0x80 + 24 + 0x60 + 12, number(kAddress) + number(0x200) + number(kOffset));
    std::string value(8, '\0');
    std::memcpy(value.data(), &major, 8);
    put(kOffset, value);
    put(kOffset + 16, "%1.1f.%i");
    put(kOffset + 64, "\xdd\x05" + number(kBase + kAddress) +
                          (wide ? "\x68" + number(patch) : "\x6a" + std::string(1, char(patch))) +
                          "\x83\xec\x08\xdd\x1c\x24\x68" + number(kBase + kAddress + 16));
    return file;
}

fs::path written(const char* name, const std::string& bytes) {
    const auto dir = fresh(name);
    fs::create_directories(dir);
    std::ofstream(dir / "game.exe", std::ios::binary) << bytes;
    return dir / "game.exe";
}

} // namespace

TEST_CASE("the logs of the last starts are kept, the oldest goes first", "[log][player-log]") {
    const auto dir = fresh("kept");
    const int starts = osc::log::kEarlierLogs + 3;
    for (int n = 1; n <= starts; n++) play(dir, "this is start " + std::to_string(n) + ".");

    CHECK(text_of(dir / "opensupcom.log").find("start " + std::to_string(starts) + ".") !=
          std::string::npos);
    for (int ago = 1; ago <= osc::log::kEarlierLogs; ago++) {
        const auto text = text_of(dir / ("opensupcom." + std::to_string(ago) + ".log"));
        INFO("ago " << ago);
        CHECK(text.find("start " + std::to_string(starts - ago) + ".") != std::string::npos);
    }
    CHECK(std::distance(fs::directory_iterator(dir), {}) == osc::log::kEarlierLogs + 1);
}

TEST_CASE("Show the log means the last match, not the start that asks", "[log][player-log]") {
    const auto dir = fresh("shown");
    const auto shown = [&] { return osc::log::of_last_match(dir).filename().string(); };
    const auto play_a_match = [&] {
        osc::log::start(dir, true, spdlog::level::info, "a test", {});
        osc::GameStateManager state;
        state.transition_to(osc::GameState::FRONT_END, nullptr);
        state.transition_to(osc::GameState::LOADING, nullptr); // and there it crashes
        osc::log::shutdown();
    };
    CHECK(shown() == "opensupcom.log"); // before there is any
    play(dir, "the setup screen of the first start");
    CHECK(shown() == "opensupcom.log");
    play(dir, "the setup screen again");
    CHECK(shown() == "opensupcom.1.log");
    play_a_match();
    play(dir, "the menu, and in it Change...");
    play(dir, "the setup screen that this leads to");
    CHECK(shown() == "opensupcom.2.log");
    play_a_match();
    play(dir, "the setup screen with the Option key");
    CHECK(shown() == "opensupcom.1.log");
}

TEST_CASE("a run nobody watches leaves the player's logs alone", "[log][player-log]") {
    const auto dir = fresh("unattended");
    play(dir, "the match that went wrong");
    play(dir, "the next one");
    for (int n = 0; n < osc::log::kEarlierLogs + 1; n++) play(dir, "a test", false);
    CHECK(text_of(dir / "opensupcom.log").find("the next one") != std::string::npos);
    CHECK(text_of(dir / "opensupcom.1.log").find("the match that went wrong") !=
          std::string::npos);
    CHECK_FALSE(fs::exists(dir / "opensupcom.2.log"));
    CHECK(text_of(dir / "opensupcom-unattended.log").find("a test") != std::string::npos);
}

#ifndef _WIN32
TEST_CASE("what was logged a second before a crash is in the file", "[log][player-log]") {
    const auto dir = fresh("crash");
    osc::log::shutdown(); // no thread of an earlier case may hold a lock in the child
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        osc::log::start(dir, true, spdlog::level::info, "a test", {});
        spdlog::info("the last thing that happened");
        ::sleep(3);
        ::kill(::getpid(), SIGKILL); // no destructor, no handler, no flush
    }
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFSIGNALED(status));
    CHECK(text_of(dir / "opensupcom.log").find("the last thing that happened") !=
          std::string::npos);
    play(dir, "started again");
    CHECK(text_of(dir / "opensupcom.1.log").find("the last thing that happened") !=
          std::string::npos);
}
#endif

TEST_CASE("the log file has ~ for the home folder", "[log][player-log]") {
    const auto dir = fresh("home");
    osc::log::start(dir, true, spdlog::level::info, "a test", {"/Users/someone.else/", "/Users/someone"});
    spdlog::info("FA path: /Users/someone.else/Games/FA [config]");
    spdlog::warn("'/Users/someone/x' and /users/SOMEONE.ELSE/y");
    osc::log::shutdown();
    const auto text = text_of(dir / "opensupcom.log");
    CHECK(text.find("FA path: ~/Games/FA [config]") != std::string::npos);
    CHECK(text.find("'~/x' and ~/y") != std::string::npos);

    using osc::log::without_home;
    const std::vector<std::string> home = {"/Users/someone"};
    CHECK(without_home("at /Users/someone.", home) == "at ~.");
    CHECK(without_home("/Users/someone:/Users/someone", home) == "~:~");
    for (const char* other : {"/Users/someones/x", "/Users/someone-2/x", "/Users/someone.b/x",
                              "/Users/someone\xc3\xa9/x", "/Users", "/User/someone"})
        CHECK(without_home(other, home) == other);
    const std::vector<std::string> windows = {R"(C:\Users\Someone)"};
    CHECK(without_home(R"(C:\Users\Someone\AppData c:/users/someone/x)", windows) == R"(~\AppData ~/x)");
    // Nothing that would match half of every path.
    CHECK(without_home("/a/b", {"", "/", "/a"}) == "/a/b");
}

TEST_CASE("the log file names no other user and no address", "[log][player-log]") {
    // Text, and what is left of it.
    const std::vector<std::pair<const char*, const char*>> cases = {
        // The settings FAF's client wrote on a Windows computer.
        {R"(vault 'C:\Users\Someone\Documents\My Games' is not there)",
         R"(vault 'C:\Users\...\Documents\My Games' is not there)"},
        {R"(C:/users/Some One/AppData)", R"(C:/users/.../AppData)"},
        {R"(D:\Documents and Settings\someone\x)", R"(D:\Documents and Settings\...\x)"},
        {R"("C:\\Users\\Someone O'ne\\x")", R"("C:\\Users\\...\\x")"},
        {"'/Users/someone' and '/home/someone.b/x'", "'/Users/...' and '/home/.../x'"},
        {"~/.wine/drive_c/users/someone/x, /Volumes/Games/Users/someone/y",
         "~/.wine/drive_c/users/.../x, /Volumes/Games/Users/.../y"},
        {"JOIN 192.0.2.20:15000, then 198.51.100.7.", "JOIN (address):15000, then (address)."},
        {"peer 203.0.113.9", "peer (address)"},
    };
    const auto dir = fresh("others");
    osc::log::start(dir, true, spdlog::level::info, "a test", {"/Users/me"});
    for (const auto& [text, left] : cases) spdlog::warn("{}", text);
    osc::log::shutdown();
    const auto text = text_of(dir / "opensupcom.log");
    for (const auto& [given, left] : cases) {
        INFO(given);
        CHECK(text.find(std::string("] ") + left + "\n") != std::string::npos);
        CHECK(osc::log::without_owner(given, {}) == left);
    }
    // Not a person, not another computer, not an address.
    for (const char* same :
         {"/Users/Shared/Games", "C:\\Users\\Public\\x", "/textures/ui/home/icon.dds", "/usershome/x",
          "127.0.0.1:15000", "0.0.0.0", "version 1.5.3599.0", "1.2.3", "1.2.3.4.5", "x1.2.3.4",
          "300.1.1.1", "macOS 27.3.0", "", "/Users/", "/home"})
        CHECK(osc::log::without_owner(same, {}) == same);
}

TEST_CASE("the last error is there for the player when the log is closed", "[log][player-log]") {
    const auto dir = fresh("last-error");
    osc::log::start(dir, true, spdlog::level::info, "a test", {});
    CHECK(osc::log::last_error().empty());
    spdlog::warn("a warning");
    CHECK(osc::log::last_error().empty());
    spdlog::error("the first reason");
    spdlog::error("the {} reason", "second");
    spdlog::info("goodbye");
    osc::log::shutdown();
    CHECK(osc::log::last_error() == "the second reason");
    play(dir, "another start");
    CHECK(osc::log::last_error().empty());
}

TEST_CASE("the log does not say whose game was joined", "[log][player-log][net]") {
    Listen log;
    // Nobody listens on port 1 of this computer, so the answer is there at once.
    CHECK_FALSE(osc::lua::mp_begin_join("127.0.0.1", 1));
    CHECK(log.text.str().find("JoinGame") != std::string::npos);
    CHECK(log.text.str().find("127.0.0.1") == std::string::npos);
}

TEST_CASE("a long run fills its log to the limit and keeps both ends", "[log][player-log]") {
    const auto dir = fresh("full");
    fs::create_directories(dir);
    const auto file = dir / "a.log";
    const size_t limit = 4000;
    const int lines = 1000;
    size_t largest = 0, before = 0;
    int shortened = 0;
    osc::log::init(file, spdlog::level::info, {}, limit);
    spdlog::default_logger()->sinks().front()->set_level(spdlog::level::off);
    for (int n = 0; n < lines; n++) {
        spdlog::info("line {} of a long match", n);
        spdlog::default_logger()->flush();
        const auto size = size_t(fs::file_size(file));
        largest = std::max(largest, size);
        if (size < before) { // the middle has just gone, and not what happened last
            shortened++;
            CHECK(text_of(file).find("line " + std::to_string(n - 20) + " of") != std::string::npos);
        }
        before = size;
    }
    osc::log::shutdown();
    CHECK(shortened > 1);
    CHECK(largest <= limit);
    CHECK(largest > limit / 2);

    std::istringstream in(text_of(file));
    std::vector<int> kept;
    int notes = 0;
    for (std::string line; std::getline(in, line);) {
        const auto at = line.find("line ");
        if (line.find("left out") != std::string::npos) notes++;
        else if (line.find(" of a long match") != std::string::npos)
            kept.push_back(std::stoi(line.substr(at + 5)));
        else CHECK(line.find("(build ") != std::string::npos); // the first line
    }
    CHECK(notes == 1);
    REQUIRE(kept.size() > 10);
    CHECK(kept.front() == 0);
    CHECK(kept.back() == lines - 1);
    CHECK(std::is_sorted(kept.begin(), kept.end()));
    CHECK(std::distance(fs::directory_iterator(dir), {}) == 1); // nothing left beside it

    // Where the shorter one cannot be written, the long one goes on.
    const auto stuck = dir / "b.log";
    fs::create_directories(dir / "b.log.tmp" / "in the way");
    osc::log::init(stuck, spdlog::level::info, {}, limit);
    spdlog::default_logger()->sinks().front()->set_level(spdlog::level::off);
    for (int n = 0; n < lines; n++) spdlog::info("line {} of a long match", n);
    osc::log::shutdown();
    const auto all = text_of(stuck);
    CHECK(std::count(all.begin(), all.end(), '\n') == lines + 1);

    // The player's own log has the limit that is written in the header.
    osc::log::start(dir, true, spdlog::level::info, "a test", {});
    spdlog::default_logger()->sinks().front()->set_level(spdlog::level::off);
    const std::string long_line(100'000, 'x');
    for (size_t n = 0; n <= osc::log::kLogLimit / long_line.size(); n++) spdlog::info(long_line);
    spdlog::info("the end");
    osc::log::shutdown();
    CHECK(fs::file_size(dir / "opensupcom.log") <= osc::log::kLogLimit);
    CHECK(text_of(dir / "opensupcom.log").find("the end") != std::string::npos);
}

// FAF's script that writes the use of memory into the log cannot do without it.
TEST_CASE("the heap's use is known on every system, and grows with what is allocated", "[player-log]") {
    const auto before = osc::platform::heap_use();
    REQUIRE(before);
    CHECK(before->in_use > 0);
    CHECK(before->committed >= before->in_use);
    const std::vector<char> more(64 << 20, 'x');
    [[maybe_unused]] static const void* volatile seen = more.data(); // or the compiler leaves it out
    const auto after = osc::platform::heap_use();
    REQUIRE(after);
    CHECK(after->in_use >= before->in_use + more.size() / 2);
}

TEST_CASE("the head of the log names the system and not its owner", "[log][player-log]") {
    const auto dir = fresh("head");
    const auto facts = osc::platform::system_facts();
    osc::log::start(dir, true, spdlog::level::info, facts, {});
    osc::log::shutdown();
    std::istringstream lines(text_of(dir / "opensupcom.log"));
    std::string first, second;
    std::getline(lines, first);
    std::getline(lines, second);
    CHECK(first.find(osc::log::build_stamp()) != std::string::npos);
    CHECK(first.find(std::string("OpenSupcom v") + osc::log::version() + " ") != std::string::npos);
    CHECK(second.find("System:") != std::string::npos);
    CHECK(second.find(facts) != std::string::npos);

    INFO(facts);
    CHECK(facts.find(" GB") != std::string::npos);
    CHECK(facts.find(" 0 GB") == std::string::npos);
#ifdef __APPLE__
    CHECK(facts.rfind("macOS ", 0) == 0);
    CHECK(std::isdigit(static_cast<unsigned char>(facts[6])));
    CHECK(facts.find("Mac", 6) != std::string::npos); // the model
#endif
    const auto homes = osc::platform::home_folders();
    REQUIRE_FALSE(homes.empty());
    for (const auto& home : homes) CHECK(facts.find(home) == std::string::npos);
#ifndef _WIN32
    char host[256] = {};
    REQUIRE(gethostname(host, sizeof host - 1) == 0);
    if (std::strlen(host) > 3) CHECK(facts.find(host) == std::string::npos);
#endif
}

TEST_CASE("the version of the game is read out of its program", "[content][player-log]") {
    using osc::content::program_version;
    // Two numbers, in the two ways the compiler passes the second one.
    CHECK(program_version(written("version-byte", program(2.5, 7, false))) == "2.5.7");
    CHECK(program_version(written("version-word", program(1.5, 3836, true))) == "1.5.3836");

    CHECK(program_version(fresh("version-none") / "game.exe").empty());
    CHECK(program_version(written("version-empty", "")).empty());
    CHECK(program_version(written("version-text", "%1.1f.%i and no program")).empty());
    const auto whole = program(2.5, 7, false);
    for (size_t size = 0; size < whole.size(); size += 7) {
        INFO(size);
        const auto version = program_version(written("version-cut", whole.substr(0, size)));
        CHECK((version.empty() || version == "2.5.7"));
    }
    const char* installed = std::getenv("OSC_FA_PATH");
    if (installed != nullptr && fs::exists(fs::path(installed) / "bin" / "SupremeCommander.exe")) {
        const auto version = program_version(fs::path(installed) / "bin" / "SupremeCommander.exe");
        INFO(version);
        CHECK(std::count(version.begin(), version.end(), '.') == 2);
    }
}

TEST_CASE("the version of FAF is read out of its version.lua", "[content][player-log]") {
    using osc::content::faf_version;
    CHECK(faf_version("-- text\nlocal GameType = \"FAF\"  -- why\n"
                      "local Commit = '0123456789abcdef'\nlocal Version = \"4711\"\n") ==
          "4711 (FAF, 01234567)");
    CHECK(faf_version("\nlocal Version = '4711'") == "4711 (no type, no commit)");
    CHECK(faf_version("").empty());
    CHECK(faf_version("\nlocal Version = ").empty());
    CHECK(faf_version("\nlocal Version = \"4711").empty());
}

TEST_CASE("the log says which game is played once that is known", "[profile][player-log]") {
    const auto saved = osc::game_profile();
    const auto vanilla = [](std::string_view) { return false; };
    const auto faf = [](std::string_view p) { return p == "/lua/sim/NavUtils.lua"; };
    Listen log;
    osc::detect_game_profile(vanilla); // the setup screen looks at a folder
    CHECK(log.text.str().empty());
    osc::adopt_game_profile(faf);
    CHECK(osc::game_profile() == osc::GameProfile::FafExe);
    CHECK(log.text.str().find("[profile] faf-exe") != std::string::npos);
    CHECK(log.text.str().find("vanilla-exe") == std::string::npos);
    osc::adopt_game_profile(vanilla);
    CHECK(osc::game_profile() == osc::GameProfile::VanillaExe);
    CHECK(log.text.str().find("[profile] vanilla-exe") != std::string::npos);
    osc::set_game_profile(saved);
}
