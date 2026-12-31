#include "core/log.hpp"

#include "core/check.hpp"

// Written anew at every build, see src/core/git_stamp.cmake.
#include "osc_git_stamp.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <spdlog/details/file_helper.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace osc::log {

namespace {

/// A letter or a digit in a folder's name, or a byte of one outside ASCII.
bool in_a_name(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || (u >= '0' && u <= '9') || (u >= 'A' && u <= 'Z') ||
           (u >= 'a' && u <= 'z') || u == '_' || u == '-';
}

bool digit(char c) { return c >= '0' && c <= '9'; }

/// The log file: without its owner, and never larger than the limit.
class FileSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    FileSink(const std::filesystem::path& file, std::vector<std::string> homes, size_t limit)
        : homes_(std::move(homes)), limit_(limit) {
        file_.open(file.string(), true);
    }

private:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        spdlog::memory_buf_t line;
        formatter_->format(msg, line);
        const auto text = without_owner({line.data(), line.size()}, homes_);
        line.clear();
        line.append(text.data(), text.data() + text.size());
        if (limit_ != 0 && size_ + line.size() > limit_) shorten();
        file_.write(line);
        size_ += line.size();
    }
    void flush_() override { file_.flush(); }

    /// Keep the first eighth and the last three, in whole lines.
    void shorten() {
        const std::filesystem::path path(file_.filename());
        auto shorter = path;
        shorter += ".tmp";
        file_.flush();
        std::ifstream in(path, std::ios::binary);
        const auto read = [&in](size_t from, size_t count) {
            std::string part(count, '\0');
            in.seekg(std::streamoff(from));
            in.read(part.data(), std::streamsize(count));
            part.resize(size_t(in.gcount()));
            return part;
        };
        std::string head = read(0, std::min(limit_ / 8, size_));
        head.resize(head.rfind('\n') + 1); // npos + 1 is 0: one endless line goes
        const size_t rest = std::min(limit_ / 8 * 3, size_ - head.size());
        std::string tail = read(size_ - rest, rest);
        tail.erase(0, std::min(tail.find('\n'), tail.size() - 1) + 1);
        in.close();
        const auto note = fmt::format("[... {} bytes left out here: the log was full ...]\n",
                                      size_ - head.size() - tail.size());
        std::error_code ec;
        {
            std::ofstream out(shorter, std::ios::binary);
            out << head << note << tail;
            out.close();
            if (!out) ec = std::make_error_code(std::errc::io_error);
        }
        file_.close();
        if (!ec) std::filesystem::rename(shorter, path, ec);
        file_.open(path.string(), false);
        if (ec) { // no room for a second file, say: better a long log than none
            limit_ = 0;
            std::filesystem::remove(shorter, ec);
        } else {
            size_ = head.size() + note.size() + tail.size();
        }
    }

    spdlog::details::file_helper file_;
    std::vector<std::string> homes_;
    size_t limit_;
    size_t size_ = 0;
};

/// The player's log of `n` starts ago.
std::filesystem::path log_of(const std::filesystem::path& dir, int n) {
    return dir / (n == 0 ? "opensupcom.log" : fmt::format("opensupcom.{}.log", n));
}

/// By the line of GameStateManager::transition_to. A match that did not even load counts as well.
bool has_a_match(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);)
        if (line.find("GameState: ") != std::string::npos && line.find(" -> loading") != std::string::npos) return true;
    return false;
}

std::mutex s_last_error_mutex; // the sink's own is out of reach for last_error()
std::string s_last_error;

/// Remembers the last error, for last_error().
class LastErrorSink final : public spdlog::sinks::base_sink<std::mutex> {
    void sink_it_(const spdlog::details::log_msg& msg) override {
        const std::lock_guard lock(s_last_error_mutex);
        s_last_error.assign(msg.payload.data(), msg.payload.size());
    }
    void flush_() override {}
};

} // namespace

