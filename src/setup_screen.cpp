#include "setup_screen.hpp"

#include "app/app_runtime.hpp"
#include "bootstrap/bootstrap_audio.hpp"
#include "bootstrap/bootstrap_host.hpp"
#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/fa_path_record.hpp"
#include "bootstrap/renderer_painter.hpp"
#include "bootstrap/setup_shell.hpp"
#include "bootstrap/shell_input.hpp"
#include "config/command_line.hpp"
#include "content/content_validation.hpp"
#include "content/discovery.hpp"
#include "core/utf8.hpp"
#include "platform/show_in_folder.hpp"
#include "platform/system_facts.hpp"
#include "renderer/frame_capture.hpp"
#include "renderer/renderer.hpp"
#include "start_notice.hpp"

#include <GLFW/glfw3.h>

#include <filesystem>
#include <spdlog/spdlog.h>
#include <string_view>
#include <utility>
#include <vector>

namespace osc {
namespace {

// Keys and the mouse for the setup screen, which comes before the interface that has
// UIDispatch. A queue, because GLFW calls back whenever it likes.
struct ShellInputQueue {
    std::vector<osc::bootstrap::ShellKey> keys;
    std::string text, paste;
    std::vector<osc::bootstrap::ShellPointer> clicks;

    void clear() { keys.clear(); text.clear(); paste.clear(); clicks.clear(); }
};

/// A path as people copy it: Finder's "Copy as Pathname" quotes one with a blank in
/// it, and a terminal's line ends in a new line.
std::string pasted_path(std::string_view text) {
    text = text.substr(0, text.find_first_of("\r\n"));
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text.size() > 1 && (text.front() == '\'' || text.front() == '"') &&
        text.back() == text.front())
        text = text.substr(1, text.size() - 2);
    return std::string(text);
}

ShellInputQueue& shell_input_queue() {
    static ShellInputQueue q;
    return q;
}

osc::bootstrap::ShellKey map_shell_key(int key, int mods) {
    using K = osc::bootstrap::ShellKey;
    switch (key) {
        case GLFW_KEY_TAB:
            return (mods & GLFW_MOD_SHIFT) ? K::ShiftTab : K::Tab;
        case GLFW_KEY_ENTER:
        case GLFW_KEY_KP_ENTER:  return K::Enter;
        case GLFW_KEY_ESCAPE:    return K::Escape;
        case GLFW_KEY_BACKSPACE: return K::Backspace;
        case GLFW_KEY_DELETE:    return K::Delete;
        case GLFW_KEY_LEFT:      return K::Left;
        case GLFW_KEY_RIGHT:     return K::Right;
        case GLFW_KEY_UP:        return K::Up;
        case GLFW_KEY_DOWN:      return K::Down;
        case GLFW_KEY_HOME:      return K::Home;
        case GLFW_KEY_END:       return K::End;
        case GLFW_KEY_SPACE:     return K::Space;
        default:                 return K::None;
    }
}

} // namespace

bool setup_asked_for(const cli::CommandLine& args) {
    return args.has("--setup") ||
           (args.screen() == cli::Screen::Shown && !args.has("--init") && platform::option_key_down());
}

bool setup_plays_itself(const cli::CommandLine& args) {
    return args.has("--first-run-autoapply") || args.has("--first-run-back");
}

