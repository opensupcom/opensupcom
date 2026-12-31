
#include "ui/console_var.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>

namespace osc::ui {
namespace {

std::string lower(const std::string& s) {
    std::string o = s;
    std::transform(o.begin(), o.end(), o.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return o;
}

std::string trim(const std::string& s) {
    const std::size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const std::size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

struct Cell {
    bool b = false;
    long long i = 0;
    double f = 0.0;
    std::string s;
};

struct Store {
    std::mutex m;
    std::map<std::string, Cell> cells;   ///< key: lowercased name
    std::vector<std::string> order;      ///< first-write order, real spelling
};

Store& store() {
    static Store s;
    return s;
}

/// Once for each message, since some are set every frame.
bool first_time(const std::string& key) {
    static std::mutex m;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> g(m);
    return seen.insert(key).second;
}

/// The variables that something in this engine reads. A test checks that each has a reader.
const std::set<std::string>& consumed_vars() {
    static const std::set<std::string> kConsumed = {
        "ui_selecttolerance",   // ui::ui_select_tolerance -> the command pick
        "ui_extractsnaptolerance", // ui::draw_to_deposit
        "ui_minextractsnappixels", // the same
        "ui_maxextractsnappixels", // the same
        "ren_selectboxes",      // SelectionRenderer brackets
        "ui_nisrendericons",    // StrategicIconRenderer
        "ui_renderunitbars",    // OverlayRenderer TLifeBar admission
        "ui_lifebarlod",
        "ui_forcelifbarsonenemy", // the same, for enemies
        "ui_rendercustomnames",   // and the names under them
        "ren_oblivion",         // Renderer world/bloom suppression
        "ren_shadows",          // Renderer shadow-caster admission
        "ren_ui",               // Renderer UI/overlay draw admission
        "ren_playableboundary", // BoundaryRenderer
        "ren_skydome",          // SkyRenderer
        "ui_footprintminthickness", // SquareRenderer
        "ren_viewerror",        // GroundDetail
        "ren_shoreerrorcoeff",
        "ren_ranges",           // RangeRenderer
        "range_renderselected",
        "range_renderhighlighted",
        "range_renderbuild",
        "range_fill",
        "range_innerthicknesscoeff",
        "range_outerthicknesscoeff",
        "fog_distancefog",      // Renderer scene constants
        "fog_offsetmultiplier", // Renderer scene constants
        "cam_free",             // the world views' cameras
        "ui_screenedgescrollview", // UIDispatch::drive_views, and the next five
        "ui_arrowkeysscrollview",
        "ui_keyboardpanspeed",
        "ui_keyboardpanacceleratemultiplier",
        "ui_keyboardrotatespeed",
        "ui_keyboardrotateacceleratemultiplier",
        "cam_zoomamount",       // WorldView::zoom_scale
        "cam_shakemult",        // Renderer camera shake
        "ui_alwaysrenderstrategicicons", // StrategicIconRenderer
        "cam_defaultlod",       // WorldView, for a camera that is new
        "cam_defaultminilod",
        "sc_frametimeclamp",    // Renderer::poll_events
        "ren_bloom",            // Renderer
        "ren_shadowlod",
        "ren_shadowsize",
        "shadow_fidelity",
        "graphics_fidelity",    // Renderer, UnitRenderer, ParticleSystem
    };
    return kConsumed;
}

/// The switches that are on from the start (exe).
bool starts_on(const std::string& key) {
    static const std::set<std::string> kOn = {
        "ed_enablehook", "fog_distancefog", "ren_beams", "ren_bicubicnormals", "ren_bloom", "ren_clipdecals",
        "ren_decals", "ren_errorcache", "ren_fog", "ren_fogofwar", "ren_forceupdateminimapterrain", "ren_fx",
        "ren_generatemesh", "ren_glowingdecals", "ren_meshskinned", "ren_meshstatic", "ren_newfogupdate",
        "ren_newpipeline", "ren_normaldecals", "ren_playableboundary", "ren_ranges", "ren_reflection",
        "ren_refraction", "ren_select", "ren_selectboxes", "ren_shadowblur", "ren_shadows", "ren_skirt",
        "ren_skydome", "ren_splats", "ren_terrain", "ren_ui", "ren_water", "ren_worldborder",
        "res_enableprefetching", "sim_interlocked", "snd_checkdistance", "snd_checklos", "snd_extradoworkcalls",
        "ui_arrowkeysscrollview", "ui_dragselect2d", "ui_forceweaponstoyellow", "ui_nisrendericons",
        "ui_rendercustomnames", "ui_rendericons", "ui_renderselectionsetnames", "ui_renderunitbars",
        "ui_renprojectileglow", "ui_renprojectileicons", "ui_renresources", "ui_screenedgescrollview",
    };
    return kOn.contains(key);
}

bool parse_ll(const std::string& t, long long& out) {
    if (t.empty()) return false;
    char* end = nullptr;
    const long long v = std::strtoll(t.c_str(), &end, 0);
    if (end == t.c_str() || *end != '\0') return false;
    out = v;
    return true;
}

bool parse_d(const std::string& t, double& out) {
    if (t.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(t.c_str(), &end);
    if (end == t.c_str() || *end != '\0') return false;
    out = v;
    return true;
}

const char* type_name(CVarType t) {
    switch (t) {
    case CVarType::Bool:   return "bool";
    case CVarType::Int:    return "int";
    case CVarType::UByte:  return "uint8";
    case CVarType::Float:  return "float";
    case CVarType::String: return "string";
    case CVarType::Color:  return "color";
    }
    return "?";
}

/// Retail's own words.
void read_back(const ConsoleVarDef& def, const Cell& c) {
    switch (def.type) {
    case CVarType::Bool:
        spdlog::info("bool {} is {}", def.name, c.b ? "true" : "false"); break;
    case CVarType::Int:
        spdlog::info("int {} == {}", def.name, c.i); break;
    case CVarType::UByte:
        spdlog::info("uint8 {} == {}", def.name, c.i); break;
    case CVarType::Float:
        spdlog::info("float {} == {:.4f}", def.name, c.f); break;
    default:
        spdlog::info("string {} == {}", def.name, c.s); break;
    }
}

/// Retail's operators for whole numbers (exe 0x00e50228).
bool apply_compound(const std::string& op, long long rhs, long long& v) {
    if (op == "+=") { v += rhs; return true; }
    if (op == "-=") { v -= rhs; return true; }
    if (op == "*=") { v *= rhs; return true; }
    if (op == "/=") { if (rhs == 0) return false; v /= rhs; return true; }
    if (op == "%=") { if (rhs == 0) return false; v %= rhs; return true; }
    if (op == "&=") { v &= rhs; return true; }
    if (op == "|=") { v |= rhs; return true; }
    if (op == "^=") { v ^= rhs; return true; }
    return false;
}

} // namespace

const std::vector<ConsoleVarDef>& console_vars() {
    static const std::vector<ConsoleVarDef> kVars = {
#define OSC_CVAR(name, type, route, note) \
    {name, CVarType::type, ConsoleRoute::route, note},
#include "ui/console_var_table.inc"
// What FAF adds, see the file.
#include "ui/console_var_table_faf.inc"
#undef OSC_CVAR
    };
    return kVars;
}

const ConsoleVarDef* find_console_var(const std::string& name) {
    // Asked every frame.
    static const std::map<std::string, const ConsoleVarDef*> kIndex = [] {
        std::map<std::string, const ConsoleVarDef*> m;
        for (const auto& v : console_vars()) m[lower(v.name)] = &v;
        return m;
    }();
    const auto it = kIndex.find(lower(name));
    return it == kIndex.end() ? nullptr : it->second;
}

std::vector<std::string> console_names_starting(const std::string& text) {
    static const std::map<std::string, const char*> kNames = [] {
        std::map<std::string, const char*> m;
        for (const auto& v : console_vars()) m[lower(v.name)] = v.name;
        for (const auto& v : console_verbs()) m[lower(v.name)] = v.name;
        return m;
    }();
    std::vector<std::string> out;
    const std::string start = lower(text);
    if (start.empty()) return out;
    for (auto it = kNames.lower_bound(start);
         it != kNames.end() && it->first.compare(0, start.size(), start) == 0;
         ++it)
        out.emplace_back(it->second);
    return out;
}

ConsoleResult console_var_apply(const ConsoleVarDef& def,
                                const std::string& args) {
    const std::string a = trim(args);
    const std::string key = lower(def.name);
    Store& st = store();

    std::lock_guard<std::mutex> g(st.m);
    // Nothing is stored before the argument has been understood: who only asks, or is
    // refused, leaves the variable as it was, and one never written stays unwritten,
    // so that its reader keeps the value retail begins with.
    const auto known = st.cells.find(key);
    const bool existed = known != st.cells.end();
    Cell c = existed ? known->second : Cell{};
    if (!existed && def.type == CVarType::Bool && starts_on(key)) {
        c.b = true;
        c.i = 1;
        c.f = 1.0;
    }
    const auto keep = [&] {
        st.cells[key] = c;
        if (!existed) st.order.push_back(def.name);
    };

    // `<name> show` reads the value back; so does `<name>` alone, but for a
    // switch, which that changes over (exe 0x0041d498): Alt-L and Ctrl-V.
    const bool alone = a.empty();
    if (lower(a) == "show" || (alone && def.type != CVarType::Bool)) {
        if (existed || def.type == CVarType::Bool) read_back(def, c);
        else spdlog::info("{} has not been set; it is what the game begins with", def.name);
        return ConsoleResult::Ran;
    }

    switch (def.type) {
    case CVarType::Bool: {
        const std::string t = lower(a);
        bool nv;
        if (alone || t == "tog" || t == "toggle") {
            nv = !c.b;
            c.b = nv;
            c.i = nv ? 1 : 0;
            c.f = nv ? 1.0 : 0.0;
            keep();
            spdlog::info("toggled {} is now {}", def.name,
                         nv ? "true" : "false");
            return ConsoleResult::Ran;
        }
        if (t == "on" || t == "true")        nv = true;
        else if (t == "off" || t == "false") nv = false;
        else if (char* end = nullptr;
                 std::strtol(t.c_str(), &end, 10), end != t.c_str()) {
            // Any other word goes through atoi (exe 0x0041d61d), and options.lua
            // relies on it: edge scrolling, the sky dome and bloom are saved as 0
            // or 1.
            nv = std::strtol(t.c_str(), nullptr, 10) != 0;
        } else {
            // Not taken for false, as retail does, or a misspelt word would switch it off
            // unnoticed.
            if (first_time("cvar-badbool:" + key)) {
                spdlog::warn("ConExecute: '{}' is a bool console variable and "
                             "'{}' is not on/off/true/false/tog or a number — ignored",
                             def.name, a);
            }
            return ConsoleResult::LuaError;
        }
        c.b = nv;
        c.i = nv ? 1 : 0;
        c.f = nv ? 1.0 : 0.0;
        break;
    }
    case CVarType::Int:
    case CVarType::UByte: {
        long long rhs = 0;
        const std::size_t sp = a.find_first_of(" \t");
        if (sp != std::string::npos && a.size() >= 2) {
            const std::string op = a.substr(0, sp);
            if (op.size() == 2 && op[1] == '=' &&
                parse_ll(trim(a.substr(sp)), rhs)) {
                long long v = c.i;
                if (!apply_compound(op, rhs, v)) {
                    if (first_time("cvar-badint:" + key))
                        spdlog::warn("ConExecute: '{} {}' is not a console "
                                     "operator this variable takes", def.name, a);
                    return ConsoleResult::LuaError;
                }
                c.i = v;
                c.f = static_cast<double>(v);
                c.b = v != 0;
                break;
            }
        }
        if (!parse_ll(a, rhs)) {
            if (first_time("cvar-badint:" + key))
                spdlog::warn("ConExecute: '{}' is an int console variable and "
                             "'{}' is not a number — ignored", def.name, a);
            return ConsoleResult::LuaError;
        }
        if (def.type == CVarType::UByte) rhs &= 0xFF;
        c.i = rhs;
        c.f = static_cast<double>(rhs);
        c.b = rhs != 0;
        break;
    }
    case CVarType::Float: {
        double v = 0.0;
        if (!parse_d(a, v)) {
            if (first_time("cvar-badfloat:" + key))
                spdlog::warn("ConExecute: '{}' is a float console variable and "
                             "'{}' is not a number — ignored", def.name, a);
            return ConsoleResult::LuaError;
        }
        c.f = v;
        c.i = static_cast<long long>(v);
        c.b = v != 0.0;
        break;
    }
    case CVarType::String:
    case CVarType::Color:
        c.s = a;
        break;
    }

    if (def.type != CVarType::String && def.type != CVarType::Color) c.s = a;
    keep();

    // Once, for a variable that nothing here reads.
    if (!consumed_vars().count(key) && first_time("cvar-nocons:" + key)) {
        spdlog::info("console variable {} ({}) = '{}' — stored, no engine "
                     "consumer yet{}{}", def.name, type_name(def.type), a,
                     def.note[0] ? ": " : "", def.note);
    }
    return ConsoleResult::Ran;
}

void console_setting_store(const std::string& command, double value) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    Cell& c = st.cells[lower(command)];
    c.f = value;
    c.i = static_cast<long long>(value);
    c.b = value != 0;
}

bool console_var_is_set(const std::string& name) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    return st.cells.count(lower(name)) != 0;
}

bool console_var_bool(const std::string& name, bool fallback) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    const auto it = st.cells.find(lower(name));
    return it == st.cells.end() ? fallback : it->second.b;
}

long long console_var_int(const std::string& name, long long fallback) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    const auto it = st.cells.find(lower(name));
    return it == st.cells.end() ? fallback : it->second.i;
}

float console_var_float(const std::string& name, float fallback) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    const auto it = st.cells.find(lower(name));
    return it == st.cells.end() ? fallback
                                : static_cast<float>(it->second.f);
}

std::string console_var_string(const std::string& name,
                               const std::string& fallback) {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    const auto it = st.cells.find(lower(name));
    return it == st.cells.end() ? fallback : it->second.s;
}

bool console_var_has_consumer(const std::string& name) {
    return consumed_vars().count(lower(name)) != 0;
}

std::vector<std::string> console_vars_written() {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    return st.order;
}

void console_vars_reset() {
    Store& st = store();
    std::lock_guard<std::mutex> g(st.m);
    st.cells.clear();
    st.order.clear();
}

} // namespace osc::ui
