#include "bootstrap/setup_shell.hpp"

#include <utility>

#include <spdlog/spdlog.h>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

namespace osc::bootstrap {

namespace {

const char* key_token(ShellKey key) { return shell_key_name(key); }

const char* picker_status_token(platform::DirectoryPicker::Status status) {
    using Status = platform::DirectoryPicker::Status;
    switch (status) {
        case Status::Idle:      return "idle";
        case Status::Pending:   return "pending";
        case Status::Chosen:    return "chosen";
        case Status::Cancelled: return "cancelled";
        case Status::Failed:    return "failed";
    }
    return "idle";
}

}  // namespace

SetupShell::SetupShell(BootstrapHost& host, BootstrapResources resources,
                       Options options)
    : host_(host),
      resources_(std::move(resources)),
      options_(std::move(options)) {
    painter_ = options_.painter ? options_.painter : &default_painter_;
    ctx_.host = &host_;
    ctx_.submitted = &frame_;
    // The screen's own, which lives longer.
    ctx_.resources = &resources_;
}

std::unique_ptr<SetupShell> SetupShell::create(BootstrapHost& host,
                                               BootstrapResources resources,
                                               Options options,
                                               std::string& error) {
    if (!resources.ok) {
        error = resources.error;
        return nullptr;
    }
    std::unique_ptr<SetupShell> shell(
        new SetupShell(host, std::move(resources), std::move(options)));
    if (!shell->boot(error)) return nullptr;
    return shell;
}

SetupShell::~SetupShell() {
    // In this order.

    // 1. The sound, which would go on otherwise.
    if (options_.audio) {
        options_.audio->stop_all();
        options_.audio.reset();
    }
    step(kTeardownAudioStopped);

    // 2. The painter, which uses the frame and the bundle.
    painter_ = nullptr;
    step(kTeardownPainterDetached);

    // 3. The host is taken out of the Lua state, so that whatever still runs when that is
    // closed raises an error.
    if (vm_ && vm_->raw()) detach_bootstrap_bindings(vm_->raw());
    ctx_.host = nullptr;
    ctx_.submitted = nullptr;
    step(kTeardownBindingsDetached);

    // 4. The frame.
    frame_ = ShellFrame{};
    step(kTeardownFrameReleased);

    // 5. The Lua state.
    vm_.reset();
    step(kTeardownVmClosed);
}

void SetupShell::step(const char* name) {
    if (options_.on_teardown_step) options_.on_teardown_step(name);
}

lua_State* SetupShell::lua() const {
    return vm_ ? vm_->raw() : nullptr;
}

BootState SetupShell::state() const { return host_.state(); }

bool SetupShell::dialog_open() const { return ctx_.dialog_open; }

bool SetupShell::boot(std::string& error) {
    vm_.emplace();
    if (!vm_->raw()) {
        error = "the bundled setup runtime could not create a Lua state";
        return false;
    }

    install_bootstrap_bindings(vm_->raw(), &ctx_);

    // Without files and programs: LuaState opens `io`, and with it `os`, and dofile and
    // loadfile would get at the game's files.
    {
        lua_State* Lv = vm_->raw();
        static const char* const kRemovedGlobals[] = {
            "dofile", "loadfile", "loadstring", "io", "os", "debug", "require",
        };
        for (const char* name : kRemovedGlobals) {
            lua_pushnil(Lv);
            lua_setglobal(Lv, name);
        }
    }

    // Values only. What the Lua can do is in the Bootstrap table.
    lua_State* L = vm_->raw();
    lua_newtable(L);
    const auto set_number = [L](const char* key, double value) {
        lua_pushstring(L, key);
        lua_pushnumber(L, static_cast<lua_Number>(value));
        lua_rawset(L, -3);
    };
    const auto set_string = [L](const char* key, const std::string& value) {
        lua_pushstring(L, key);
        lua_pushstring(L, value.c_str());
        lua_rawset(L, -3);
    };
    set_number("width", options_.width);
    set_number("height", options_.height);
    set_number("scale", options_.scale);
    set_string("language", options_.language);
    lua_pushstring(L, "askedFor");
    lua_pushboolean(L, options_.asked_for ? 1 : 0);
    lua_rawset(L, -3);
    lua_setglobal(L, "BootstrapEnv");

    // In the manifest's order and in one environment. An error means that the bundle is broken,
    // and the screen does not start.
    for (const auto& script : resources_.scripts) {
        auto result = vm_->do_buffer(script.source.data(), script.source.size(),
                                     script.chunk_name.c_str());
        if (!result.ok()) {
            error = "bundled setup script failed: " + result.error().message;
            faulted_ = true;
            last_error_ = error;
            return false;
        }
    }

    // Checked here, so that a wrong file gives one clear message.
    static const char* const kRequired[] = {"Frame", "Key", "Text", "Paste",
                                            "Click", "Browsed"};
    lua_getglobal(L, "Setup");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        error = "the bundled setup package defined no global Setup table";
        faulted_ = true;
        last_error_ = error;
        return false;
    }
    for (const char* name : kRequired) {
        lua_pushstring(L, name);
        lua_rawget(L, -2);
        const bool present = lua_isfunction(L, -1);
        lua_pop(L, 1);
        if (!present) {
            lua_pop(L, 1);
            error = std::string("the bundled setup package has no Setup.") +
                    name;
            faulted_ = true;
            last_error_ = error;
            return false;
        }
    }
    lua_pop(L, 1);

