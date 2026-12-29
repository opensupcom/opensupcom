// A log that cannot be written must not end the program: started from the Finder it works in
// "/", where nobody may write.

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <spdlog/spdlog.h>

#include "app/session_runtime.hpp"
#include "core/check.hpp"
#include "core/log.hpp"
#include "platform/platform_paths.hpp"

#ifndef _WIN32
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string read_whole_file(const fs::path& file) {
    std::ifstream in(file);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

// A new folder for each test.
fs::path fresh_case_dir(const char* name) {
    const fs::path dir = fs::path(OSC_TEST_TMP_DIR) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

}  // namespace

TEST_CASE("an unwritable log path is survivable", "[core][log]") {
    // "/" may not be written to on any system.
    REQUIRE_NOTHROW(osc::log::init("/osc-test-must-not-be-writable.log"));

    // It goes to the console all the same.
    REQUIRE_NOTHROW(spdlog::info("this must not throw either"));
    CHECK_FALSE(fs::exists("/osc-test-must-not-be-writable.log"));
}

TEST_CASE("a writable log path still produces a file", "[core][log]") {
    // And where it can be written it is.
    const fs::path dir = fresh_case_dir("log-init");
    const fs::path file = dir / "opensupcom.log";

    REQUIRE_NOTHROW(osc::log::init(file));
    spdlog::info("hello");
    spdlog::default_logger()->flush();

    REQUIRE(fs::exists(file));
    CHECK(fs::file_size(file) > 0);
}

TEST_CASE("the default log level filters debug", "[core][log]") {
    // Without --log-level debug there is no debug in the file, because that is a hundred times
    // as much as the rest.
    const fs::path file = fresh_case_dir("log-level-default") / "opensupcom.log";

    REQUIRE_NOTHROW(osc::log::init(file));  // level defaults to info
    spdlog::debug("a debug line that must not land");
    spdlog::info("an info line that must land");
    spdlog::default_logger()->flush();

    const std::string text = read_whole_file(file);
    CHECK(text.find("an info line that must land") != std::string::npos);
    CHECK(text.find("a debug line that must not land") == std::string::npos);
}

TEST_CASE("debug is opt-in via the init level", "[core][log]") {
    const fs::path file = fresh_case_dir("log-level-debug") / "opensupcom.log";

    REQUIRE_NOTHROW(osc::log::init(file, spdlog::level::debug));
    spdlog::debug("debug line, requested");
    spdlog::info("info line");
    spdlog::default_logger()->flush();

    const std::string text = read_whole_file(file);
    CHECK(text.find("debug line, requested") != std::string::npos);
    CHECK(text.find("info line") != std::string::npos);
}

TEST_CASE("warn level silences info but keeps warnings", "[core][log]") {
    const fs::path file = fresh_case_dir("log-level-warn") / "opensupcom.log";

    REQUIRE_NOTHROW(osc::log::init(file, spdlog::level::warn));
    spdlog::info("info, filtered at warn");
    spdlog::warn("warning that must land");
    spdlog::default_logger()->flush();

    const std::string text = read_whole_file(file);
    CHECK(text.find("warning that must land") != std::string::npos);
    CHECK(text.find("info, filtered at warn") == std::string::npos);
}

TEST_CASE("a session-owned destructor may log, because logging outlives the "
          "session", "[core][log]") {
    // The log is closed last, by a guard that main() makes first, so that everything that is
    // destroyed before it may still log. Here as in main():
    //   guard    made first, destroyed last
    //   owned    logs while it is destroyed, after the match is gone
    //   session  the real SessionRuntime
    // Afterwards the file has that line.
    const fs::path file = fresh_case_dir("log-teardown") / "opensupcom.log";
    osc::log::init(file);

    struct SessionOwned {
        explicit SessionOwned(const char* tag) : tag_(tag) {}
        ~SessionOwned() { spdlog::info("{} destructor logged", tag_); }
        const char* tag_;
    };

    {
        osc::log::ShutdownGuard guard;  // first declared, last destroyed
        SessionOwned owned("session-owned");  // logs AFTER the session dies
        osc::SessionRuntime session;    // the session, destroyed before owned

        spdlog::info("during session");
        // And one from before.
        spdlog::default_logger()->flush();
        CHECK(read_whole_file(file).find("during session") !=
              std::string::npos);
    }
    // The guard is gone, and with it the logger "osc".
    CHECK(spdlog::get("osc") == nullptr);

    // What is left can still be called, see below.

    // The line from the end is there.
    const std::string text = read_whole_file(file);
    CHECK(text.find("session-owned destructor logged") != std::string::npos);
}

// No comma in the name, because Catch2 divides names there.
TEST_CASE("logging after shutdown must be usable rather than fatal",
          "[core][log]") {
    // After the log is closed one may still call spdlog::info and the like. spdlog itself would
    // leave a null pointer there. Nothing has to be written; it must not crash.
    const fs::path file = fresh_case_dir("log-after-shutdown") /
                          "opensupcom.log";
    REQUIRE_NOTHROW(osc::log::init(file));
    spdlog::info("before shutdown");

    osc::log::shutdown();

    // The file is closed.
    CHECK(spdlog::get("osc") == nullptr);

    // At every level.
    REQUIRE(spdlog::default_logger_raw() != nullptr);
    REQUIRE_NOTHROW(spdlog::debug("after shutdown, debug"));
    REQUIRE_NOTHROW(spdlog::info("after shutdown, info"));
    REQUIRE_NOTHROW(spdlog::warn("after shutdown, warn"));
    REQUIRE_NOTHROW(spdlog::error("after shutdown, error"));

    // Nothing more in the file.
    const std::string text = read_whole_file(file);
    CHECK(text.find("before shutdown") != std::string::npos);
    CHECK(text.find("after shutdown") == std::string::npos);

    // Twice is fine.
    osc::log::shutdown();
    REQUIRE(spdlog::default_logger_raw() != nullptr);
    REQUIRE_NOTHROW(spdlog::error("after the second shutdown"));

    // And it can be opened again.
    REQUIRE_NOTHROW(osc::log::init(file));
    CHECK(spdlog::get("osc") != nullptr);
}

TEST_CASE("the ShutdownGuard is idempotent with an explicit shutdown",
          "[core][log]") {
    // Closed by hand and then by the guard as well.
    const fs::path file = fresh_case_dir("log-teardown-2") / "opensupcom.log";
    REQUIRE_NOTHROW(osc::log::init(file));
    {
        osc::log::ShutdownGuard guard;
        osc::log::shutdown();  // the old style, exercised from the same scope
    }
    REQUIRE_NOTHROW(osc::log::init(file));  // a fresh run still initialises
    spdlog::info("fresh run still logs");
    spdlog::default_logger()->flush();
    CHECK(read_whole_file(file).find("fresh run still logs") !=
          std::string::npos);
}

TEST_CASE("the log directory is not the config directory", "[core][log]") {
    // The log goes where the system's users look for it, and not beside the settings.
    const auto paths = osc::platform::make_native_paths();
    REQUIRE(paths != nullptr);
    CHECK(paths->user_log_dir() != paths->user_config_dir());
    CHECK_FALSE(paths->user_log_dir().empty());

    // For tests both are in one folder.
    const auto fixed = osc::platform::make_fixed_paths("/tmp/cfg", "/tmp/res");
    CHECK(fixed->user_log_dir() == fixed->user_config_dir());
}

#ifndef _WIN32
TEST_CASE("OSC_CHECK is there in the build people play", "[core][log]") {
    int numbers = 1;
    OSC_CHECK(++numbers == 2, "holds, and is evaluated once");
    CHECK(numbers == 2);

    int ends[2];
    REQUIRE(pipe(ends) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        dup2(ends[1], STDERR_FILENO);
        // A real abort() would leave a crash report each time.
        std::signal(SIGABRT, [](int) { _exit(42); });
        OSC_CHECK(numbers == 3, "the sum is wrong");
        _exit(0);
    }
    close(ends[1]);
    std::string said;
    char text[256];
    for (ssize_t n; (n = read(ends[0], text, sizeof text)) > 0;) said.append(text, n);
    close(ends[0]);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 42);
    CHECK(said.find("the sum is wrong: numbers == 3 is false at ") != std::string::npos);
}
#endif
