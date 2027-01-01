#include "bootstrap/bootstrap_bindings.hpp"

#include <cstring>
#include <string>

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::bootstrap {

const char* const kBootstrapContextKey = "osc_bootstrap_context";

namespace {

BindingContext* context(lua_State* L) {
    lua_pushstring(L, kBootstrapContextKey);
    lua_rawget(L, LUA_REGISTRYINDEX);
    void* ptr = lua_touserdata(L, -1);
    lua_pop(L, 1);
    return static_cast<BindingContext*>(ptr);
}

// Raises an error when the screen has been taken down already.
BindingContext* require_context(lua_State* L, const char* fn) {
    BindingContext* ctx = context(L);
    if (!ctx || !ctx->host) {
        luaL_error(L, "Bootstrap.%s called after the setup shell was detached",
                   fn);
    }
    return ctx;
}

content::RootKind check_kind(lua_State* L, int index) {
    const char* name = luaL_checkstring(L, index);
    const std::string kind(name);
    if (kind == "fa") return content::RootKind::ForgedAlliance;
    if (kind == "faf") return content::RootKind::FafData;
    luaL_error(L, "unknown content root kind '%s' (expected 'fa' or 'faf')",
               name);
    return content::RootKind::ForgedAlliance;  // unreachable
}

void set_field_string(lua_State* L, const char* key, const std::string& value) {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_rawset(L, -3);
}

void set_field_bool(lua_State* L, const char* key, bool value) {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_rawset(L, -3);
}

const char* severity_name(config::Severity severity) {
    switch (severity) {
        case config::Severity::Info:    return "info";
        case config::Severity::Warning: return "warning";
        case config::Severity::Error:   return "error";
    }
    return "info";
}

config::Severity severity_from_name(const std::string& name) {
    if (name == "error") return config::Severity::Error;
    if (name == "warning") return config::Severity::Warning;
    return config::Severity::Info;
}

// The code decides how it looks and the message is what is shown, so they stay apart.
void push_diagnosis(lua_State* L, const config::FieldDiagnosis& d) {
    lua_newtable(L);
    set_field_string(L, "field", d.field);
    set_field_string(L, "severity", severity_name(d.severity));
    set_field_string(L, "code", d.code);
    set_field_string(L, "message", d.message);
    set_field_string(L, "source", config::source_name(d.source));
    set_field_string(L, "origin", d.origin);
}

void push_sourced_string(lua_State* L, const char* key,
                         const config::Sourced<std::string>& field) {
    lua_pushstring(L, key);
    lua_newtable(L);
    set_field_string(L, "value", field.value);
    set_field_string(L, "source", config::source_name(field.source));
    set_field_string(L, "origin", field.origin);
    set_field_bool(L, "explicit", field.is_explicit());
    lua_rawset(L, -3);
}

void push_validation(lua_State* L, const content::RootValidation& v) {
    lua_newtable(L);
    set_field_string(L, "path", v.path.string());
    set_field_bool(L, "usable", v.usable);
    set_field_string(L, "detectedProfile",
                     config::profile_name(v.detected_profile));
    set_field_bool(L, "canRecordFaPath", v.can_record_fa_path);
    lua_pushstring(L, "diagnoses");
    lua_newtable(L);
    for (size_t i = 0; i < v.diagnoses.size(); ++i) {
        lua_pushnumber(L, static_cast<lua_Number>(i + 1));
        push_diagnosis(L, v.diagnoses[i]);
        lua_rawset(L, -3);
    }
    lua_rawset(L, -3);
}

std::string opt_string(lua_State* L, int table, const char* key,
                       const char* fallback) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    const char* value = lua_tostring(L, -1);
    std::string out = value ? value : fallback;
    lua_pop(L, 1);
    return out;
}

double opt_number(lua_State* L, int table, const char* key, double fallback) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    double out = lua_isnumber(L, -1) ? static_cast<double>(lua_tonumber(L, -1))
                                     : fallback;
    lua_pop(L, 1);
    return out;
}

bool opt_bool(lua_State* L, int table, const char* key, bool fallback) {
    lua_pushstring(L, key);
    lua_rawget(L, table);
    bool out = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return out;
}

WidgetKind widget_kind_from_name(lua_State* L, const std::string& name) {
    if (name == "panel")   return WidgetKind::Panel;
    if (name == "image")   return WidgetKind::Image;
    if (name == "heading") return WidgetKind::Heading;
    if (name == "label")   return WidgetKind::Label;
    if (name == "field")   return WidgetKind::Field;
    if (name == "button")  return WidgetKind::Button;
    if (name == "choice")  return WidgetKind::Choice;
    if (name == "help")    return WidgetKind::Help;
    if (name == "status")  return WidgetKind::Status;
    luaL_error(L, "unknown widget kind '%s'", name.c_str());
    return WidgetKind::Label;  // unreachable
}

int bs_state(lua_State* L) {
    BindingContext* ctx = require_context(L, "State");
    lua_pushstring(L, boot_state_name(ctx->host->state()));
    return 1;
}

