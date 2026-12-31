#pragma once

// The command line: one table of every `--option`, and one parser for it. The table has the
// name, the kind, the range, what it needs and its line in --help. A name that is not in it, a
// missing value and one of the wrong kind end the program with exit code 2 before anything has
// started.
// Not `/name` and `-name`: retail's switches look like that and the scripts ask for them
// (HasCommandLineArg), so they pass through with whatever follows them.

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace osc::cli {

enum class Kind {
    Flag,    // takes no value
    Int,
    Seed,    // 64 bits, decimal or 0x...
    Real,
    IntList, // 60,180
    Text,
};

enum class Group { Game, Window, Capture, Network, Report, Test };

/// What has to be on the same command line for an option to do anything.
enum class Needs {
    Nothing,
    Map,           // --map
    NoMap,         // starts from the main menu
    CaptureFrames, // --capture-frames
    Skirmish,      // --ai-skirmish
};

struct Option {
    std::string_view name;
    Kind kind = Kind::Flag;
    Group group = Group::Game;
    Needs needs = Needs::Nothing;
    /// Nobody watches a run with this option: no window, no sound, and the
    /// player's own preferences are left alone.
    bool unattended = false;
    std::string_view value; // what --help calls the value
    std::string_view help;
    /// Limits of a number, or of each number in a list.
    double min = 0, max = 0;
};

/// Where a run draws.
enum class Screen {
    None,   // the window system is never touched
    Hidden, // in a window that nobody sees
    Shown,
};

/// Every option there is, in --help's order.
const std::vector<Option>& options();

const Option* find(std::string_view name);

/// --help. The tests are many and nobody plays with them, so they are left out
/// unless asked for.
std::string usage(bool with_tests);

class CommandLine {
public:
    /// `ask_first`: a window on the screen needs --show-window, also for a plain
    /// start. OSC_NO_WINDOW, for tests and agents: a program cannot tell them from
    /// a player who starts it.
    CommandLine(int argc, const char* const* argv, bool ask_first = false);

    /// What is wrong with it, one sentence each. Empty: run.
    const std::vector<std::string>& errors() const { return errors_; }

    // A name that is not in the table, or is read as another kind than the
    // table gives it, is a mistake in this program and ends it.
    bool has(std::string_view name) const;
    std::string text(std::string_view name, std::string_view otherwise = {}) const;
    /// Of an option given twice the last counts: a script puts its own first and
    /// the caller's behind them.
    double number(std::string_view name, double otherwise) const;
    int integer(std::string_view name, int otherwise) const;
    std::uint64_t seed(std::string_view name) const;
    std::vector<int> list(std::string_view name) const;

    /// A test, or a tool that prints and ends: nobody watches.
    bool unattended() const;
    /// The one answer to "does this open a window?". A test, --ticks: None. A
    /// capture, or a setup screen that fills itself in: Hidden. Shown is for
    /// --show-window and for a player who starts the game.
    Screen screen() const;
    /// On, unless --no-fow or --no-fog says otherwise.
    bool fog_of_war() const;
    /// The tests this run was asked for.
    std::vector<const Option*> tests() const;
    /// What was said about more than this one run, for the program to start itself again with: which
    /// folders and settings, the log, the window, and the original's own `/name`. No map, no picture, no
    /// test, and not --init, which would decide the game against the setup screen. Folders and files are
    /// named in full, because the other one may have another working folder.
    std::vector<std::string> lasting() const;

private:
    void check_needs(bool ask_first);

    std::map<std::string_view, std::string> given_; // by the table's own name
    std::vector<std::string> others_; // `/name`, and what stands behind it
    std::vector<std::string> errors_;
};

} // namespace osc::cli