std::string last_error() {
    const std::lock_guard lock(s_last_error_mutex);
    return s_last_error;
}

std::string without_home(std::string_view text, const std::vector<std::string>& homes) {
    const auto alike = [](char a, char b) {
        if (a == '\\') a = '/';
        if (b == '\\') b = '/';
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        return lower(a) == lower(b);
    };
    std::string out(text);
    for (std::string_view home : homes) {
        while (!home.empty() && (home.back() == '/' || home.back() == '\\')) home.remove_suffix(1);
        // "/" and "/root" for a user without a home of their own say nothing.
        if (std::count_if(home.begin(), home.end(), [](char c) { return c == '/' || c == '\\'; }) < 2)
            continue;
        for (size_t from = 0;;) {
            const auto at = std::search(out.begin() + std::ptrdiff_t(from), out.end(),
                                        home.begin(), home.end(), alike);
            if (at == out.end()) break;
            const size_t start = size_t(at - out.begin()), end = start + home.size();
            const bool longer =
                end < out.size() &&
                (in_a_name(out[end]) ||
                 (out[end] == '.' && end + 1 < out.size() && in_a_name(out[end + 1])));
            if (!longer) out.replace(start, home.size(), "~");
            from = longer ? end : start + 1;
        }
    }
    return out;
}

std::string without_owner(std::string_view text, const std::vector<std::string>& homes) {
    std::string out = homes.empty() ? std::string(text) : without_home(text, homes);
    const auto slash = [](char c) { return c == '/' || c == '\\'; };

    // The folder after one of these is named after a person.
    for (const std::string_view parent : {"users", "home", "documents and settings"}) {
        for (size_t at = 0; at + parent.size() + 2 < out.size(); at++) {
            // Any disk has a "Users"; a "home" further down is a folder of the game.
            if (!slash(out[at]) || (parent == "home" && at > 0 && in_a_name(out[at - 1]))) continue;
            size_t from = at + 1;
            while (from < out.size() && slash(out[from])) from++; // "C:\\\\Users" in a Lua string
            if (from + parent.size() >= out.size()) break;
            if (!std::equal(parent.begin(), parent.end(), out.begin() + std::ptrdiff_t(from),
                            [](char want, char c) {
                                return want == (c >= 'A' && c <= 'Z' ? char(c + 32) : c);
                            }))
                continue;
            from += parent.size();
            if (!slash(out[from])) continue;
            while (from < out.size() && slash(out[from])) from++;
            // A name can have blanks and an apostrophe in it. If no slash ends it, a
            // sign that no folder has does, or a quote with nothing of a name behind.
            size_t to = from;
            while (to < out.size() && !slash(out[to]) &&
                   std::string_view("\"\n\r\t:*?<>|,;)]").find(out[to]) == std::string_view::npos &&
                   !(out[to] == '\'' && (to + 1 == out.size() || !in_a_name(out[to + 1]))))
                to++;
            const std::string_view name(out.data() + from, to - from);
            if (name.empty() || name == "Shared" || name == "Public") continue;
            out.replace(from, to - from, "...");
        }
    }

    // Four numbers up to 255 with dots between them.
    for (size_t at = 0; at < out.size(); at++) {
        if (!digit(out[at]) || (at > 0 && (in_a_name(out[at - 1]) || out[at - 1] == '.'))) continue;
        size_t end = at;
        int parts = 0;
        for (; parts < 4; parts++) {
            if (parts > 0) {
                if (end >= out.size() || out[end] != '.') break;
                end++;
            }
            int value = 0, digits = 0;
            for (; end < out.size() && digit(out[end]) && digits < 4; end++, digits++)
                value = value * 10 + (out[end] - '0');
            if (digits == 0 || digits > 3 || value > 255) break;
        }
        const bool more = end < out.size() &&
                          (in_a_name(out[end]) ||
                           (out[end] == '.' && end + 1 < out.size() && digit(out[end + 1])));
        const std::string_view found(out.data() + at, end - at);
        if (parts == 4 && !more && found != "0.0.0.0" && found.substr(0, 4) != "127.")
            out.replace(at, end - at, "(address)");
        while (at < out.size() && (digit(out[at]) || out[at] == '.')) at++;
    }
    return out;
}

