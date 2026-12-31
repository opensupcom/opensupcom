/// Settings, the threads of the interface's scripts, and opening an address in the browser.
#include "lua/bindings/moho_internal.hpp"

#include "core/localization.hpp"
#include "core/preferences.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/lua_state.hpp"
#include "lua/lua_json.hpp"
#include "audio/sound_manager.hpp"
#include "sim/sim_state.hpp"
#include "sim/waitable.hpp"
#include "sim/thread_manager.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// For opening an address with the system's own program.
#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__) || defined(__linux__) || defined(__unix__)
#define OSC_OPENURL_POSIX 1
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace osc::lua {

// LOC and LOCF are the scripts' own (Localization.lua).

static osc::core::Preferences* get_prefs(lua_State* L) {
    lua_pushstring(L, "__osc_preferences");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* p = static_cast<osc::core::Preferences*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return p;
}

int l_GetPreference(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* prefs = get_prefs(L);

    // The value as it was stored, else the default or nil.
    nlohmann::json val;
    if (prefs && prefs->get_value(key, val)) {
        osc::lua::push_json_value(L, val);
        return 1;
    }
    if (lua_gettop(L) >= 2) {
        lua_pushvalue(L, 2);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

std::vector<std::string> profile_names(lua_State* L) {
    std::vector<std::string> names;
    nlohmann::json profiles;
    if (const auto* prefs = get_prefs(L); prefs && prefs->get_value("profile.profiles", profiles))
        for (const auto& profile : profiles)
            if (profile.is_object() && profile.contains("Name") && profile["Name"].is_string())
                names.push_back(profile["Name"].get<std::string>());
    return names;
}

std::string current_profile_name(lua_State* L) {
    const auto* prefs = get_prefs(L);
    return prefs ? prefs->profile_name() : "";
}

/// A preference like any other, off unless it is set (exe 0x008d0a00).
int l_DebugFacilitiesEnabled(lua_State* L) {
    const auto* prefs = get_prefs(L);
    lua_pushboolean(L, prefs && prefs->get_bool("debug.enable_debug_facilities", false));
    return 1;
}

int l_SetPreference(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    auto* prefs = get_prefs(L);
    if (!prefs) return 0;

    int t = lua_type(L, 2);
    if (t == LUA_TSTRING)
        prefs->set_string(key, lua_tostring(L, 2));
    else if (t == LUA_TBOOLEAN)
        prefs->set_bool(key, lua_toboolean(L, 2) != 0);
    else if (t == LUA_TNUMBER)
        prefs->set_float(key, static_cast<float>(lua_tonumber(L, 2)));
    else if (t == LUA_TTABLE)
        prefs->set_table(key, osc::lua::lua_value_to_json(L, 2));
    return 0;
}

// Writes the settings to the disk.
int l_SavePreferences(lua_State* L) {
    auto* prefs = get_prefs(L);
    lua_pushstring(L, "__osc_preferences_path");
    lua_rawget(L, LUA_REGISTRYINDEX);
    const char* path = lua_tostring(L, -1);
    if (prefs && path) {
        prefs->save(path);
    } else {
        spdlog::warn("SavePreferences: no prefs store or path registered");
    }
    lua_pop(L, 1);
    return 0;
}

static sim::ThreadManager* get_ui_threads(lua_State* L) {
    lua_pushstring(L, "__osc_ui_thread_manager");
    lua_rawget(L, LUA_REGISTRYINDEX);
    auto* tm = static_cast<sim::ThreadManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return tm;
}

int l_ui_ForkThread(lua_State* L) {
    auto* tm = get_ui_threads(L);
    if (!tm) { lua_pushnil(L); return 1; }
    return tm->fork_thread(L);
}

/// KillThread(thread), for the interface's own threads.
int l_ui_KillThread(lua_State* L) {
    if (lua_type(L, 1) == LUA_TTHREAD) {
        if (auto* tm = get_ui_threads(L))
            tm->kill_thread_by_coroutine(lua_tothread(L, 1));
        return 0;
    }
    if (!lua_istable(L, 1)) return 0;
    lua_pushstring(L, "_c_ref");
    lua_rawget(L, 1);
    if (lua_isnumber(L, -1)) {
        const int ref = static_cast<int>(lua_tonumber(L, -1));
        auto* tm = get_ui_threads(L);
        if (tm && ref >= 0) tm->kill_thread(ref);
    }
    lua_pop(L, 1);
    return 0;
}

// WaitSeconds is the scripts' own (userInit.lua) and goes by the clock.

/// WaitFor(waitable) for the interface. For an object the thread sleeps until it is done, for a
/// camera until it has arrived; for a sound, half a second if it is still playing.
int l_ui_WaitFor(lua_State* L) {
    if (lua_istable(L, 1)) {
        auto* waitable = camera_arrival(L);
        if (!waitable) {
            lua_pushstring(L, "_c_object");
            lua_rawget(L, 1);
            if (lua_isuserdata(L, -1)) waitable = static_cast<sim::Waitable*>(lua_touserdata(L, -1));
            lua_pop(L, 1);
        }
        // Asked first: the table may be older than the object.
        if (sim::Waitable::is_live(Side::Watcher, waitable) && !waitable->is_cancelled() &&
            !waitable->is_done()) {
            lua_pushlightuserdata(L, waitable);
            return lua_yield(L, 1);
        }
        return 0; // done/cancelled/unknown → continue immediately
    }

    if (lua_type(L, 1) == LUA_TNUMBER) {
        auto* mgr = get_sound_mgr(L);
        auto handle = static_cast<osc::audio::SoundHandle>(
            static_cast<osc::u32>(lua_tonumber(L, 1)));
        if (mgr && mgr->is_playing(handle)) {
            // Half a second.
            lua_pushnumber(L, static_cast<lua_Number>(30));
            return lua_yield(L, 1);
        }
        return 0; // already finished → continue immediately
    }

    return 0;
}

// OpenURL(url). FAF reads the name when the interface starts. Only addresses on the web:
// `open`, `xdg-open` and ShellExecute would start programs as well, and the text may come from
// a mod. Passed as an argument and never through a shell.
bool is_web_address(std::string_view url) {
    size_t head = 0;
    for (const std::string_view scheme : {"http://", "https://"}) {
        const auto same = [](char want, char c) {
            return want == (c >= 'A' && c <= 'Z' ? char(c + ('a' - 'A')) : c);
        };
        if (url.size() > scheme.size() &&
            std::equal(scheme.begin(), scheme.end(), url.begin(), same))
            head = scheme.size();
    }
    if (head == 0 || url[head] == '/') return false; // no web address, or no host in it
    return std::all_of(url.begin(), url.end(), [](char c) {
        return static_cast<unsigned char>(c) > ' ' && c != '\x7f' && c != '"' && c != '\\';
    });
}

namespace {

void open_in_browser(const char* url) {
#if defined(OSC_OPENURL_POSIX)
#if defined(__APPLE__)
    const char* opener = "open";
#else
    const char* opener = "xdg-open";
#endif
    const pid_t pid = ::fork();
    if (pid == 0) {
        ::execlp(opener, opener, url, static_cast<char*>(nullptr));
        ::_exit(127);
    }
    if (pid < 0) {
        spdlog::warn("OpenURL: fork failed, '{}' not opened", url);
        return;
    }
    // Does not wait for the browser.
    int status = 0;
    ::waitpid(pid, &status, WNOHANG);
#elif defined(_WIN32)
    ::ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
#else
    spdlog::warn("OpenURL: no host opener on this platform, '{}' not opened",
                 url);
#endif
}

BrowserOpener s_browser = open_in_browser;

} // namespace

BrowserOpener set_browser_opener(BrowserOpener opener) {
    return std::exchange(s_browser, opener);
}

/// The game's text for this key, as the scripts get it, or `text`.
std::string game_text(lua_State* L, const char* key, const char* text) {
    const int top = lua_gettop(L);
    lua_pushstring(L, "LOC");
    lua_rawget(L, LUA_GLOBALSINDEX);
    std::string out = text;
    if (lua_isfunction(L, -1)) {
        lua_pushstring(L, (std::string("<LOC ") + key + ">" + text).c_str());
        if (lua_pcall(L, 1, 1, 0) == 0 && lua_isstring(L, -1)) out = lua_tostring(L, -1);
    }
    lua_settop(L, top);
    return out;
}

void show_notice(lua_State* L, const std::string& text) {
    // ShowInfoDialog with one thing more, the cover: without it vanilla's dialog, which
    // one can see through, stands on the menu's bright buttons.
    static constexpr std::string_view kShow =
        "return function(text) "
        "import('/lua/ui/uiutil.lua').QuickDialog(GetFrame(0), text, '<LOC _Ok>', nil, nil, nil, "
        "nil, nil, true, {worldCover = true, enterButton = 1, escapeButton = 1}) end";
    const int top = lua_gettop(L);
    bool shown = luaL_loadbuffer(L, kShow.data(), kShow.size(), "=notice") == 0 &&
                 lua_pcall(L, 0, 1, 0) == 0;
    if (shown) {
        lua_pushlstring(L, text.data(), text.size());
        shown = lua_pcall(L, 1, 0, 0) == 0;
    }
    if (!shown)
        spdlog::warn("The player cannot be told '{}': {}", text,
                     lua_isstring(L, -1) ? lua_tostring(L, -1) : "no reason given");
    lua_settop(L, top);
}

int l_OpenURL(lua_State* L) {
    const char* url = luaL_checkstring(L, 1);
    // The whole string: what stands behind a zero byte would go unseen.
    if (!is_web_address({url, lua_strlen(L, 1)})) {
        spdlog::warn("OpenURL: '{}' is not opened: only http and https are", url);
        return 0;
    }
    s_browser(url);
    return 0;
}

} // namespace osc::lua