std::optional<int> run_setup_screen(const cli::CommandLine& args, bool asked_for,
                                    const std::unique_ptr<platform::PlatformPaths>& host_paths,
                                    HostConfigResolution& host_resolution,
                                    const config::ValidationReport& host_report,
                                    renderer::Renderer* boot_renderer, StartNotice& start_notice,
                                    AppRuntime& app, lua::InitConfig& config,
                                    content::GameVersions& game_versions) {
    if (boot_renderer == nullptr) {
        spdlog::error(kNoWindow);
        return 1;
    }

    // The same as above, so that --config counts here as well.
    const auto& paths = host_paths;
    auto resources =
        osc::bootstrap::load_bootstrap_resources(paths->resource_dir());
    if (!resources.ok) {
        // Our own files are damaged. Said, because the window would just be black.
        spdlog::error("first run: bundled setup resources unusable: {}",
                      resources.error);
        return 1;
    }

    // The folder dialog. Out here, because it may still answer when the screen is gone.
    auto native_picker = osc::platform::make_native_picker();

    osc::bootstrap::HostServices services;
    services.paths = paths.get();
    services.picker = native_picker.get();
    services.validate_root = osc::content::validate_root;
    services.validate_pair = osc::content::validate_pair;
    services.discover = osc::content::discover;
    // Nobody wants the Finder on their screen from a test.
    if (args.screen() == cli::Screen::Shown && !args.has("--first-run-click"))
        services.show_in_folder = osc::platform::show_in_folder;
    else
        services.show_in_folder = [](const osc::fs::path& file) {
            spdlog::info("first run: the folder would open with {}", file.filename().string());
            return true;
        };
    services.persist_config = [&host_resolution](
                                  const osc::fs::path& path,
                                  const osc::config::HostConfig& cfg) {
        // With what a newer version has written.
        const auto status = osc::config::save(
            path, cfg, host_resolution.preserved_unknown_fields);
        return osc::bootstrap::PersistOutcome{
            status == osc::config::SaveStatus::Ok,
            osc::config::save_status_name(status),
            status == osc::config::SaveStatus::Ok
                ? std::string{}
                : std::string("could not write ") + path.string()};
    };
    // It has a third argument that is not needed here.
    services.record_fa_path = [](const osc::fs::path& faf_root,
                                 const osc::fs::path& fa_path) {
        return osc::bootstrap::record_fa_path_file(faf_root, fa_path);
    };

    osc::bootstrap::DefaultBootstrapHost host(std::move(services),
                                              host_resolution.config, host_report);

    // The music. Silent when nobody listens.
    osc::bootstrap::SetupShell::Options shell_options;
    shell_options.asked_for = asked_for;
    shell_options.audio = osc::bootstrap::make_bootstrap_audio(
        resources, /*gain=*/0.5f,
        /*headless=*/osc::renderer::hidden_window());

    std::string shell_error;
    auto shell = osc::bootstrap::SetupShell::create(
        host, std::move(resources), std::move(shell_options), shell_error);
    if (!shell) {
        spdlog::error("first run: setup shell failed to start: {}",
                      shell_error);
        return 1;
    }

    osc::bootstrap::RendererShellPainter painter(
        *boot_renderer, static_cast<int>(boot_renderer->width()),
        static_cast<int>(boot_renderer->height()));

    // --first-run-frames ends it after so many frames, for a test. 0 goes on until somebody
    // is done.
    const int first_run_frames =
        args.integer("--first-run-frames", 0);
    // The keys and the mouse.
    GLFWwindow* shell_window = boot_renderer->window();
    // The interface's own are there already. They are put back below.
    GLFWkeyfun prev_key = nullptr;
    GLFWcharfun prev_char = nullptr;
    GLFWmousebuttonfun prev_mouse = nullptr;
    if (shell_window != nullptr) {
        // The system's own arrow, because the game's is not there yet.
        glfwSetInputMode(shell_window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);

        prev_key = glfwSetKeyCallback(shell_window, [](GLFWwindow*, int key, int,
                                            int action, int mods) {
            if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
            if (key == GLFW_KEY_V && (mods & (GLFW_MOD_SUPER | GLFW_MOD_CONTROL))) {
                if (const char* copied = glfwGetClipboardString(nullptr))
                    shell_input_queue().paste = pasted_path(copied);
                return;
            }
            const auto k = map_shell_key(key, mods);
            if (k != osc::bootstrap::ShellKey::None) {
                shell_input_queue().keys.push_back(k);
            }
        });
        // Letters come this way, because only GLFW knows the keyboard's layout.
        prev_char = glfwSetCharCallback(shell_window, [](GLFWwindow*, unsigned cp) {
            if (cp >= 32 && cp != 127)
                osc::utf8::append(shell_input_queue().text, cp);
        });
        prev_mouse = glfwSetMouseButtonCallback(shell_window, [](GLFWwindow* w,
                                                    int button, int action,
                                                    int) {
            if (button != GLFW_MOUSE_BUTTON_LEFT || action != GLFW_PRESS) {
                return;
            }
            double mx = 0.0, my = 0.0;
            glfwGetCursorPos(w, &mx, &my);
            int ww = 0, wh = 0;
            glfwGetWindowSize(w, &ww, &wh);
            if (ww <= 0 || wh <= 0) return;
            // From points in the window to units of the layout, by the same function that
            // draws the screen.
            const auto vp = osc::bootstrap::shell_viewport(ww, wh, 1600, 900);
            if (!vp.valid()) return;
            // Beside the screen there is nothing to hit.
            shell_input_queue().clicks.push_back(
                {(static_cast<float>(mx) - static_cast<float>(vp.x)) *
                     1600.0f / static_cast<float>(vp.w),
                 (static_cast<float>(my) - static_cast<float>(vp.y)) *
                     900.0f / static_cast<float>(vp.h)});
        });
        shell_input_queue().clear();
    }

    // --first-run-autoapply <path>: fills in the screen as a person would, by clicks and
    // keys, so that a test gets past it.
    const std::string autoapply =
        args.text("--first-run-autoapply");
    const std::string autoapply_faf = args.text("--first-run-autoapply-faf");
    bool autoapply_done = false;
    int autoapply_step = 0;
    // --first-run-click: before that, it clicks on these widgets of layout.lua.
    std::string to_click = args.text("--first-run-click");
    // --first-run-back: presses Back, on a screen that was asked for.
    const bool go_back = args.has("--first-run-back");
    const auto centre = [](const osc::bootstrap::ShellWidget* w) {
        return osc::bootstrap::ShellPointer{w->rect.x + w->rect.w * 0.5f, w->rect.y + w->rect.h * 0.5f};
    };

    int shell_frames = 0;
    while (shell->render_frame(1.0 / 60.0)) {
        // Once a frame and not in the callback, which comes while the screen is being
        // drawn.
        auto& in = shell_input_queue();
        for (const auto k : in.keys) shell->key(k);
        if (!in.text.empty()) shell->text(in.text);
        if (!in.paste.empty()) shell->paste(in.paste);
        for (const auto& c : in.clicks) shell->click(c);
        in.clear();

        if (go_back && shell_frames == 1)
            if (const auto* back = shell->frame().find("button.back")) shell->click(centre(back));

        // One step in each frame, because what can be clicked is worked out anew each time.
        if (!to_click.empty() && shell_frames >= 1) {
            const auto end = to_click.find(',');
            const std::string name = to_click.substr(0, end);
            if (const auto* widget = shell->frame().find(name)) shell->click(centre(widget));
            else spdlog::error("first run: there is no {} to click", name);
            to_click.erase(0, end == std::string::npos ? end : end + 1);
        } else if (!autoapply.empty() && !autoapply_done && shell_frames >= 1) {
            const auto& f = shell->frame();
            // Pasted, not typed: the field can be filled in already, by the path that the
            // FAF folder's fa_path.lua names.
            const auto fill = [&](const char* id, const std::string& path) {
                if (const auto* field = f.find(id)) {
                    shell->click(centre(field));
                    shell->paste(path);
                }
            };
            switch (autoapply_step) {
                case 0:
                    fill("field.fa", autoapply);
                    break;
                case 1:
                    if (!autoapply_faf.empty()) fill("field.faf", autoapply_faf);
                    break;
                case 2:
                    // Playing without FAF has to be chosen.
                    if (const auto* route = f.find(autoapply_faf.empty() ? "choice.retail"
                                                                         : "choice.faf")) {
                        shell->click(centre(route));
                    }
                    break;
                default:
                    if (const auto* apply = f.find("button.apply")) {
                        spdlog::info("first run: autoapply Continue "
                                     "enabled={}", apply->enabled ? 1 : 0);
                        if (const auto* st = f.find("status.summary")) {
                            spdlog::info("first run: autoapply status '{}'",
                                         st->text);
                        }
                        shell->click(centre(apply));
                    }
                    autoapply_done = true;
                    break;
            }
            ++autoapply_step;
        }
        if (setup_plays_itself(args) && shell_frames > 300) {
            spdlog::error("first run: autoapply: the setup screen did not let go");
            break; // and a hidden one has nobody to put it right
        }

        painter.resize(static_cast<int>(boot_renderer->width()),
                       static_cast<int>(boot_renderer->height()));
        painter.paint(shell->frame(), shell->resources());
        ++shell_frames;
        if (boot_renderer->should_close() || boot_renderer->device_lost()) break;
        if (first_run_frames > 0 && shell_frames >= first_run_frames) break;
    }

    // The ones from before are put back, or the menu could not be clicked.
    if (shell_window != nullptr) {
        glfwSetKeyCallback(shell_window, prev_key);
        glfwSetCharCallback(shell_window, prev_char);
        glfwSetMouseButtonCallback(shell_window, prev_mouse);
        // There were none, so the menu will not hear anything.
        if (prev_key == nullptr || prev_mouse == nullptr) {
            spdlog::warn("first run: no front-end input callbacks to "
                         "restore — the UI may not respond to input");
        }
        // From here on the game draws its own.
        glfwSetInputMode(shell_window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
    }

    if (shell->faulted()) {
        spdlog::error("The setup screen cannot go on, its own script has failed: {}",
                      shell->last_error());
        return 1;
    }

    if (boot_renderer->device_lost()) {
        spdlog::error(osc::kGraphicsGone);
        start_notice.title = osc::kHadToEnd;
        return 1;
    }
    if (first_run_frames > 0) {
        // The test reads this line. With a folder for pictures there is one of it.
        spdlog::info("first run: FRAME-GATE presented={} frames={} raster={}",
                     painter.presented() ? 1 : 0, painter.presents(),
                     painter.rasterizations());
        const std::string dir =
            args.text("--capture-dir");
        if (!dir.empty()) {
            std::vector<osc::u8> rgba;
            osc::u32 cw = 0, ch = 0;
            if (boot_renderer->capture_frame(rgba, cw, ch)) {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                osc::renderer::write_png(dir + "/first_run.png", rgba, cw, ch);
                spdlog::info("first run: wrote {}/first_run.png", dir);
            }
        }
        return painter.presented() ? 0 : 1;
    }

    const bool applied =
        host.state() == osc::bootstrap::BootState::Validated;
    spdlog::info("first run: setup ended in {} after {} frames ({} rasters){}",
                 osc::bootstrap::boot_state_name(host.state()),
                 painter.presents(), painter.rasterizations(),
                 host.back_requested() ? ", and back into the game as it was" : "");

    if (applied) {
        host_resolution.config = host.config();
        if (host.detailed_log() && spdlog::get_level() > spdlog::level::debug) {
            spdlog::set_level(spdlog::level::debug);
            spdlog::info("Detailed log: on for this start alone, by the setup screen");
        }
    } else if (!host.back_requested()) {
        start_notice.log.clear();
        return setup_plays_itself(args) ? 1 : 0; // the user quit; that is not a failure
    }

    // Before the interface is made.
    shell.reset();

    // Pointers into the Lua state that is gone now.
    boot_renderer->ui_dispatch().reset();

    // And what else it has left with the renderer.
    boot_renderer->reset_after_setup_shell();

    // With what was chosen.
    const auto& content = host_resolution.config.content;
    config.fa_path = content.fa_path.value;
    if (!content.faf_path.value.empty()) config.faf_data_path = content.faf_path.value;
    // And the init file for it.
    {
        const auto derived =
            osc::derive_init_file(args, host_resolution.config,
                                  host_paths->resource_dir());
        if (!derived.empty()) config.init_file = derived;
    }
    // `app` has a copy from before.
    app.config() = config;

    spdlog::info("first run: continuing with FA path {} and init {}",
                 config.fa_path.string(), config.init_file.string());
    game_versions = osc::content::log_game_versions(config.fa_path, config.faf_data_path);

    if (!osc::fs::exists(config.init_file)) {
        // Which way was chosen, because the file alone would not say much.
        const bool faf = content.profile.value == osc::config::ContentProfile::Faf;
        spdlog::error(
            "first run: the {} route needs {}, which does not exist.{}",
            faf ? "Forged Alliance and FAF" : "Forged Alliance only",
            config.init_file.string(),
            faf ? " Check that the FAF data folder is a real FAF install."
                : " This file ships with OpenSupcom; the installation may "
                  "be incomplete.");
        return 1;
    }
    return std::nullopt;
}

} // namespace osc