std::filesystem::path of_last_match(const std::filesystem::path& dir) {
    for (int n = 1; n <= kEarlierLogs; n++)
        if (has_a_match(log_of(dir, n))) return log_of(dir, n);
    std::error_code ec;
    return log_of(dir, std::filesystem::exists(log_of(dir, 1), ec) ? 1 : 0);
}

void start(const std::filesystem::path& dir, bool watched,
           spdlog::level::level_enum level, const std::string& system,
           std::vector<std::string> homes) {
    std::error_code ec; // best effort: a log that cannot be kept must not stop the game
    std::filesystem::create_directories(dir, ec);
    if (watched)
        for (int n = kEarlierLogs; n > 0; n--)
            if (std::filesystem::exists(log_of(dir, n - 1), ec))
                std::filesystem::rename(log_of(dir, n - 1), log_of(dir, n), ec);
    init(dir / (watched ? "opensupcom.log" : "opensupcom-unattended.log"), level,
         std::move(homes), kLogLimit);
    spdlog::info("System:    {}", system);
    spdlog::flush_every(std::chrono::seconds(1));
}

void init(const std::filesystem::path& log_file,
          spdlog::level::level_enum level, std::vector<std::string> homes, size_t limit) {
    auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

    // A log that cannot be opened must not end the program, as spdlog's exception would. The
    // console says so.
    {
        const std::lock_guard lock(s_last_error_mutex);
        s_last_error.clear();
    }
    auto errors = std::make_shared<LastErrorSink>();
    errors->set_level(spdlog::level::err);
    std::vector<spdlog::sink_ptr> sinks{console_sink, std::move(errors)};
    std::string file_error;
    try {
        sinks.push_back(std::make_shared<FileSink>(log_file, std::move(homes), limit));
    } catch (const std::exception& e) {
        file_error = e.what();
    }

    auto logger = std::make_shared<spdlog::logger>("osc", sinks.begin(),
                                                   sinks.end());
    logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    // `info` unless the settings say otherwise.
    logger->set_level(level);

    spdlog::set_default_logger(logger);
    // At once, or the last lines before a crash would be missing.
    spdlog::flush_on(spdlog::level::warn);
    // The commit, and whether files were changed. tools/verify_stamp.sh looks for "build
    // <commit>" in the program.
    spdlog::info("OpenSupcom v{} ({} {})", version(), "build " OSC_COMMIT, __DATE__);
    if (!file_error.empty()) {
        spdlog::warn("no log file at {} ({}) — console only", log_file.string(),
                     file_error);
    }
}

void shutdown() {
    // spdlog::shutdown() leaves no logger behind, and the next line that is logged would crash.
    // So there is one afterwards that writes warnings to stderr; stdout may be read by a
    // program. Not named "osc", by which a test tells the two apart.
    spdlog::shutdown();

    auto fallback = std::make_shared<spdlog::logger>(
        "osc-post-shutdown",
        std::make_shared<spdlog::sinks::stderr_color_sink_mt>());
    fallback->set_pattern("[%l] %v (after log shutdown)");
    fallback->set_level(spdlog::level::warn);
    spdlog::set_default_logger(std::move(fallback));
}

/// One after the other, as the game's LOG does it.
static std::string lua_concat_args(lua_State* L, const char* between = "") {
    int n = lua_gettop(L);
    std::string result;
    for (int i = 1; i <= n; i++) {
        if (i > 1) result += between;
        if (lua_isstring(L, i)) {
            result += lua_tostring(L, i);
        } else if (lua_isnil(L, i)) {
            result += "nil";
        } else if (lua_isboolean(L, i)) {
            result += lua_toboolean(L, i) ? "true" : "false";
        } else if (lua_isnumber(L, i)) {
            result += lua_tostring(L, i);
        } else {
            result += lua_typename(L, lua_type(L, i));
        }
    }
    return result;
}

