#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bootstrap/bootstrap_api.hpp"
#include "bootstrap/bootstrap_bindings.hpp"
#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/fallback_runtime.hpp"
#include "bootstrap/shell_input.hpp"
#include "bootstrap/shell_model.hpp"
#include "bootstrap/shell_painter.hpp"
#include "lua/lua_state.hpp"

// The setup screen. It is taken down in the order: sound, painter, the host out of the Lua
// state, the frame, the state. It has no controls of the game, no blueprints and no threads, so
// nothing of those has to be cleared. Each step is told to a TeardownObserver, for a test.

namespace osc::bootstrap {

// The sound of the screen. Null means silence.
class FallbackAudio {
public:
    virtual ~FallbackAudio() = default;
    // "focus" / "activate" / "success" / "error".
    virtual void cue(const std::string& name) = 0;

    // The music with that name, over and over. Called in every frame in which the screen can be
    // used, and does nothing when it plays already.
    virtual void music(const std::string& name) = 0;

    // First of all when the screen is taken down.
    virtual void stop_all() = 0;
};

// Its name in the manifest.
inline constexpr const char* kMusicAmbient = "ambient";

// In this order.
inline constexpr const char* kTeardownAudioStopped = "audio-stopped";
inline constexpr const char* kTeardownPainterDetached = "painter-detached";
inline constexpr const char* kTeardownBindingsDetached = "bindings-detached";
inline constexpr const char* kTeardownFrameReleased = "frame-released";
inline constexpr const char* kTeardownVmClosed = "lua-vm-closed";

class SetupShell : public FallbackRuntime {
public:
    using TeardownObserver = std::function<void(const char* step)>;

    struct Options {
        // In units of the layout.
        int width = 1600;
        int height = 900;
        float scale = 1.0f;
        std::string language = "en";
        // All was well, and the player wants to change something: Back instead of Quit.
        bool asked_for = false;

        ShellPainter* painter = nullptr;         // NullPainter when null
        std::unique_ptr<FallbackAudio> audio;    // silence when null
        TeardownObserver on_teardown_step;
    };

    // Null and `error` when the bundle is broken.
    static std::unique_ptr<SetupShell> create(BootstrapHost& host,
                                              BootstrapResources resources,
                                              Options options,
                                              std::string& error);

    ~SetupShell() override;

    // -- FallbackRuntime --
    BootState state() const override;
    bool render_frame(double dt) override;

    // -- Input --
    // False after an error in the Lua, which stops the screen; see last_error().
    bool key(ShellKey k);
    bool text(const std::string& utf8);
    /// From the clipboard: a whole path, which replaces what the field holds.
    bool paste(const std::string& utf8);
    bool click(ShellPointer p);

    // -- For tests --
    const ShellFrame& frame() const { return frame_; }
    bool faulted() const { return faulted_; }
    const std::string& last_error() const { return last_error_; }
    const BootstrapResources& resources() const { return resources_; }
    int frames_rendered() const { return frames_rendered_; }

    // One that this screen has opened.
    bool dialog_open() const;

    // To show what is not in it.
    lua_State* lua() const;

private:
    SetupShell(BootstrapHost& host, BootstrapResources resources,
               Options options);

    bool boot(std::string& error);
    // With `nargs` values on the stack. False after an error.
    bool call_setup(const char* fn, int nargs, int nresults);
    bool push_setup_function(const char* fn);
    void fault(const std::string& message);
    void step(const char* name);
    void finish_if_done();

    BootstrapHost& host_;
    BootstrapResources resources_;
    Options options_;

    NullPainter default_painter_;
    ShellPainter* painter_ = nullptr;

    BindingContext ctx_;
    ShellFrame frame_;

    // The destructor closes it by itself and does not go by the order here.
    std::optional<lua::LuaState> vm_;

    bool faulted_ = false;
    bool finished_ = false;
    std::string last_error_;
    int frames_rendered_ = 0;
};

}  // namespace osc::bootstrap
