#pragma once
/// What lives as long as the program: the window, the files, the interface's Lua state and its
/// blueprints, the sound. A match has its own (SessionRuntime).
/// The parts are not made by the constructor but by the functions below, one after the other,
/// and are destroyed in the reverse order of their declaration: a BlueprintStore has to go
/// before the Lua state that it belongs to.
#include <memory>
#include <optional>
#include <string>

#include "audio/sound_manager.hpp"
#include "blueprints/blueprint_store.hpp"
#include "core/check.hpp"
#include "core/game_state.hpp"
#include "core/types.hpp"
#include "lua/init_loader.hpp"
#include "lua/lua_state.hpp"
#include "renderer/input_handler.hpp"
#include "renderer/renderer.hpp"
#include "sim/thread_manager.hpp"
#include "core/front_end_data.hpp"
#include "core/localization.hpp"
#include "core/preferences.hpp"
#include "ui/keymap.hpp"
#include "ui/ui_control.hpp"
#include "ui/wld_ui_provider.hpp"
#include "vfs/virtual_file_system.hpp"

namespace osc {

/// For open_window(). Outside of the class, because a default argument cannot use it otherwise.
struct WindowOptions {
    int width = 1600;
    int height = 900;
};

class AppRuntime {
public:
    explicit AppRuntime(lua::InitConfig config);

    /// False without a window, whether asked for or because it failed.
    bool open_window(bool headless, const WindowOptions& options = {});

    /// The window that is there takes the whole screen. Not one that nobody sees.
    void fill_screen();

    /// The interface's Lua state. After the map and the simulation of a --map start.
    void create_ui_state();

    /// Its blueprints, which are loaded again for this state.
    void create_ui_store();

    /// One for the whole program, as in retail. `headless`: nothing is played or decoded.
    void create_sound_manager(bool headless = false,
                              audio::SoundManager::Output output =
                                  audio::SoundManager::Output::Device);

    // -- What there is --

    lua::InitConfig& config() { return config_; }
    const lua::InitConfig& config() const { return config_; }
    vfs::VirtualFileSystem& vfs() { return vfs_; }
    lua::InitLoader& loader() { return loader_; }
    audio::SoundManager* sound_manager() { return sound_mgr_.get(); }

    /// Not before create_ui_state().
    lua::LuaState& ui_lua_state();
    blueprints::BlueprintStore& ui_store();
    ui::WldUIProvider& wld_provider() { return wld_provider_; }
    ui::UIControlRegistry& ui_registry() { return ui_registry_; }
    sim::ThreadManager& ui_thread_manager();
    u32& ui_frame_count() { return ui_frame_count_; }
    ui::KeyMapRegistry& keymap_registry() { return keymap_registry_; }
    core::Localization& localization() { return loc_cache_; }
    core::Preferences& preferences() { return prefs_; }
    FrontEndData& front_end_data() { return front_end_data_; }
    GameStateManager& game_state_mgr() { return game_state_mgr_; }
    renderer::Renderer* renderer() { return renderer_.get(); }

private:
    // Destroyed in the reverse order, so this must stay.
    lua::InitConfig config_;
    std::unique_ptr<renderer::Renderer> renderer_;   // null when headless
    vfs::VirtualFileSystem vfs_;
    lua::InitLoader loader_;
    std::unique_ptr<audio::SoundManager> sound_mgr_;

    // First the state, then what has to go before it.
    std::optional<lua::LuaState> ui_lua_state_;
    std::optional<blueprints::BlueprintStore> ui_store_;
    ui::WldUIProvider wld_provider_;
    ui::UIControlRegistry ui_registry_;
    std::optional<sim::ThreadManager> ui_thread_manager_;
    u32 ui_frame_count_ = 0;
    ui::KeyMapRegistry keymap_registry_;
    core::Localization loc_cache_;
    core::Preferences prefs_;
    FrontEndData front_end_data_;
    GameStateManager game_state_mgr_;
};

} // namespace osc