static bool is_builder_deepcopy_diagnostic(const std::string& message) {
    return message.find("stack traceback:") != std::string::npos &&
           message.find("/lua/system/utils.lua:158: in function `deepcopy'") !=
               std::string::npos &&
           message.find("/lua/sim/builder.lua:234: in function "
                        "`SetupBuilderConditions'") != std::string::npos;
}

int l_LOG(lua_State* L) {
    spdlog::info("{}", lua_concat_args(L));
    return 0;
}

/// One of those that are told could call print itself.
static thread_local int s_console_dispatch_depth = 0;

/// `print` is what the player reads: it goes to those registered with AddConsoleOutputReciever,
/// and ui/game/consoleecho.lua shows it on the screen (exe 0x004d4400). LOG goes to the log
/// alone (0x004d44b0).
int l_print(lua_State* L) {
    const auto text = lua_concat_args(L, "\t");
    spdlog::info("{}", text);

    if (s_console_dispatch_depth == 0) {
        s_console_dispatch_depth++;
        lua_pushstring(L, "__osc_console_receivers");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (lua_istable(L, -1)) {
            int n = luaL_getn(L, -1);
            int tbl = lua_gettop(L);
            for (int i = 1; i <= n; i++) {
                lua_rawgeti(L, tbl, i);
                if (lua_isfunction(L, -1)) {
                    lua_pushstring(L, text.c_str());
                    if (lua_pcall(L, 1, 0, 0) != 0) lua_pop(L, 1);
                } else {
                    lua_pop(L, 1);
                }
            }
        }
        lua_pop(L, 1);
        s_console_dispatch_depth--;
    }
    return 0;
}

/// AddConsoleOutputReciever(fn) -> id
int l_AddConsoleOutputReciever(lua_State* L) {
    if (!lua_isfunction(L, 1)) {
        lua_pushnumber(L, 0);
        return 1;
    }
    lua_pushstring(L, "__osc_console_receivers");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushstring(L, "__osc_console_receivers");
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
    int n = luaL_getn(L, -1);
    lua_pushvalue(L, 1);
    lua_rawseti(L, -2, n + 1);
    lua_pushnumber(L, n + 1);
    return 1;
}

/// RemoveConsoleOutputReciever(id)
int l_RemoveConsoleOutputReciever(lua_State* L) {
    int idx = static_cast<int>(lua_tonumber(L, 1));
    lua_pushstring(L, "__osc_console_receivers");
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (lua_istable(L, -1)) {
        lua_pushnil(L);
        lua_rawseti(L, -2, idx);
    }
    return 0;
}

int l_WARN(lua_State* L) {
    auto message = lua_concat_args(L);
    if (is_builder_deepcopy_diagnostic(message)) {
        spdlog::trace("{}", message);
    } else {
        spdlog::warn("{}", message);
    }
    return 0;
}

int l_SPEW(lua_State* L) {
    spdlog::debug("{}", lua_concat_args(L));
    return 0;
}

int l_ALERT(lua_State* L) {
    spdlog::error("{}", lua_concat_args(L));
    return 0;
}

const char* build_stamp() { return OSC_COMMIT; }

const char* version() { return OSC_VERSION; }

} // namespace osc::log

namespace osc {

void check_failed(const char* condition, const char* message, const char* file,
                  int line) {
    // stderr as well: the log may not be there yet, or not any more.
    std::fprintf(stderr, "opensupcom: %s: %s is false at %s:%d\n", message,
                 condition, file, line);
    if (auto logger = spdlog::default_logger()) {
        logger->critical("{}: {} is false at {}:{}", message, condition, file,
                         line);
        logger->flush();
    }
    std::abort();
}

} // namespace osc
