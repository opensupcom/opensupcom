#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <spdlog/spdlog.h>

struct lua_State;

namespace osc::log {

/// To the console and to a file. `homes` are the spellings of the user's home folder. The file
/// gets the text without_owner() leaves, because players send it to strangers; the console gets
/// all of it. The file stays below `limit` bytes, 0 for no limit: when it is full, its middle
/// goes. The head says what was started, the end how it ended.
void init(const std::filesystem::path& log_file = "opensupcom.log",
          spdlog::level::level_enum level = spdlog::level::info,
          std::vector<std::string> homes = {}, size_t limit = 0);

/// The logs of this many earlier starts stay beside the player's.
inline constexpr int kEarlierLogs = 5;

/// And none of them grows beyond this, however long the match and whatever a mod
/// writes into it: a report takes it as an attachment.
inline constexpr size_t kLogLimit = 20 * 1024 * 1024;

/// Start the log of a run in `dir`, with `system` in its second line.
///
/// A run that somebody sits in front of (`watched`) writes opensupcom.log. The
/// one that was there becomes opensupcom.1.log, that one opensupcom.2.log, and
/// the oldest goes: after a crash the player starts the game again before
/// thinking of a report. Any other run writes opensupcom-unattended.log and
/// leaves those alone. What is logged is in the file within a second, so that a
/// crash does not take the last lines along.
void start(const std::filesystem::path& dir, bool watched,
           spdlog::level::level_enum level, const std::string& system,
           std::vector<std::string> homes);

/// Which of the player's logs in `dir` a report is about: the newest one with a match in it, but not the
/// one that is being written, for whoever asks is at the setup screen of a new start. Without a match, the
/// one before this start, or this one if there is no other.
std::filesystem::path of_last_match(const std::filesystem::path& dir);

/// `text` with `~` where one of `homes` stands as a whole folder: in either
/// kind of slash and in any case, but not in the name of a longer folder.
std::string without_home(std::string_view text, const std::vector<std::string>& homes);

/// `text` without what tells who somebody is: the home folder, the user's name in
/// any other home folder (FAF's settings may come from a Windows computer), and
/// network addresses, except the ones that mean this computer.
std::string without_owner(std::string_view text, const std::vector<std::string>& homes);

/// The last error that was logged since init(), "" for none. It outlives
/// shutdown(): it is what a player is told when the program ends over it.
std::string last_error();

/// Writes out and closes the file. Afterwards warnings still go to stderr.
void shutdown();

/// Calls shutdown() at the end of main(). To be declared before everything whose destructor may
/// log, so that it is destroyed last.
class ShutdownGuard {
public:
    ~ShutdownGuard() { shutdown(); }
};

/// The commit of this program: 40 digits, and "-dirty" after them if files were changed.
const char* build_stamp();

/// The version of this program, "0.1.1". CMakeLists.txt says which.
const char* version();

int l_LOG(lua_State* L);
int l_print(lua_State* L);
int l_WARN(lua_State* L);
int l_SPEW(lua_State* L);
int l_ALERT(lua_State* L);

int l_AddConsoleOutputReciever(lua_State* L);
int l_RemoveConsoleOutputReciever(lua_State* L);

} // namespace osc::log
