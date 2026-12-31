#include "app/app_runtime.hpp"

#include "lua/category_utils.hpp"
#include "renderer/full_screen.hpp"

#include <chrono>
#include <utility>

#include <spdlog/spdlog.h>

namespace osc {

AppRuntime::AppRuntime(lua::InitConfig config) : config_(std::move(config)) {}

bool AppRuntime::open_window(bool headless, const WindowOptions& options) {
    if (headless) return false;
    renderer_ = std::make_unique<renderer::Renderer>();

    // From the settings, which have checked it; 0 or less would be an error for Vulkan.
    const int w = options.width > 0 ? options.width : 1600;
    const int h = options.height > 0 ? options.height : 900;
    if (renderer_->init(w, h, "OpenSupcom")) return true;

    // Said here, where it happens. Renderer::init logs the reason.
    spdlog::warn("Renderer init failed — no window this run (see the Vulkan "
                 "errors above for the cause). The boot will continue headless "
                 "and finish with 100 ticks; --capture-frames will produce "
                 "nothing, because there is no swapchain to read back.");
    renderer_.reset();
    return false;
}

void AppRuntime::fill_screen() {
    if (!renderer_ || renderer::hidden_window()) return;
    spdlog::info("window: full screen");
    renderer::fill_screen(renderer_->window());
    // macOS slides the window there while its events are handled, and loading the game would hold them up.
    const auto begin = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - begin < std::chrono::seconds(1)) renderer_->present_loading_frame(nullptr);
}

void AppRuntime::create_sound_manager(bool headless, audio::SoundManager::Output output) {
    // In the log, because a wrong folder only shows as silence.
    const fs::path sounds = config_.fa_path / "sounds";
    spdlog::info("Audio: sound banks from {}{}", sounds.string(),
                 headless ? " (headless, not opened)" : "");
    sound_mgr_ = std::make_unique<audio::SoundManager>(sounds, headless, output);
}

void AppRuntime::create_ui_state() {
    // Not in the constructor, because the order in which the states are made is part of the log
    // of loads.
    ui_lua_state_.emplace();
    lua::set_category_side(ui_lua_state_->raw(), Side::Watcher);
    ui_thread_manager_.emplace(ui_lua_state_->raw());
}

void AppRuntime::create_ui_store() {
    OSC_CHECK(ui_lua_state_, "create_ui_store() before create_ui_state()");
    ui_store_.emplace(ui_lua_state_->raw());
}

lua::LuaState& AppRuntime::ui_lua_state() {
    // A mistake in the program, so it ends here.
    OSC_CHECK(ui_lua_state_, "ui_lua_state() before create_ui_state()");
    return *ui_lua_state_;
}

blueprints::BlueprintStore& AppRuntime::ui_store() {
    OSC_CHECK(ui_store_, "ui_store() before create_ui_store()");
    return *ui_store_;
}

sim::ThreadManager& AppRuntime::ui_thread_manager() {
    OSC_CHECK(ui_thread_manager_, "ui_thread_manager() before create_ui_state()");
    return *ui_thread_manager_;
}

} // namespace osc