int bs_config(lua_State* L) {
    BindingContext* ctx = require_context(L, "Config");
    const config::HostConfig& cfg = ctx->host->config();
    lua_newtable(L);
    push_sourced_string(L, "faPath", cfg.content.fa_path);
    push_sourced_string(L, "fafPath", cfg.content.faf_path);

    lua_pushstring(L, "profile");
    lua_newtable(L);
    set_field_string(L, "value", config::profile_name(cfg.content.profile.value));
    set_field_string(L, "source",
                     config::source_name(cfg.content.profile.source));
    set_field_string(L, "origin", cfg.content.profile.origin);
    set_field_bool(L, "explicit", cfg.content.profile.is_explicit());
    lua_rawset(L, -3);

    set_field_bool(L, "fullScreen", config::fills_screen(cfg.display.mode.value));
    set_field_string(L, "groundDetail", config::ground_detail_name(cfg.display.ground_detail.value));
    set_field_bool(L, "detailedLog", ctx->host->detailed_log());
    set_field_string(L, "language", cfg.ui.language.value);
    return 1;
}

int bs_diagnoses(lua_State* L) {
    BindingContext* ctx = require_context(L, "Diagnoses");
    const auto& all = ctx->host->report().all();
    lua_newtable(L);
    for (size_t i = 0; i < all.size(); ++i) {
        lua_pushnumber(L, static_cast<lua_Number>(i + 1));
        push_diagnosis(L, all[i]);
        lua_rawset(L, -3);
    }
    return 1;
}

int bs_set_field(lua_State* L) {
    BindingContext* ctx = require_context(L, "SetField");
    const char* key = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    ctx->host->set_field(key, value);
    return 0;
}

int bs_validate(lua_State* L) {
    BindingContext* ctx = require_context(L, "Validate");
    const content::RootKind kind = check_kind(L, 1);
    const char* path = luaL_checkstring(L, 2);
    push_validation(L, ctx->host->validate(kind, std::filesystem::path(path)));
    return 1;
}

int bs_candidates(lua_State* L) {
    BindingContext* ctx = require_context(L, "Candidates");
    const content::RootKind kind = check_kind(L, 1);
    const auto& found = ctx->host->candidates(kind);
    lua_newtable(L);
    for (size_t i = 0; i < found.size(); ++i) {
        lua_pushnumber(L, static_cast<lua_Number>(i + 1));
        lua_newtable(L);
        set_field_string(L, "path", found[i].path.string());
        set_field_string(L, "howFound", found[i].how_found);
        set_field_bool(L, "usable", found[i].validation.usable);
        // The same word as check_kind takes, and not a name to be read by people.
        set_field_string(L, "kind",
                         kind == content::RootKind::ForgedAlliance ? "fa"
                                                                   : "faf");
        // What was found there.
        set_field_string(L, "detectedProfile",
                         config::profile_name(
                             found[i].validation.detected_profile));
        lua_rawset(L, -3);
    }
    return 1;
}

int bs_browse(lua_State* L) {
    BindingContext* ctx = require_context(L, "Browse");
    const bool opened = ctx->host->browse(check_kind(L, 1));
    if (opened) ctx->dialog_open = true;
    lua_pushboolean(L, opened ? 1 : 0);
    return 1;
}

// The screen's own state, from what browse() answered.
int bs_dialog_open(lua_State* L) {
    BindingContext* ctx = require_context(L, "DialogOpen");
    lua_pushboolean(L, ctx->dialog_open ? 1 : 0);
    return 1;
}

int bs_apply(lua_State* L) {
    BindingContext* ctx = require_context(L, "Apply");
    lua_pushboolean(L, ctx->host->apply() ? 1 : 0);
    return 1;
}

int bs_choose_retail_only(lua_State* L) {
    require_context(L, "ChooseRetailOnly")->host->choose_retail_only();
    return 0;
}

int bs_show_log(lua_State* L) {
    lua_pushstring(L, require_context(L, "ShowLog")->host->show_log().c_str());
    return 1;
}

int bs_quit(lua_State* L) {
    BindingContext* ctx = require_context(L, "Quit");
    ctx->left = true;
    ctx->host->quit();
    return 0;
}

int bs_back(lua_State* L) {
    BindingContext* ctx = require_context(L, "Back");
    ctx->left = true;
    ctx->host->back();
    return 0;
}

int bs_log(lua_State* L) {
    const char* level = luaL_checkstring(L, 1);
    const char* message = luaL_checkstring(L, 2);
    const std::string lv(level);
    // A first start is nothing to warn of.
    if (lv == "warn") {
        spdlog::warn("first run: {}", message);
    } else {
        spdlog::info("first run: {}", message);
    }
    return 0;
}