    // A first start is no error.
    spdlog::info("first run: setup shell ready ({} scripts, {}x{} @ {}x)",
                 resources_.scripts.size(), options_.width, options_.height,
                 options_.scale);
    return true;
}

bool SetupShell::push_setup_function(const char* fn) {
    lua_State* L = vm_->raw();
    lua_getglobal(L, "Setup");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        fault(std::string("Setup table vanished before Setup.") + fn);
        return false;
    }
    lua_pushstring(L, fn);
    lua_rawget(L, -2);
    lua_remove(L, -2);  // the Setup table
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        fault(std::string("Setup.") + fn + " is not a function");
        return false;
    }
    return true;
}

bool SetupShell::call_setup(const char* fn, int nargs, int nresults) {
    // The function goes below its arguments.
    lua_State* L = vm_->raw();
    if (lua_pcall(L, nargs, nresults, 0) != 0) {
        const char* message = lua_tostring(L, -1);
        std::string text = message
                               ? message
                               : std::string("(non-string error object: ") +
                                     lua_typename(L, lua_type(L, -1)) + ")";
        lua_pop(L, 1);
        fault(std::string("Setup.") + fn + ": " + text);
        return false;
    }
    return true;
}

void SetupShell::fault(const std::string& message) {
    // Once, and then the screen stops.
    if (!faulted_) {
        faulted_ = true;
        last_error_ = message;
        spdlog::error("first run: setup shell faulted: {}", message);
    }
    finished_ = true;
}

void SetupShell::finish_if_done() {
    // Validated: it was applied. Still Configuring: it was left.
    if (host_.state() == BootState::Validated) finished_ = true;
    if (ctx_.left) finished_ = true;
}

bool SetupShell::render_frame(double dt) {
    if (faulted_ || finished_) return false;

    // 1. The dialog, once a frame, because it gives its answer only once.
    const auto browse = host_.poll_browse();
    using Status = platform::DirectoryPicker::Status;
    if (browse.status == Status::Chosen || browse.status == Status::Cancelled ||
        browse.status == Status::Failed) {
        // However it ended.
        ctx_.dialog_open = false;
        if (!push_setup_function("Browsed")) return false;
        lua_State* L = vm_->raw();
        lua_pushstring(L, picker_status_token(browse.status));
        lua_pushstring(L, browse.path.string().c_str());
        lua_pushstring(L, browse.error.c_str());
        if (!call_setup("Browsed", 3, 0)) return false;
    }

    // 2. One frame of Lua.
    if (!push_setup_function("Frame")) return false;
    lua_pushnumber(vm_->raw(), static_cast<lua_Number>(dt));
    ctx_.frame_submitted = false;
    if (!call_setup("Frame", 1, 0)) return false;

    if (!ctx_.frame_submitted) {
        fault("Setup.Frame returned without calling Bootstrap.SubmitFrame");
        return false;
    }

    // 3. What Lua cannot say of itself.
    frame_.dialog_open = dialog_open();
    const ShellWidget* focused = frame_.find(frame_.focus_id);
    frame_.interactive = !frame_.widgets.empty() && focused != nullptr &&
                         focused->focusable && focused->enabled &&
                         resources_.has_font();

    // 4. The music, when the screen can be used. Does nothing when it plays already.
    if (options_.audio && frame_.interactive) {
        options_.audio->music(kMusicAmbient);
    }

    ++frames_rendered_;
    if (painter_) painter_->paint(frame_, resources_);

    finish_if_done();
    return !finished_;
}

bool SetupShell::key(ShellKey k) {
    if (faulted_ || finished_) return false;
    if (!push_setup_function("Key")) return false;
    lua_pushstring(vm_->raw(), key_token(k));
    if (!call_setup("Key", 1, 0)) return false;
    finish_if_done();
    return true;
}

bool SetupShell::text(const std::string& utf8) {
    if (faulted_ || finished_) return false;
    if (!push_setup_function("Text")) return false;
    lua_pushstring(vm_->raw(), utf8.c_str());
    if (!call_setup("Text", 1, 0)) return false;
    finish_if_done();
    return true;
}

bool SetupShell::paste(const std::string& utf8) {
    if (faulted_ || finished_) return false;
    if (!push_setup_function("Paste")) return false;
    lua_pushstring(vm_->raw(), utf8.c_str());
    if (!call_setup("Paste", 1, 0)) return false;
    finish_if_done();
    return true;
}

bool SetupShell::click(ShellPointer p) {
    if (faulted_ || finished_) return false;
    if (!push_setup_function("Click")) return false;
    lua_pushnumber(vm_->raw(), static_cast<lua_Number>(p.x));
    lua_pushnumber(vm_->raw(), static_cast<lua_Number>(p.y));
    if (!call_setup("Click", 2, 0)) return false;
    finish_if_done();
    return true;
}

}  // namespace osc::bootstrap