int bs_submit_frame(lua_State* L) {
    BindingContext* ctx = require_context(L, "SubmitFrame");
    luaL_checktype(L, 1, LUA_TTABLE);
    const int t = 1;

    ShellFrame frame;
    frame.width = static_cast<int>(opt_number(L, t, "width", 0));
    frame.height = static_cast<int>(opt_number(L, t, "height", 0));
    frame.scale = static_cast<float>(opt_number(L, t, "scale", 1.0));
    frame.title = opt_string(L, t, "title", "");
    frame.language = opt_string(L, t, "language", "");
    frame.focus_id = opt_string(L, t, "focus", "");

    lua_pushstring(L, "widgets");
    lua_rawget(L, t);
    if (!lua_istable(L, -1)) {
        luaL_error(L, "Bootstrap.SubmitFrame: frame.widgets must be a table");
    }
    const int widgets = lua_gettop(L);
    // Lua 5.0 has no `#`.
    const int count = luaL_getn(L, widgets);
    for (int i = 1; i <= count; ++i) {
        lua_pushnumber(L, static_cast<lua_Number>(i));
        lua_rawget(L, widgets);
        if (!lua_istable(L, -1)) {
            luaL_error(L, "Bootstrap.SubmitFrame: widget %d is not a table", i);
        }
        const int w = lua_gettop(L);

        ShellWidget widget;
        widget.id = opt_string(L, w, "id", "");
        if (widget.id.empty()) {
            luaL_error(L, "Bootstrap.SubmitFrame: widget %d has no id", i);
        }
        widget.kind = widget_kind_from_name(L, opt_string(L, w, "kind", "label"));
        widget.rect.x = static_cast<float>(opt_number(L, w, "x", 0));
        widget.rect.y = static_cast<float>(opt_number(L, w, "y", 0));
        widget.rect.w = static_cast<float>(opt_number(L, w, "w", 0));
        widget.rect.h = static_cast<float>(opt_number(L, w, "h", 0));
        widget.text = opt_string(L, w, "text", "");
        widget.text_key = opt_string(L, w, "textKey", "");
        widget.value = opt_string(L, w, "value", "");
        widget.help_for = opt_string(L, w, "helpFor", "");
        widget.focusable = opt_bool(L, w, "focusable", false);
        widget.focused = opt_bool(L, w, "focused", false);
        widget.enabled = opt_bool(L, w, "enabled", true);
        widget.checked = opt_bool(L, w, "checked", false);
        widget.tile = opt_bool(L, w, "tile", false);
        widget.caret = static_cast<int>(opt_number(L, w, "caret", -1));
        widget.colour_role = opt_string(L, w, "colourRole", "");
        widget.align = opt_string(L, w, "align", "");
        widget.elide = opt_string(L, w, "elide", "");
        widget.text_role = opt_string(L, w, "textRole", "");
        widget.code = opt_string(L, w, "code", "");
        widget.severity =
            severity_from_name(opt_string(L, w, "severity", "info"));

        frame.widgets.push_back(std::move(widget));
        lua_pop(L, 1);  // widget
    }
    lua_pop(L, 1);  // widgets

    *ctx->submitted = std::move(frame);
    ctx->frame_submitted = true;
    return 0;
}

// Bootstrap.CaretIndex(text, widthUnits, xUnits) -> index. Here, because the font is needed for
// it, and a long path is shown without its beginning.
int bs_caret_index(lua_State* L) {
    BindingContext* ctx = require_context(L, "CaretIndex");
    const char* text = luaL_checkstring(L, 1);
    const auto width = static_cast<float>(luaL_checknumber(L, 2));
    const auto x = static_cast<float>(luaL_checknumber(L, 3));
    if (ctx->resources == nullptr) {
        // Without a font, the end.
        lua_pushnumber(L, static_cast<lua_Number>(std::strlen(text)));
        return 1;
    }
    lua_pushnumber(L, static_cast<lua_Number>(
                          field_caret_index(*ctx->resources, text, width, x)));
    return 1;
}

const luaL_reg kBootstrapFunctions[] = {
    {"State",            bs_state},
    {"Config",           bs_config},
    {"Diagnoses",        bs_diagnoses},
    {"SetField",         bs_set_field},
    {"Validate",         bs_validate},
    {"Candidates",       bs_candidates},
    {"Browse",           bs_browse},
    {"DialogOpen",       bs_dialog_open},
    {"Apply",            bs_apply},
    {"ChooseRetailOnly", bs_choose_retail_only},
    {"ShowLog",          bs_show_log},
    {"Quit",             bs_quit},
    {"Back",             bs_back},
    {"Log",              bs_log},
    {"CaretIndex",       bs_caret_index},
    {"SubmitFrame",      bs_submit_frame},
    {nullptr,            nullptr},
};

}  // namespace

void install_bootstrap_bindings(lua_State* L, BindingContext* ctx) {
    lua_pushstring(L, kBootstrapContextKey);
    lua_pushlightuserdata(L, ctx);
    lua_rawset(L, LUA_REGISTRYINDEX);

    lua_newtable(L);
    for (const luaL_reg* fn = kBootstrapFunctions; fn->name; ++fn) {
        lua_pushstring(L, fn->name);
        lua_pushcfunction(L, fn->func);
        lua_rawset(L, -3);
    }
    lua_setglobal(L, "Bootstrap");
}

void detach_bootstrap_bindings(lua_State* L) {
    lua_pushstring(L, kBootstrapContextKey);
    lua_pushnil(L);
    lua_rawset(L, LUA_REGISTRYINDEX);
}

}  // namespace osc::bootstrap
