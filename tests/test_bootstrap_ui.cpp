// The setup screen: its Lua package, its files and its host. Here and not in
// osc_first_run_tests, because it runs real Lua, which needs the whole engine. Everything is
// compared by value: the screen hands over a ShellFrame, and the tests read that, the settings
// and the files. No GPU.

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "app/host_settings.hpp"
#include "app/next_start.hpp"
#include "audio/music_player.hpp"
#include "bootstrap/boot_state.hpp"
#include "bootstrap/bootstrap_audio.hpp"
#include "bootstrap/bootstrap_host.hpp"
#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/fa_path_record.hpp"
#include "bootstrap/renderer_painter.hpp"
#include "bootstrap/setup_shell.hpp"
#include "bootstrap/shell_model.hpp"
#include "bootstrap_files.hpp"
#include "config/command_line.hpp"
#include "config/config_file.hpp"
#include "platform/directory_picker.hpp"
#include "platform/platform_paths.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using osc::bootstrap::BootState;
using osc::bootstrap::DefaultBootstrapHost;
using osc::bootstrap::HostServices;
using osc::bootstrap::PersistOutcome;
using osc::bootstrap::SetupShell;
using osc::bootstrap::ShellFrame;
using osc::bootstrap::ShellKey;
using osc::bootstrap::ShellWidget;
using osc::bootstrap::WidgetKind;
using osc::platform::DirectoryPicker;
using osc::platform::ScriptedPicker;

namespace fs = std::filesystem;
namespace bs = osc::bootstrap;
namespace cfg = osc::config;
namespace content = osc::content;

namespace {

// A new, empty folder in the build tree for each test.
fs::path fresh_dir(const std::string& name) {
    static int counter = 0;
    fs::path dir = fs::path(OSC_TEST_TMP_DIR) / "bootstrap" /
                   (name + "-" + std::to_string(++counter));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// A check of folders that always says yes, so that the way through to the end can be tested.
content::RootValidation usable_root(content::RootKind kind,
                                    const fs::path& path) {
    content::RootValidation v;
    v.kind = kind;
    v.path = path;
    v.usable = !path.empty();
    v.detected_profile = kind == content::RootKind::ForgedAlliance
                             ? cfg::ContentProfile::RetailOnly
                             : cfg::ContentProfile::Faf;
    v.can_record_fa_path = true;
    return v;
}

cfg::ValidationReport no_pair_problems(const content::RootValidation&,
                                       const content::RootValidation&,
                                       cfg::ContentProfile) {
    return {};
}

std::vector<content::DiscoveryCandidate> no_candidates(content::RootKind) {
    return {};
}

// One that was found, with what the check says of it, as discover() makes them.
content::DiscoveryCandidate candidate(content::RootKind kind,
                                      const std::string& path,
                                      const std::string& how_found,
                                      bool usable = true) {
    content::DiscoveryCandidate c;
    c.path = path;
    c.kind = kind;
    c.how_found = how_found;
    c.validation.kind = kind;
    c.validation.path = path;
    c.validation.usable = usable;
    c.validation.detected_profile = kind == content::RootKind::ForgedAlliance
                                        ? cfg::ContentProfile::RetailOnly
                                        : cfg::ContentProfile::Faf;
    c.validation.can_record_fa_path = true;
    return c;
}

// Notes what it was asked to save, and in which order.
struct RecordingPersistence {
    std::vector<std::string> steps;
    fs::path config_path;
    std::string fa_at_save;
    fs::path faf_root;
    fs::path fa_recorded;
    bool config_fails = false;

    bs::PersistConfigFn config_fn() {
        return [this](const fs::path& path, const cfg::HostConfig& config) {
            steps.push_back("config.json");
            config_path = path;
            fa_at_save = config.content.fa_path.value;
            if (config_fails) {
                return PersistOutcome{false, "config_write_failed",
                                      "injected failure"};
            }
            return PersistOutcome{true, "", ""};
        };
    }

    bs::RecordFaPathFn fa_path_fn() {
        return [this](const fs::path& root, const fs::path& fa) {
            steps.push_back("fa_path.lua");
            faf_root = root;
            fa_recorded = fa;
            return PersistOutcome{true, "", ""};
        };
    }
};

struct RecordingAudio : public bs::FallbackAudio {
    std::vector<std::string>* log;
    explicit RecordingAudio(std::vector<std::string>* l) : log(l) {}
    void cue(const std::string& name) override { log->push_back("cue:" + name); }
    // Only the first start of a piece of music, because the screen asks for it in every frame.
    void music(const std::string& name) override {
        if (name == playing) return;
        playing = name;
        log->push_back("music:" + name);
    }
    void stop_all() override {
        playing.clear();
        log->push_back("audio.stop_all");
    }
    std::string playing;
};

// Everything that the screen needs, in the right order.
struct Fixture {
    fs::path config_dir;
    std::unique_ptr<osc::platform::PlatformPaths> paths;
    ScriptedPicker picker;
    RecordingPersistence persistence;
    std::vector<std::string> teardown;
    std::unique_ptr<DefaultBootstrapHost> host;
    std::unique_ptr<SetupShell> shell;
    std::string error;

    explicit Fixture(const std::string& name, bool permissive_validator = true,
                     bs::DiscoverFn discover = no_candidates,
                     bs::ValidateRootFn validator = nullptr,
                     DirectoryPicker* other_picker = nullptr) {
        config_dir = fresh_dir(name);
        paths = osc::platform::make_fixed_paths(config_dir,
                                                bs::developer_resource_dir());

        HostServices services;
        services.paths = paths.get();
        services.picker = other_picker ? other_picker : &picker;
        services.persist_config = persistence.config_fn();
        services.record_fa_path = persistence.fa_path_fn();
        services.discover = std::move(discover);
        if (permissive_validator) {
            services.validate_root = usable_root;
            services.validate_pair = no_pair_problems;
        }
        // `validator` counts more than `permissive_validator`, for a folder that is FAF's.
        if (validator) services.validate_root = std::move(validator);

        host = std::make_unique<DefaultBootstrapHost>(
            std::move(services), cfg::compiled_defaults(),
            cfg::ValidationReport{});
    }

    bool start(SetupShell::Options options = {}) {
        options.on_teardown_step = [this](const char* step) {
            teardown.push_back(step);
        };
        auto resources = bs::load_bootstrap_resources(paths->resource_dir());
        // UNSCOPED_INFO, so that the message is still there when the caller's
        // REQUIRE(fx.start()) fails.
        if (!resources.ok) {
            UNSCOPED_INFO("bundle did not load from "
                          << paths->resource_dir() << ": " << resources.error);
        }
        shell = SetupShell::create(*host, std::move(resources),
                                   std::move(options), error);
        if (shell == nullptr) {
            UNSCOPED_INFO("setup shell did not start: " << error);
        }
        return shell != nullptr;
    }
};

const ShellWidget* require_widget(const ShellFrame& frame, const char* id) {
    const ShellWidget* w = frame.find(id);
    REQUIRE(w != nullptr);
    return w;
}

// In the units of the layout.
void click_widget(SetupShell& shell, const ShellWidget* w) {
    REQUIRE(shell.click({w->rect.x + (w->rect.w * 0.5f),
                         w->rect.y + (w->rect.h * 0.5f)}));
}

}  // namespace

// -- The files --

TEST_CASE("the bundled manifest loads by real path, with no VFS",
          "[first-run][bootstrap]") {
    // Without the game there are no fonts and no VFS, so all that the screen draws with comes
    // from the disk.
    const auto resources =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    INFO(resources.error);
    REQUIRE(resources.ok);

    CHECK(resources.version == 1);
    CHECK(resources.scripts.size() == 4);

    // In the order that they need each other.
    CHECK(resources.scripts[0].path.filename() == "strings_en.lua");
    CHECK(resources.scripts[3].path.filename() == "setup.lua");

    // "@<path>", so that an error of Lua names a file that can be opened.
    CHECK(resources.scripts[0].chunk_name[0] == '@');

    const bs::BootstrapAsset* font = resources.asset("font", "body");
    REQUIRE(font != nullptr);
    CHECK(font->bytes.size() > 1000);
    CHECK(fs::exists(font->path));

    // The one picture, for this screen, the loading screen and the icon.
    const bs::BootstrapAsset* logo = resources.asset("image", "logo");
    REQUIRE(logo != nullptr);
    // By its bytes and not by its name.
    CHECK(logo->bytes[0] == 0x89);
    CHECK(logo->bytes[1] == 'P');
    // Square and transparent, as an icon has to be.
    CHECK(logo->width == logo->height);
}

TEST_CASE("a missing bundle is a reported state, not a crash",
          "[first-run][bootstrap]") {
    const auto resources = bs::load_bootstrap_resources(fresh_dir("empty-res"));
    CHECK_FALSE(resources.ok);
    CHECK(resources.error.find("bootstrap.manifest") != std::string::npos);
}

TEST_CASE("a manifest cannot name a file outside the bundle",
          "[first-run][bootstrap]") {
    // The list must not name a file outside its folder.
    const fs::path root = fresh_dir("escape");
    fs::create_directories(root / "bootstrap");
    {
        std::ofstream out(root / "bootstrap" / "bootstrap.manifest");
        out << "version 1\nlua ../../outside.lua\n";
    }

    const auto resources = bs::load_bootstrap_resources(root);
    CHECK_FALSE(resources.ok);
    CHECK(resources.error.find("escapes the bundle") != std::string::npos);
}

TEST_CASE("the bundled retail init is named by the manifest and resolved in C++",
          "[first-run][bootstrap]") {
    // The list and the program name the same init file.
    const auto resources =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    INFO(resources.error);
    REQUIRE(resources.ok);

    const bs::BootstrapAsset* init = resources.asset("init", "retail");
    REQUIRE(init != nullptr);
    CHECK(init->path == bs::bundled_retail_init(bs::developer_resource_dir()));
    REQUIRE(fs::exists(init->path));

    // It is not among the scripts that run here; the engine runs it later, in another state.
    for (const auto& script : resources.scripts) {
        CHECK(script.path.filename() != "init_retail.lua");
    }
}

TEST_CASE("the bundled retail init mounts the retail archives from fa_path",
          "[first-run][bootstrap]") {
    // The game without FAF has no init file, so this is it. It goes by `fa_path` and names no
    // computer's folder.
    const fs::path init =
        bs::bundled_retail_init(bs::developer_resource_dir());
    REQUIRE(fs::exists(init));

    // Without the comments, which may name one.
    std::string body;
    {
        std::ifstream in(init);
        std::string line;
        while (std::getline(in, line)) {
            const auto comment = line.find("--");
            if (comment != std::string::npos) line.resize(comment);
            body += line;
            body += '\n';
        }
    }

    CHECK(body.find("fa_path") != std::string::npos);
    CHECK(body.find("/gamedata/") != std::string::npos);
    CHECK(body.find("hook") != std::string::npos);
    // No absolute path.
    CHECK(body.find("/Users/") == std::string::npos);
    CHECK(body.find("C:/") == std::string::npos);
}

TEST_CASE("a bundle with no outline face loads, and the bitmap takes over",
          "[first-run][bootstrap][font]") {
    // Without its first font the screen still works. By the loader and a list on the disk, as
    // in the program.
    const fs::path root = fresh_dir("no-outline");
    fs::create_directories(root);
    std::error_code ec;
    fs::copy(bs::developer_resource_dir() / "bootstrap", root / "bootstrap",
             fs::copy_options::recursive, ec);
    REQUIRE_FALSE(ec);

    const fs::path manifest = root / "bootstrap" / "bootstrap.manifest";
    std::string body;
    {
        std::ifstream in(manifest);
        std::string line;
        while (std::getline(in, line)) {
            // Only the bitmap font is left.
            if (line.find("font body ") == 0) continue;
            body += line;
            body += '\n';
        }
    }
    { std::ofstream out(manifest); out << body; }

    const auto resources = bs::load_bootstrap_resources(root);
    INFO(resources.error);
    REQUIRE(resources.ok);                       // it LOADS -- the whole point
    CHECK(resources.asset("font", "body") == nullptr);
    REQUIRE(resources.body_font() != nullptr);
    CHECK(resources.body_font()->name == "bodyBitmap");
    CHECK(resources.has_font());
}

TEST_CASE("a nonsense text size is refused, not clamped",
          "[first-run][bootstrap][font]") {
    // A size of 0 or 5000 is said at once, because on the screen it would look like something
    // else.
    const auto bad = [](const std::string& line) {
        const fs::path root = fresh_dir("bad-text-size");
        fs::create_directories(root / "bootstrap");
        std::ofstream out(root / "bootstrap" / "bootstrap.manifest");
        out << "version 1\n" << line << "\n";
        out.close();
        return bs::load_bootstrap_resources(root);
    };

    CHECK_FALSE(bad("text body 0").ok);
    CHECK_FALSE(bad("text body 5000").ok);
    CHECK_FALSE(bad("text body -3").ok);
    CHECK_FALSE(bad("text body enormous").ok);
    CHECK_FALSE(bad("text body").ok);

    const auto message = bad("text body 5000").error;
    CHECK(message.find("out of range") != std::string::npos);
}

TEST_CASE("a bundle with no font at all is still refused",
          "[first-run][bootstrap][font]") {
    // But without any font it does not start.
    const fs::path root = fresh_dir("no-font");
    fs::create_directories(root / "bootstrap");
    {
        std::ofstream out(root / "bootstrap" / "bootstrap.manifest");
        out << "version 1\n";
    }
    const auto resources = bs::load_bootstrap_resources(root);
    CHECK_FALSE(resources.ok);
}

TEST_CASE("moving the caret repaints the screen",
          "[first-run][bootstrap][caret]") {
    // A click that only moves the caret has to be drawn. The painter draws again only when its
    // signature of the frame has changed, so its count of pictures is what is tested.
    Fixture fx("caret-repaint");
    bs::NullPainter counting;
    SetupShell::Options options;
    options.painter = &counting;
    REQUIRE(fx.start(std::move(options)));

    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    const ShellWidget* field = require_widget(fx.shell->frame(), "field.fa");
    click_widget(*fx.shell, field);
    fx.shell->text("/games/forged-alliance");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));

    // They differ in the caret alone.
    const ShellFrame& before = fx.shell->frame();
    const int caret_before = require_widget(before, "field.fa")->caret;
    REQUIRE(caret_before > 0);

    fx.shell->key(ShellKey::Home);
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    const int caret_after = require_widget(fx.shell->frame(), "field.fa")->caret;

    CHECK(caret_after == 0);
    CHECK(caret_after != caret_before);
    // The text is the same.
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value ==
          "/games/forged-alliance");
}

TEST_CASE("the painter's change signature notices a caret move",
          "[first-run][raster][caret]") {
    // The signature itself: another caret, another signature.
    ShellFrame a;
    a.width = 400;
    a.height = 200;
    ShellWidget f;
    f.id = "field.fa";
    f.kind = WidgetKind::Field;
    f.rect = {10.0f, 10.0f, 380.0f, 44.0f};
    f.value = "/games/forged-alliance";
    f.focusable = true;
    f.focused = true;
    f.caret = 22;
    a.widgets.push_back(f);

    ShellFrame b = a;
    b.widgets[0].caret = 0;

    CHECK(bs::shell_frame_signature(a) != bs::shell_frame_signature(b));
    // And the same frame has the same one, or everything would be drawn again each time.
    CHECK(bs::shell_frame_signature(a) == bs::shell_frame_signature(a));

    // And the pixels do differ.
    const auto resources =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    REQUIRE(resources.ok);
    const auto ra = bs::rasterize_shell(a, resources, 800, 400);
    const auto rb = bs::rasterize_shell(b, resources, 800, 400);
    CHECK(ra.rgba != rb.rgba);
}

TEST_CASE("the caret allows a mid-string correction",
          "[first-run][bootstrap][caret]") {
    // The caret moves, and text is put in and taken out where it is.
    Fixture fx("caret");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));

    const ShellWidget* field = require_widget(fx.shell->frame(), "field.fa");
    click_widget(*fx.shell, field);
    fx.shell->text("/games/FAX/bin");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value ==
          "/games/FAX/bin");

    // Back over "/bin" and behind the X, which is taken out.
    for (int i = 0; i < 4; ++i) fx.shell->key(ShellKey::Left);
    fx.shell->key(ShellKey::Backspace);
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "/games/FA/bin");

    // And put in there.
    fx.shell->text("F");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "/games/FAF/bin");

    // To the ends of all the text, not only of what can be seen.
    fx.shell->key(ShellKey::Home);
    fx.shell->text("Z");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "Z/games/FAF/bin");
}

TEST_CASE("the caret steps over a letter that is more than one byte",
          "[first-run][bootstrap][caret]") {
    Fixture fx("caret-letters");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.fa"));
    const auto value = [&] {
        REQUIRE(fx.shell->render_frame(1.0 / 60.0));
        return require_widget(fx.shell->frame(), "field.fa")->value;
    };
    fx.shell->text("/\xC3\xA5\xC3\xA4z"); // /åäz
    value();
    fx.shell->key(ShellKey::Left);
    fx.shell->key(ShellKey::Backspace);
    CHECK(value() == "/\xC3\xA5z");
    fx.shell->key(ShellKey::Left);
    fx.shell->text("b");
    CHECK(value() == "/b\xC3\xA5z");
    fx.shell->key(ShellKey::Delete);
    CHECK(value() == "/bz");
    fx.shell->key(ShellKey::Right);
    fx.shell->text("\xC3\xB6");
    CHECK(value() == "/bz\xC3\xB6");
}

TEST_CASE("a click places the caret where it landed",
          "[first-run][bootstrap][caret]") {
    // A click puts it there. Where that is only the painter knows, because the letters differ
    // in width.
    Fixture fx("caret-click");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.fa"));
    fx.shell->text("ABCDEFGH");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));

    // Asked anew after each frame, because the widgets of the last one are gone then.
    const ShellWidget* field = require_widget(fx.shell->frame(), "field.fa");

    // Near the left edge: at the beginning.
    fx.shell->click({field->rect.x + 2.0f, field->rect.y + field->rect.h * 0.5f});
    fx.shell->text("<");
    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    const std::string after = require_widget(fx.shell->frame(), "field.fa")->value;
    INFO("value after a click near the left edge: " << after);
    CHECK(after.find('<') == 0);

    // The painter reads it from the frame.
    CHECK(require_widget(fx.shell->frame(), "field.fa")->caret >= 0);
}

// -- The music --

TEST_CASE("the music bed is carried by PATH, not read into memory",
          "[first-run][bootstrap][audio]") {
    // It is played from the disk, so its bytes are not loaded.
    const auto resources =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    INFO(resources.error);
    REQUIRE(resources.ok);

    const bs::BootstrapAsset* bed =
        resources.asset("music", bs::kMusicAmbient);
    REQUIRE(bed != nullptr);
    CHECK(bed->role == "music");
    CHECK(bed->bytes.empty());
    REQUIRE(fs::exists(bed->path));
    CHECK(fs::file_size(bed->path) > 1000);
}

TEST_CASE("a bundle that names no music builds no audio at all",
          "[first-run][bootstrap][audio]") {
    // Without music there is no player at all.
    bs::BootstrapResources silent;
    silent.ok = true;
    CHECK(bs::make_bootstrap_audio(silent) == nullptr);

    const auto real =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    REQUIRE(real.ok);
    CHECK(bs::make_bootstrap_audio(real, 0.0f, /*headless=*/true) != nullptr);
}

TEST_CASE("the shipped music bed actually decodes",
          "[first-run][bootstrap][audio]") {
    // A real file is opened, because without stb_vorbis.c in sound_manager.cpp everything would
    // still compile and be silent. At a volume of 0.
    const auto resources =
        bs::load_bootstrap_resources(bs::developer_resource_dir());
    REQUIRE(resources.ok);
    const bs::BootstrapAsset* bed =
        resources.asset("music", bs::kMusicAmbient);
    REQUIRE(bed != nullptr);

    osc::audio::MusicPlayer player(/*headless=*/false);
    if (!player.play(bed->path, 0.0f, /*loop=*/true)) {
        // Without a sound device the test is skipped. Any other error is a failure.
        if (player.error().find("no audio device") != std::string::npos) {
            SKIP("no audio device on this host");
        }
        FAIL("the bundled music bed did not decode: " << player.error());
    }
    CHECK(player.playing());
    player.stop();
    CHECK_FALSE(player.playing());
}

// -- The first frame --

TEST_CASE("the shell reaches an interactive frame with an empty config "
          "directory and no game data",
          "[first-run][bootstrap]") {
    // With an empty settings folder and without a game. The real check of folders says no to
    // every path, and the screen comes up all the same.
    Fixture fx("interactive", /*permissive_validator=*/false);
    CHECK(fs::is_empty(fx.config_dir));

    bs::NullPainter painter;
    SetupShell::Options options;
    options.painter = &painter;
    REQUIRE(fx.start(std::move(options)));
    INFO(fx.error);

    REQUIRE(fx.shell->render_frame(1.0 / 60.0));
    const ShellFrame& frame = fx.shell->frame();

    // The engine says so, not the script.
    CHECK(frame.interactive);
    CHECK_FALSE(fx.shell->faulted());
    CHECK(fx.shell->state() == BootState::Configuring);
    CHECK(painter.frames_painted() == 1);

    // It has written nothing yet.
    CHECK(fs::is_empty(fx.config_dir));
}

TEST_CASE("the first frame carries every button and field",
          "[first-run][bootstrap]") {
    Fixture fx("affordances", /*permissive_validator=*/false);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    const ShellFrame& frame = fx.shell->frame();

    // A field and a button for each folder, the choice to play without FAF, Continue, Quit, and
    // help.
    require_widget(frame, "field.fa");
    require_widget(frame, "field.faf");
    require_widget(frame, "button.browse.fa");
    require_widget(frame, "button.browse.faf");
    require_widget(frame, "choice.retail");
    require_widget(frame, "choice.faf");
    require_widget(frame, "choice.fullscreen");
    require_widget(frame, "button.apply");
    require_widget(frame, "button.quit");
    CHECK(frame.of_kind(WidgetKind::Help).size() >= 3);
    CHECK(frame.of_kind(WidgetKind::Status).size() == 1);

    // There, but not to be clicked, so that one sees what it is all for.
    CHECK_FALSE(require_widget(frame, "button.apply")->enabled);

    // By its code, because the words may change.
    const ShellWidget* fa = require_widget(frame, "field.fa");
    CHECK(fa->code == "fa_path_unset");
    CHECK(fa->severity == cfg::Severity::Error);
}

TEST_CASE("every user-visible string comes from the string table",
          "[first-run][bootstrap]") {
    // Every text comes from the string table: each widget says under which name.
    Fixture fx("strings");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    int checked = 0;
    for (const auto& w : fx.shell->frame().widgets) {
        if (w.text.empty()) continue;
        if (w.id == "status.summary") continue;  // host prose; see below
        INFO("widget " << w.id << " text '" << w.text << "'");
        CHECK_FALSE(w.text_key.empty());
        // One that is not in the table would be [[name]].
        CHECK(w.text.substr(0, 2) != "[[");
        ++checked;
    }
    CHECK(checked >= 8);
    CHECK(fx.shell->frame().language == "en");
}

// -- The keyboard --

TEST_CASE("keyboard traversal, visible focus and Escape",
          "[first-run][bootstrap]") {
    Fixture fx("keyboard");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    const auto ring = fx.shell->frame().focus_ring();
    REQUIRE(ring.size() >= 6);
    CHECK(fx.shell->frame().focus_id == "field.fa");

    // Exactly one has the focus, and the frame names it.
    const auto focused_count = [&fx] {
        int n = 0;
        for (const auto& w : fx.shell->frame().widgets) n += w.focused ? 1 : 0;
        return n;
    };
    CHECK(focused_count() == 1);

    REQUIRE(fx.shell->key(ShellKey::Tab));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->frame().focus_id == ring[1]);
    CHECK(focused_count() == 1);

    REQUIRE(fx.shell->key(ShellKey::ShiftTab));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->frame().focus_id == ring[0]);

    // From the first back to the last.
    REQUIRE(fx.shell->key(ShellKey::ShiftTab));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->frame().focus_id == ring[ring.size() - 1]);

    // Esc ends it, for nobody has been in the game yet. The state says that nothing was applied.
    REQUIRE(fx.shell->key(ShellKey::Escape));
    CHECK_FALSE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->state() == BootState::Configuring);
    CHECK(fx.host->quit_requested());
    CHECK_FALSE(fx.host->back_requested());
}

TEST_CASE("whoever has asked for the screen goes back, and nothing is changed", "[first-run][bootstrap]") {
    for (const bool by_key : {true, false}) {
        INFO((by_key ? "Escape" : "Back"));
        Fixture fx("asked-for");
        fx.host->set_field("content.faPath", "/games/FA");
        fx.host->set_field("content.profile", "retail");
        SetupShell::Options options;
        options.asked_for = true;
        REQUIRE(fx.start(std::move(options)));
        REQUIRE(fx.shell->render_frame(0.016));
        const ShellFrame& frame = fx.shell->frame();
        CHECK(frame.find("button.quit") == nullptr);
        for (const char* id : {"heading.title", "label.intro", "label.hint"}) {
            INFO(id);
            CHECK(require_widget(frame, id)->text_key.ends_with(".again"));
        }
        // Not even what has been typed since.
        REQUIRE(fx.shell->text("x"));
        REQUIRE(fx.shell->render_frame(0.016));
        if (by_key) REQUIRE(fx.shell->key(ShellKey::Escape));
        else click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.back"));
        CHECK_FALSE(fx.shell->render_frame(0.016));
        CHECK(fx.host->back_requested());
        CHECK_FALSE(fx.host->quit_requested());
        CHECK(fx.shell->state() == BootState::Configuring);
        CHECK(fx.persistence.steps.empty());
    }
}

TEST_CASE("focus never rests on a widget that has just been disabled",
          "[first-run][bootstrap]") {
    // When Continue can no longer be clicked the focus must not stay on it.
    Fixture fx("focus-clamp");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.retail"));
    REQUIRE(fx.shell->render_frame(0.016));

    // It has the focus.
    while (fx.shell->frame().focus_id != "button.apply") {
        REQUIRE(fx.shell->key(ShellKey::Tab));
        REQUIRE(fx.shell->render_frame(0.016));
    }
    REQUIRE(require_widget(fx.shell->frame(), "button.apply")->enabled);

    // The path is cleared.
    for (int i = 0; i < 9; ++i) {
        fx.host->set_field("content.faPath", "");
    }
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK_FALSE(require_widget(fx.shell->frame(), "button.apply")->enabled);
    CHECK(fx.shell->frame().focus_id != "button.apply");
    CHECK(fx.shell->frame().interactive);
}

TEST_CASE("typing edits the focused field and reaches the host",
          "[first-run][bootstrap]") {
    Fixture fx("typing");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "/games/FA");

    // The value is the host's, and there is no other copy.
    CHECK(fx.host->config().content.fa_path.value == "/games/FA");

    // As from the settings file and not from the command line.
    CHECK(fx.host->config().content.fa_path.source ==
          cfg::ValueSource::ConfigFile);
    CHECK(fx.host->config().content.fa_path.origin == "content.faPath");

    REQUIRE(fx.shell->key(ShellKey::Backspace));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->config().content.fa_path.value == "/games/F");

    // A frame without typing does not check the folder again.
    const int before = fx.host->validator_calls();
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->validator_calls() == before);
}

TEST_CASE("several keys in one frame all count", "[first-run][bootstrap]") {
    // Many keys in one frame all count, each after the one before.
    Fixture fx("fast-typing");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->text("/games/F\xc3\xa4"));
    REQUIRE(fx.shell->key(ShellKey::Backspace));
    REQUIRE(fx.shell->key(ShellKey::Backspace));
    REQUIRE(fx.shell->text("G"));
    REQUIRE(fx.shell->text("H"));
    CHECK(fx.host->config().content.fa_path.value == "/games/GH");
    REQUIRE(fx.shell->key(ShellKey::Left));
    REQUIRE(fx.shell->key(ShellKey::Left));
    REQUIRE(fx.shell->key(ShellKey::Delete));
    CHECK(fx.host->config().content.fa_path.value == "/games/H");
}

TEST_CASE("a pasted path replaces the one that nobody typed", "[first-run][bootstrap]") {
    // The field can be filled in already, by the path in FAF's settings from another computer.
    Fixture fx("paste");
    REQUIRE(fx.start());
    fx.host->set_field("content.faPath", "C:/Games/FA");
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->paste("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "/games/FA");
    REQUIRE(fx.shell->text("2"));
    CHECK(fx.host->config().content.fa_path.value == "/games/FA2");
}

TEST_CASE("without a folder chooser a typed path still leads on", "[first-run][bootstrap]") {
    Fixture fx("no-chooser"); // no queued result: the chooser fails
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.browse.fa"));
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(require_widget(fx.shell->frame(), "status.summary")->code == "browse_failed");
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.fa"));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.retail"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(require_widget(fx.shell->frame(), "button.apply")->enabled);
}

TEST_CASE("each wrong folder is told in words of its own", "[first-run][bootstrap]") {
    // What is wrong with a folder is said in a sentence and not by a list of files.
    Fixture fx("wrong-folders", /*permissive_validator=*/true, no_candidates,
               [](content::RootKind kind, const fs::path& path) {
                   return content::validate_root(kind, path);
               });
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    // Made with osc_content, for the other test program (src/content/CMakeLists.txt).
    const auto fixtures =
        fs::path(OSC_TEST_TMP_DIR).parent_path() / "first-run-artifacts" / "fixtures";
    REQUIRE(fs::exists(fixtures / "first_game_root"));
    for (const char* wrong : {"nowhere", "fa_parent_dir", "fa_gamedata_as_root",
                              "fa_root_empty_gamedata", "fa_root_missing_system_files",
                              "first_game_root", "valid_faf_root"}) {
        INFO(wrong);
        REQUIRE(fx.shell->paste((fixtures / wrong).string()));
        REQUIRE(fx.shell->render_frame(0.016));
        const auto* status = require_widget(fx.shell->frame(), "status.summary");
        CHECK(status->severity == cfg::Severity::Error);
        CHECK(status->text_key == "diag." + status->code);
        CHECK_FALSE(require_widget(fx.shell->frame(), "button.apply")->enabled);
    }
}

TEST_CASE("a pointer click focuses a field and activates a button",
          "[first-run][bootstrap]") {
    Fixture fx("pointer");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.faf"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->frame().focus_id == "field.faf");

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.quit"));
    CHECK(fx.host->quit_requested());
}

// -- The folder dialog: chosen and cancelled --

TEST_CASE("choosing a valid FAF folder selects the FAF route",
          "[first-run][bootstrap]") {
    // Who chooses FAF's folder wants FAF.
    Fixture fx("faf-route-auto");
    fx.picker.queue({DirectoryPicker::Status::Chosen, "/games/FAF", {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.faf"));
    REQUIRE(fx.shell->render_frame(0.016));   // the outcome arrives here

    CHECK(fx.host->config().content.profile.value == cfg::ContentProfile::Faf);
    CHECK(require_widget(fx.shell->frame(), "choice.faf")->checked);
}

TEST_CASE("an unusable FAF folder selects no route at all",
          "[first-run][bootstrap]") {
    // But not with a folder that is not FAF's.
    Fixture fx("faf-route-unusable", /*permissive_validator=*/false);
    fx.picker.queue({DirectoryPicker::Status::Chosen, "/games/not-faf", {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.faf"));
    REQUIRE(fx.shell->render_frame(0.016));

    CHECK(fx.host->config().content.profile.value != cfg::ContentProfile::Faf);
}

TEST_CASE("browsing for FAF never overrides a route already chosen",
          "[first-run][bootstrap]") {
    // And not when playing without FAF has been chosen.
    Fixture fx("faf-route-explicit");
    fx.picker.queue({DirectoryPicker::Status::Chosen, "/games/FAF", {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "choice.retail"));
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.host->config().content.profile.value ==
            cfg::ContentProfile::RetailOnly);

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.faf"));
    REQUIRE(fx.shell->render_frame(0.016));

    CHECK(fx.host->config().content.profile.value ==
          cfg::ContentProfile::RetailOnly);
}

TEST_CASE("an open folder chooser does not make an invalid setup look ready",
          "[first-run][bootstrap]") {
    // While the dialog is open the line at the bottom says so, and still in the colour that
    // says that something is missing.
    Fixture fx("busy-status", /*permissive_validator=*/false);
    // Kept open. Otherwise it would answer before the frame is made.
    fx.picker.hold(4);
    fx.picker.queue({DirectoryPicker::Status::Chosen, "/games/FAF", {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    const ShellWidget* before = require_widget(fx.shell->frame(), "status.summary");
    REQUIRE(before->severity == cfg::Severity::Error);

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.faf"));
    REQUIRE(fx.shell->dialog_open());
    // The frame while it is open.
    REQUIRE(fx.shell->render_frame(0.016));

    const ShellWidget* busy = require_widget(fx.shell->frame(), "status.summary");
    INFO("status while the chooser is open: '" << busy->text << "'");
    // The words,
    CHECK(busy->text_key == "status.busy");
    // and the colour.
    CHECK(busy->severity == cfg::Severity::Error);
}

TEST_CASE("Browse choose and cancel both work through the injected picker",
          "[first-run][bootstrap]") {
    // By a dialog of our own, because none can be opened in a test.
    Fixture fx("browse");
    fx.picker.queue({DirectoryPicker::Status::Chosen, "/games/FA", {}});
    fx.picker.queue({DirectoryPicker::Status::Cancelled, {}, {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.fa"));
    CHECK(fx.picker.open_count() == 1);
    CHECK(fx.picker.last_title() == "Select the Forged Alliance folder");
    CHECK(fx.shell->dialog_open());

    // The answer comes with the next frame, once.
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK_FALSE(fx.shell->dialog_open());
    CHECK(fx.host->config().content.fa_path.value == "/games/FA");
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value == "/games/FA");

    // Cancelled: the field stays as it was, and that is no error.
    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.fa"));
    CHECK(fx.picker.open_count() == 2);
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->config().content.fa_path.value == "/games/FA");
    CHECK_FALSE(fx.shell->faulted());

    // And it can be opened again.
    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.fa"));
    CHECK(fx.picker.open_count() == 3);
}

TEST_CASE("Browse starts where the field already points",
          "[first-run][bootstrap]") {
    Fixture fx("browse-start");
    fx.picker.queue({DirectoryPicker::Status::Cancelled, {}, {}});
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.fa"));
    CHECK(fx.picker.last_start() == fs::path("/games/FA"));
}

TEST_CASE("a host that cannot present a dialog is reported, not fatal",
          "[first-run][bootstrap]") {
    Fixture fx("browse-fail");
    // A dialog that cannot be opened is an error and does not hang.
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell,
                 require_widget(fx.shell->frame(), "button.browse.faf"));
    REQUIRE(fx.shell->render_frame(0.016));

    CHECK_FALSE(fx.shell->faulted());
    const ShellWidget* status =
        require_widget(fx.shell->frame(), "status.summary");
    CHECK(status->code == "browse_failed");
    CHECK(status->severity == cfg::Severity::Error);
}

TEST_CASE("where there is no folder chooser, Browse says so and the folder is typed",
          "[first-run][bootstrap]") {
    osc::platform::NoPicker none;
    CHECK(none.poll().status == DirectoryPicker::Status::Idle);
    REQUIRE(none.open("Select a folder", {}));
    CHECK_FALSE(none.open("again", {}));
    CHECK(none.poll().status == DirectoryPicker::Status::Failed);
    CHECK(none.poll().status == DirectoryPicker::Status::Idle);

    Fixture fx("no-picker", true, no_candidates, nullptr, &none);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    for (int time = 0; time < 2; time++) {
        click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.browse.fa"));
        REQUIRE(fx.shell->render_frame(0.016));
        const ShellWidget* status = require_widget(fx.shell->frame(), "status.summary");
        CHECK(status->code == "browse_failed");
        CHECK(status->text.find("Type the folder") != std::string::npos);
    }

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.fa"));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->config().content.fa_path.value == "/games/FA");
    CHECK(require_widget(fx.shell->frame(), "status.summary")->code != "browse_failed");
    CHECK_FALSE(fx.shell->faulted());
}

// -- Without FAF, and what is saved --

TEST_CASE("the retail-only route never depends on FAF",
          "[first-run][bootstrap]") {
    Fixture fx("retail-only");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));

    // It has to be chosen.
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.retail"));
    REQUIRE(fx.shell->render_frame(0.016));

    CHECK(fx.host->config().content.profile.value ==
          cfg::ContentProfile::RetailOnly);
    CHECK(require_widget(fx.shell->frame(), "choice.retail")->checked);
    CHECK(require_widget(fx.shell->frame(), "button.apply")->enabled);

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));

    CHECK(fx.shell->state() == BootState::Validated);
    // Only config.json, because there is no FAF.
    CHECK(fx.persistence.steps == std::vector<std::string>{"config.json"});
    CHECK(fx.persistence.config_path == fx.config_dir / "config.json");
    CHECK(fx.persistence.fa_at_save == "/games/FA");

    CHECK_FALSE(fx.shell->render_frame(0.016));
}

TEST_CASE("whoever goes from FAF to the original finds FAF's folder again", "[first-run][bootstrap]") {
    for (const bool good : {true, false}) {
        INFO((good ? "a good folder" : "a folder that is not FAF's"));
        Fixture fx("from-faf", true, no_candidates, [good](content::RootKind kind, const fs::path& path) {
            auto v = usable_root(kind, path);
            if (kind == content::RootKind::FafData) v.usable = good && v.usable;
            return v;
        });
        fx.host->set_field("content.faPath", "/games/FA");
        fx.host->set_field("content.fafPath", "/games/FAF");
        fx.host->set_field("content.profile", "faf");
        fx.host->choose_retail_only();
        CHECK(fx.host->config().content.profile.value == cfg::ContentProfile::RetailOnly);
        CHECK(fx.host->config().content.faf_path.value == (good ? "/games/FAF" : ""));
        CHECK(fx.host->report().ok());
    }
}

TEST_CASE("full screen is saved when somebody ticks it, and only then", "[first-run][bootstrap]") {
    const auto name = [](cfg::WindowMode mode) { return cfg::fills_screen(mode) ? "full screen" : "a window"; };
    for (const cfg::WindowMode first : {cfg::WindowMode::Windowed, cfg::WindowMode::Fullscreen}) {
        for (const int clicks : {0, 1, 2}) {
            INFO("from " << name(first) << ", " << clicks << " clicks");
            Fixture fx("full-screen");
            // As the program has it, whichever of the two that is one day.
            auto as_it_was = cfg::compiled_defaults();
            as_it_was.display.mode.value = first;
            HostServices services;
            services.paths = fx.paths.get();
            services.picker = &fx.picker;
            services.persist_config = [](const fs::path& path, const cfg::HostConfig& config) {
                return PersistOutcome{cfg::save(path, config, {}) == cfg::SaveStatus::Ok, "", ""};
            };
            services.discover = no_candidates;
            services.validate_root = usable_root;
            services.validate_pair = no_pair_problems;
            fx.host = std::make_unique<DefaultBootstrapHost>(std::move(services), as_it_was, cfg::ValidationReport{});
            fx.host->set_field("content.faPath", "/games/FA");
            fx.host->set_field("content.profile", "retail");
            REQUIRE(fx.start());
            REQUIRE(fx.shell->render_frame(0.016));

            bool full = cfg::fills_screen(first);
            CHECK(require_widget(fx.shell->frame(), "choice.fullscreen")->checked == full);
            for (int i = 0; i < clicks; ++i) {
                click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.fullscreen"));
                REQUIRE(fx.shell->render_frame(0.016));
                full = !full;
                CHECK(require_widget(fx.shell->frame(), "choice.fullscreen")->checked == full);
            }
            click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));
            REQUIRE(fx.shell->state() == BootState::Validated);

            const fs::path file = fx.config_dir / "config.json";
            std::ifstream in(file);
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            const bool chosen = clicks % 2 == 1; // ticked and cleared again is no choice
            CHECK((text.find("\"mode\"") != std::string::npos) == chosen);
            const auto read = cfg::load(file);
            REQUIRE(read.status == cfg::LoadStatus::Loaded);
            CHECK(read.config.display.mode.is_explicit() == chosen);
            if (chosen) CHECK(cfg::fills_screen(read.config.display.mode.value) == full);
        }
    }
}

TEST_CASE("whoever comes back to the setup screen can choose the detail of the ground", "[first-run][bootstrap]") {
    // Each click is the next step, and after the last comes the first. We begin with the last.
    osc::f32 before = 0;
    for (const int clicks : {1, 2, 0, 3}) {
        INFO(clicks << " clicks");
        Fixture fx("ground-detail");
        HostServices services;
        services.paths = fx.paths.get();
        services.picker = &fx.picker;
        services.persist_config = [](const fs::path& path, const cfg::HostConfig& config) {
            return PersistOutcome{cfg::save(path, config, {}) == cfg::SaveStatus::Ok, "", ""};
        };
        services.discover = no_candidates;
        services.validate_root = usable_root;
        services.validate_pair = no_pair_problems;
        fx.host = std::make_unique<DefaultBootstrapHost>(std::move(services), cfg::compiled_defaults(),
                                                         cfg::ValidationReport{});
        fx.host->set_field("content.faPath", "/games/FA");
        fx.host->set_field("content.profile", "retail");
        SetupShell::Options again;
        again.asked_for = true;
        REQUIRE(fx.start(std::move(again)));
        REQUIRE(fx.shell->render_frame(0.016));
        for (int i = 0; i < clicks; ++i) {
            click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.ground"));
            REQUIRE(fx.shell->render_frame(0.016));
        }
        const std::string shown = require_widget(fx.shell->frame(), "button.ground")->text;
        click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));
        REQUIRE(fx.shell->state() == BootState::Validated);
        const auto read = cfg::load(fx.config_dir / "config.json");
        REQUIRE(read.status == cfg::LoadStatus::Loaded);
        const auto& detail = read.config.display.ground_detail;
        CHECK(detail.is_explicit() == (clicks % 3 != 0)); // once round is no choice
        CHECK(shown.find(cfg::ground_detail_name(detail.value)) != std::string::npos);

        // From low over normal to high the ground is drawn nearer to its heights.
        const osc::f32 scale = osc::ground_error_scale(read.config);
        if (clicks == 2 || clicks == 0) CHECK(scale < before);
        before = scale;
    }
}

TEST_CASE("Show the log opens its folder, or says where that is", "[first-run][bootstrap]") {
    for (const bool opens : {true, false}) {
        INFO((opens ? "with a file manager" : "without one"));
        Fixture fx("show-log");
        std::vector<fs::path> shown;
        HostServices services;
        services.paths = fx.paths.get();
        services.picker = &fx.picker;
        services.discover = no_candidates;
        services.show_in_folder = [&](const fs::path& file) {
            shown.push_back(file);
            return opens;
        };
        fx.host = std::make_unique<DefaultBootstrapHost>(std::move(services), cfg::compiled_defaults(),
                                                         cfg::ValidationReport{});
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        const std::string folder = fx.paths->user_log_dir().string();
        CHECK(require_widget(fx.shell->frame(), "label.log")->text.find(folder) == std::string::npos);
        click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.log"));
        REQUIRE(fx.shell->render_frame(0.016));
        CHECK(shown == std::vector<fs::path>{fx.paths->user_log_dir() / "opensupcom.log"});
        CHECK((require_widget(fx.shell->frame(), "label.log")->text.find(folder) != std::string::npos) == !opens);
    }
}

TEST_CASE("a detailed log is for the game that begins now, and is saved nowhere", "[first-run][bootstrap]") {
    for (const int clicks : {0, 1, 2}) {
        INFO(clicks << " clicks");
        Fixture fx("detailed-log");
        HostServices services;
        services.paths = fx.paths.get();
        services.picker = &fx.picker;
        services.persist_config = [](const fs::path& path, const cfg::HostConfig& config) {
            return PersistOutcome{cfg::save(path, config, {}) == cfg::SaveStatus::Ok, "", ""};
        };
        services.discover = no_candidates;
        services.validate_root = usable_root;
        services.validate_pair = no_pair_problems;
        fx.host = std::make_unique<DefaultBootstrapHost>(std::move(services), cfg::compiled_defaults(),
                                                         cfg::ValidationReport{});
        fx.host->set_field("content.faPath", "/games/FA");
        fx.host->set_field("content.profile", "retail");
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        CHECK_FALSE(require_widget(fx.shell->frame(), "choice.log")->checked);
        for (int i = 0; i < clicks; ++i) {
            click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.log"));
            REQUIRE(fx.shell->render_frame(0.016));
        }
        CHECK(require_widget(fx.shell->frame(), "choice.log")->checked == (clicks == 1));
        click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));
        REQUIRE(fx.shell->state() == BootState::Validated);
        CHECK(fx.host->detailed_log() == (clicks == 1));
        const auto read = cfg::load(fx.config_dir / "config.json");
        REQUIRE(read.status == cfg::LoadStatus::Loaded);
        CHECK_FALSE(read.config.log.level.is_explicit());
        CHECK(read.config.log.level.value == cfg::compiled_defaults().log.level.value);
    }
}

TEST_CASE("the game begins in full screen for a player, and never for a picture or a test", "[first-run]") {
    const auto starts = [](cfg::WindowMode mode, std::vector<const char*> args) {
        args.insert(args.begin(), "opensupcom");
        auto config = cfg::compiled_defaults();
        config.display.mode.value = mode;
        return osc::starts_in_full_screen(osc::cli::CommandLine(static_cast<int>(args.size()), args.data()), config);
    };
    CHECK_FALSE(starts(cfg::WindowMode::Windowed, {}));
    for (const auto mode : {cfg::WindowMode::Fullscreen, cfg::WindowMode::Borderless}) {
        CHECK(starts(mode, {}));
        CHECK(starts(mode, {"--setup"}));
        CHECK_FALSE(starts(mode, {"--capture-frames", "1"}));
        CHECK_FALSE(starts(mode, {"--capture-frames", "1", "--show-window"}));
        CHECK_FALSE(starts(mode, {"--start-test"}));
        CHECK_FALSE(starts(mode, {"--first-run-back"}));
    }
}

TEST_CASE("the next start comes when this run is over, and only if it was asked for", "[first-run]") {
    std::vector<std::vector<std::string>> started;
    const auto start = [&](const std::vector<std::string>& options) {
        started.push_back(options);
        return true;
    };
    { osc::NextStart next{.start = start}; }
    { osc::NextStart next{.options = {{"--setup"}}}; } // a run that nobody watches starts nothing
    CHECK(started.empty());
    {
        osc::NextStart next{.start = start};
        next.options = {"--setup", "--lan"};
        CHECK(started.empty());
    }
    CHECK(started == std::vector<std::vector<std::string>>{{"--setup", "--lan"}});
}

TEST_CASE("the line below the two games is about the one that is chosen", "[first-run][bootstrap]") {
    Fixture fx("choice-help");
    REQUIRE(fx.start());
    const auto help = [&] {
        REQUIRE(fx.shell->render_frame(0.016));
        return require_widget(fx.shell->frame(), "help.choice")->text_key;
    };
    CHECK(help() == "choice.retail.help");
    fx.host->set_field("content.profile", "faf");
    CHECK(help() == "choice.faf.help");
    // Or about the one that the keyboard is at.
    while (fx.shell->frame().focus_id != "choice.retail") {
        REQUIRE(fx.shell->key(ShellKey::Tab));
        REQUIRE(fx.shell->render_frame(0.016));
    }
    CHECK(help() == "choice.retail.help");
}

TEST_CASE("the FAF route persists in order: config.json, then fa_path.lua",
          "[first-run][bootstrap]") {
    Fixture fx("faf-route");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "field.faf"));
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->frame().focus_id == "field.faf");
    REQUIRE(fx.shell->text("/games/FAF"));
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.faf"));
    REQUIRE(fx.shell->render_frame(0.016));

    REQUIRE(require_widget(fx.shell->frame(), "button.apply")->enabled);
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));

    CHECK(fx.shell->state() == BootState::Validated);
    // First config.json, which counts, and then FAF's file.
    CHECK(fx.persistence.steps ==
          std::vector<std::string>{"config.json", "fa_path.lua"});
    CHECK(fx.persistence.faf_root == fs::path("/games/FAF"));
    CHECK(fx.persistence.fa_recorded == fs::path("/games/FA"));
}

TEST_CASE("a failed save keeps the user on the repair surface",
          "[first-run][bootstrap]") {
    Fixture fx("save-fails");
    fx.persistence.config_fails = true;
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE(fx.shell->text("/games/FA"));
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "choice.retail"));
    REQUIRE(fx.shell->render_frame(0.016));
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "button.apply"));

    CHECK(fx.shell->state() == BootState::Configuring);
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(require_widget(fx.shell->frame(), "status.summary")->code ==
          "config_write_failed");
}

TEST_CASE("the default persistence refuses rather than claiming success",
          "[first-run][bootstrap]") {
    // When nothing can be saved the screen says so.
    const fs::path dir = fresh_dir("default-persist");
    const auto outcome = bs::persist_config_not_implemented(
        dir / "config.json", cfg::compiled_defaults());
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.code == "persist_not_implemented");
    CHECK_FALSE(fs::exists(dir / "config.json"));
}

// -- FAF's fa_path.lua --

TEST_CASE("fa_path.lua is written atomically and escapes awkward paths",
          "[first-run][bootstrap]") {
    // init_faf.lua runs this file, and it sets fa_path anew, so the choice has to be written
    // there.
    const fs::path faf_root = fresh_dir("fa-path-record");

    const auto outcome = bs::record_fa_path_file(
        faf_root, "/Users/someone/Bob's Games/Forged Alliance");
    INFO(outcome.message);
    REQUIRE(outcome.ok);

    const fs::path written = faf_root / "fa_path.lua";
    REQUIRE(fs::exists(written));
    std::ifstream in(written);
    const std::string body((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    CHECK(body.find("fa_path = '/Users/someone/Bob\\'s Games/Forged Alliance'") !=
          std::string::npos);

    // No other file is left. It is written in the same folder and then renamed.
    CHECK_FALSE(fs::exists(faf_root / "fa_path.lua.osc-tmp"));

    // Only the paths, and not the versions, which the engine sets.
    CHECK(body.find("GameVersion") == std::string::npos);
    CHECK(body.find("ClientVersion") == std::string::npos);

    // Only if there is one.
    CHECK(body.find("custom_vault_path") == std::string::npos);
    const auto with_vault = bs::render_fa_path_lua("/games/FA", "/games/vault");
    CHECK(with_vault.find("custom_vault_path = '/games/vault'") !=
          std::string::npos);

    // With forward slashes.
    CHECK(bs::lua_quote_path(fs::path("C:/Games/FA")) == "C:/Games/FA");
}

TEST_CASE("fa_path.lua merge keeps every unowned line byte-identical",
          "[first-run][bootstrap]") {
    // FAF's client writes this file, too, with more in it than ours, and init_faf.lua reads all
    // of that. Only our own lines may change. The example has invented paths, comments, empty
    // lines, a name nobody knows and one that contains ours.
    const fs::path fixture_path =
        fs::path(OSC_TEST_SOURCE_DIR) / "data" / "fa_path_client_fixture.lua";
    std::ifstream fixture_in(fixture_path);
    REQUIRE(fixture_in.is_open());
    const std::string fixture((std::istreambuf_iterator<char>(fixture_in)),
                              std::istreambuf_iterator<char>());
    REQUIRE(fixture.find("GameVersion = \"3750\"") != std::string::npos);
    REQUIRE(fixture.find("FutureFeature") != std::string::npos);

    const fs::path faf_root = fresh_dir("fa-path-merge");
    fs::copy_file(fixture_path, faf_root / "fa_path.lua");

    const auto outcome = bs::record_fa_path_file(
        faf_root, "/games/Forge", "/games/vault");
    INFO(outcome.message);
    REQUIRE(outcome.ok);

    std::ifstream in(faf_root / "fa_path.lua");
    const std::string body((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());

    // Byte for byte.
    const std::string expected =
        "-- An invented example of the fa_path.lua that the FAF client writes: its keys, with\n"
        "-- made-up folders and values, and some lines it does not write. For the tests.\n"
        "\n"
        "fa_path = '/games/Forge'\n"
        "custom_vault_path = '/games/vault'\n"
        "\n"
        "GameType = \"faf\"\n"
        "GameVersion = \"3750\"\n"
        "ClientVersion = \"2023.1.2\"\n"
        "ForceAffinity = \"7\"\n"
        "FutureFeature = \"a value with \\\"nested\\\" quotes\"\n"
        "custom_vault_path_bak = \"E:/backup vault\"\n"
        "TrailingSpaces = \"x\"    \n";
    CHECK(body == expected);

    // And every value of the client once, counted apart.
    const std::vector<std::string> unowned_values = {
        "\"faf\"", "\"3750\"", "\"2023.1.2\"", "\"7\"",
        "\"a value with \\\"nested\\\" quotes\"", "\"E:/backup vault\"",
        "\"x\"    ",
    };
    for (const auto& v : unowned_values) {
        std::size_t count = 0;
        for (std::size_t at = body.find(v); at != std::string::npos;
             at = body.find(v, at + 1)) {
            ++count;
        }
        CHECK(count == 1);
    }
    CHECK(body.find("custom_vault_path_bak") != std::string::npos);
}

TEST_CASE("fa_path.lua merge handles empty, newline-less and stale files",
          "[first-run][bootstrap]") {
    // (a) An empty file: only our lines, without a comment.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-empty");
        std::ofstream empty(faf_root / "fa_path.lua", std::ios::binary);
        empty.close();
        const auto outcome = bs::record_fa_path_file(faf_root, "/games/FA");
        REQUIRE(outcome.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body == "fa_path = '/games/FA'\n");
    }
    // (b) No end of line at the end: ours begins a new one.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-nonl");
        {
            std::ofstream out(faf_root / "fa_path.lua", std::ios::binary);
            out << "GameType = \"faf\"\nClientVersion = \"2023.1.2\"";
        }
        const auto outcome = bs::record_fa_path_file(
            faf_root, "/games/FA", "/games/vault");
        REQUIRE(outcome.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body == "GameType = \"faf\"\nClientVersion = \"2023.1.2\"\n"
                      "fa_path = '/games/FA'\n"
                      "custom_vault_path = '/games/vault'\n");
    }
    // (c) Our own file from before: the line is replaced where it is.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-ours");
        const auto first = bs::record_fa_path_file(faf_root, "/games/Old");
        REQUIRE(first.ok);
        const auto second = bs::record_fa_path_file(
            faf_root, "/games/New", "/games/vault");
        REQUIRE(second.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body.find("fa_path = '/games/New'") != std::string::npos);
        CHECK(body.find("fa_path = '/games/Old'") == std::string::npos);
        CHECK(body.find("-- Written by OpenSupcom.") != std::string::npos);
        CHECK(body.find("custom_vault_path = '/games/vault'") !=
              std::string::npos);
    }
    // (d) Two lines with fa_path: both are replaced, because the last one would count.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-dup");
        {
            std::ofstream out(faf_root / "fa_path.lua", std::ios::binary);
            out << "fa_path = \"/games/First\"\n"
                   "fa_path = \"/games/Second\"\n"
                   "GameType = \"faf\"\n";
        }
        const auto outcome =
            bs::record_fa_path_file(faf_root, "/games/Final");
        REQUIRE(outcome.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body == "fa_path = '/games/Final'\n"
                      "fa_path = '/games/Final'\n"
                      "GameType = \"faf\"\n");
    }
    // (e) Without a vault of ours the client's stays.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-vault-keep");
        {
            std::ofstream out(faf_root / "fa_path.lua", std::ios::binary);
            out << "GameType = \"faf\"\n"
                   "custom_vault_path = \"/games/StaleVault\"\n";
        }
        const auto outcome = bs::record_fa_path_file(faf_root, "/games/FA");
        REQUIRE(outcome.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body == "GameType = \"faf\"\n"
                      "custom_vault_path = \"/games/StaleVault\"\n"
                      "fa_path = '/games/FA'\n");
    }
    // (f) With one it is replaced.
    {
        const fs::path faf_root = fresh_dir("fa-path-merge-vault-replace");
        {
            std::ofstream out(faf_root / "fa_path.lua", std::ios::binary);
            out << "custom_vault_path = \"/client/vault\"\n"
                   "GameType = \"faf\"\n";
        }
        const auto outcome = bs::record_fa_path_file(
            faf_root, "/games/FA", "/games/vault");
        REQUIRE(outcome.ok);
        std::ifstream in(faf_root / "fa_path.lua");
        const std::string body((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
        CHECK(body == "custom_vault_path = '/games/vault'\n"
                      "GameType = \"faf\"\n"
                      "fa_path = '/games/FA'\n");
    }
}

TEST_CASE("an unreadable existing fa_path.lua is a diagnosis, not a clobber",
          "[first-run][bootstrap]") {
    // A file that cannot be read is not replaced, though it could be.
    const fs::path faf_root = fresh_dir("fa-path-unreadable");
    const fs::path lua = faf_root / "fa_path.lua";
    {
        std::ofstream out(lua, std::ios::binary);
        out << "GameType = \"faf\"\n";
    }
    std::error_code ec;
    fs::permissions(lua, fs::perms::none, fs::perm_options::replace, ec);
    REQUIRE(!ec);
    if (std::ifstream(lua)) {
        fs::permissions(lua, fs::perms::all, fs::perm_options::replace, ec);
        SKIP("host does not enforce permission bits (Windows, or running as root)");
    }

    const auto outcome = bs::record_fa_path_file(faf_root, "/games/FA");
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.code == "fa_path_unreadable");

    fs::permissions(lua, fs::perms::all, fs::perm_options::replace, ec);
    std::ifstream in(lua);
    const std::string body((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    CHECK(body == "GameType = \"faf\"\n");
}

TEST_CASE("an unwritable FAF root is a diagnosis, not an exception",
          "[first-run][bootstrap]") {
    const auto outcome =
        bs::record_fa_path_file("/definitely/not/a/directory", "/games/FA");
    CHECK_FALSE(outcome.ok);
    CHECK(outcome.code == "faf_root_not_a_directory");
}

// -- An error in the script --

TEST_CASE("a Lua raise faults the shell instead of being logged and ignored",
          "[first-run][bootstrap]") {
    // It ends the screen and is not passed over.
    Fixture fx("lua-raise");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    REQUIRE_FALSE(fx.shell->faulted());

    // The function is broken from outside.
    lua_State* L = fx.shell->lua();
    REQUIRE(L != nullptr);
    const char* code = "Setup.Frame = function(dt) error('deliberate raise') end";
    REQUIRE(luaL_loadbuffer(L, code, std::strlen(code), "=gate") == 0);
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);

    CHECK_FALSE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->faulted());
    CHECK(fx.shell->last_error().find("deliberate raise") != std::string::npos);
    // And it stays ended.
    CHECK_FALSE(fx.shell->render_frame(0.016));
    CHECK_FALSE(fx.shell->key(ShellKey::Tab));
}

TEST_CASE("a package that never submits a frame is a fault, not a blank screen",
          "[first-run][bootstrap]") {
    Fixture fx("no-submit");
    REQUIRE(fx.start());
    lua_State* L = fx.shell->lua();
    const char* code = "Setup.Frame = function(dt) end";
    REQUIRE(luaL_loadbuffer(L, code, std::strlen(code), "=gate") == 0);
    REQUIRE(lua_pcall(L, 0, 0, 0) == 0);

    CHECK_FALSE(fx.shell->render_frame(0.016));
    CHECK(fx.shell->faulted());
    CHECK(fx.shell->last_error().find("SubmitFrame") != std::string::npos);
}

TEST_CASE("a bundle whose Lua raises at load is reported, and no shell exists",
          "[first-run][bootstrap]") {
    const fs::path root = fresh_dir("bad-lua");
    fs::create_directories(root / "bootstrap" / "lua");
    fs::create_directories(root / "bootstrap" / "assets");
    {
        std::ofstream m(root / "bootstrap" / "bootstrap.manifest");
        m << "version 1\nlua lua/broken.lua\nfont body assets/f.oscfont\n";
        std::ofstream l(root / "bootstrap" / "lua" / "broken.lua");
        l << "error('broken bundle')\n";
        std::ofstream f(root / "bootstrap" / "assets" / "f.oscfont");
        f << "oscfont 1\ncell 5 7\n";
    }

    Fixture fx("bad-lua-host");
    auto resources = bs::load_bootstrap_resources(root);
    INFO(resources.error);
    REQUIRE(resources.ok);

    std::string error;
    auto shell = SetupShell::create(*fx.host, std::move(resources), {}, error);
    CHECK(shell == nullptr);
    CHECK(error.find("broken bundle") != std::string::npos);
}

// -- What it leaves alone --

TEST_CASE("the shell installs no Moho UI bindings and creates no root frame",
          "[first-run][bootstrap]") {
    // It must not make the interface's root frame, or the menu's own would not come.
    Fixture fx("no-moho");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    lua_State* L = fx.shell->lua();
    REQUIRE(L != nullptr);

    lua_pushstring(L, "__osc_root_frame");
    lua_rawget(L, LUA_REGISTRYINDEX);
    CHECK(lua_isnil(L, -1));
    lua_pop(L, 1);

    // None of the engine's objects are in its registry.
    for (const char* key : {"osc_vfs", "osc_blueprint_store", "osc_sim_state",
                            "osc_is_ui_state"}) {
        lua_pushstring(L, key);
        lua_rawget(L, LUA_REGISTRYINDEX);
        INFO("registry key " << key);
        CHECK(lua_isnil(L, -1));
        lua_pop(L, 1);
    }

    // And none of the game's functions.
    for (const char* global : {"moho", "import", "UIFile", "GetFrame",
                               "CreateSimSound", "LOG"}) {
        lua_getglobal(L, global);
        INFO("global " << global);
        CHECK(lua_isnil(L, -1));
        lua_pop(L, 1);
    }

    // Nor can it load a file: no dofile, no io, no os.
    for (const char* global : {"dofile", "loadfile", "loadstring", "io", "os",
                               "debug", "require"}) {
        lua_getglobal(L, global);
        INFO("global " << global);
        CHECK(lua_isnil(L, -1));
        lua_pop(L, 1);
    }

    // Text, tables and numbers are there.
    for (const char* global : {"string", "table", "math", "assert", "error"}) {
        lua_getglobal(L, global);
        INFO("global " << global);
        CHECK_FALSE(lua_isnil(L, -1));
        lua_pop(L, 1);
    }

    lua_getglobal(L, "Bootstrap");
    CHECK(lua_istable(L, -1));
    lua_pop(L, 1);
}

TEST_CASE("teardown happens in the documented order, VM last",
          "[first-run][bootstrap]") {
    // The parts are taken down in one order.
    std::vector<std::string> log;
    {
        Fixture fx("teardown");
        SetupShell::Options options;
        options.audio = std::make_unique<RecordingAudio>(&log);
        options.on_teardown_step = [&log](const char* step) {
            log.push_back(step);
        };
        auto resources = bs::load_bootstrap_resources(fx.paths->resource_dir());
        std::string error;
        auto shell = SetupShell::create(*fx.host, std::move(resources),
                                        std::move(options), error);
        INFO(error);
        REQUIRE(shell != nullptr);
        REQUIRE(shell->render_frame(0.016));
    }

    // The music begins with the first frame, so that there is something to stop.
    REQUIRE(log.size() == 7);
    CHECK(log.front() == std::string("music:") + bs::kMusicAmbient);

    const std::vector<std::string> teardown(log.begin() + 1, log.end());
    CHECK(teardown == std::vector<std::string>{
                          "audio.stop_all",
                          bs::kTeardownAudioStopped,
                          bs::kTeardownPainterDetached,
                          bs::kTeardownBindingsDetached,
                          bs::kTeardownFrameReleased,
                          bs::kTeardownVmClosed,
                      });
}

TEST_CASE("a repeated configure -> game -> configure cycle finds no stale state",
          "[first-run][bootstrap]") {
    // Again and again, and each time as if it were the first.
    Fixture fx("cycle");

    ShellFrame first;
    for (int cycle = 0; cycle < 3; ++cycle) {
        bs::NullPainter painter;
        SetupShell::Options options;
        options.painter = &painter;
        auto resources = bs::load_bootstrap_resources(fx.paths->resource_dir());
        std::string error;
        auto shell = SetupShell::create(*fx.host, std::move(resources),
                                        std::move(options), error);
        INFO(error);
        REQUIRE(shell != nullptr);
        REQUIRE(shell->render_frame(0.016));
        REQUIRE(shell->frame().interactive);

        // It was drawn, with a real font.
        CHECK(painter.frames_painted() == 1);
        CHECK(painter.last_widgets().size() == shell->frame().widgets.size());
        CHECK(painter.font_bytes() > 1000);

        if (cycle == 0) {
            first = shell->frame();
        } else {
            // The same widgets each time.
            REQUIRE(shell->frame().widgets.size() == first.widgets.size());
            for (size_t i = 0; i < first.widgets.size(); ++i) {
                CHECK(shell->frame().widgets[i].id == first.widgets[i].id);
                CHECK(shell->frame().widgets[i].text == first.widgets[i].text);
            }
            CHECK(shell->frame().focus_id == first.focus_id);
        }
    }
}

TEST_CASE("two shells can be alive at once without sharing a host",
          "[first-run][bootstrap]") {
    // Two at once do not share anything.
    Fixture a("two-a");
    Fixture b("two-b");
    REQUIRE(a.start());
    REQUIRE(b.start());
    REQUIRE(a.shell->render_frame(0.016));
    REQUIRE(b.shell->render_frame(0.016));

    REQUIRE(a.shell->text("/games/A"));
    REQUIRE(a.shell->render_frame(0.016));
    REQUIRE(b.shell->render_frame(0.016));

    CHECK(a.host->config().content.fa_path.value == "/games/A");
    CHECK(b.host->config().content.fa_path.value.empty());
    CHECK(require_widget(b.shell->frame(), "field.fa")->value.empty());
}

// -- What was found on the computer --
// It is on the screen, and so is what each folder was taken for. By the frame's values.

namespace {

// One of each kind, from two places.
std::vector<content::DiscoveryCandidate> two_candidates(content::RootKind k) {
    if (k == content::RootKind::ForgedAlliance) {
        return {candidate(k, "/library/steamapps/common/Supreme Commander "
                             "Forged Alliance",
                          "Steam library")};
    }
    return {candidate(k, "/Users/someone/Library/Application Support/FAForever",
                      "common install location")};
}

}  // namespace

TEST_CASE("what discovery found is on the screen, as pickable rows",
          "[first-run][bootstrap][discovery]") {
    Fixture fx("discovery-shown", true, two_candidates);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    const auto& frame = fx.shell->frame();

    // By the string table, too.
    CHECK(require_widget(frame, "label.discovery")->text_key ==
          "discovery.title");

    // The game first, because nothing goes on without it.
    const ShellWidget* fa_row = require_widget(frame, "candidate.1");
    CHECK(fa_row->kind == WidgetKind::Button);
    CHECK(fa_row->text ==
          "/library/steamapps/common/Supreme Commander Forged Alliance");
    // By the keyboard as well.
    CHECK(fa_row->focusable);
    CHECK(fa_row->enabled);

    // A path that is too long is cut in front, because its end is what tells.
    CHECK(fa_row->elide == "front");
    CHECK(fa_row->align == "left");

    // What it is, and where it was found.
    const ShellWidget* fa_note = require_widget(frame, "candidate.1.note");
    CHECK(fa_note->text == "Forged Alliance, in a Steam library");

    const ShellWidget* faf_row = require_widget(frame, "candidate.2");
    CHECK(faf_row->text ==
          "/Users/someone/Library/Application Support/FAForever");
    CHECK(require_widget(frame, "candidate.2.note")->text ==
          "FAF data, in the usual place");

    // And no line that there is nothing.
    CHECK(frame.find("label.discovery.empty") == nullptr);

    // In the order of reading.
    const auto ring = frame.focus_ring();
    REQUIRE(ring.size() >= 2);
    CHECK(ring[0] == "candidate.1");
    CHECK(ring[1] == "candidate.2");
}

TEST_CASE("a machine where nothing was found says so",
          "[first-run][bootstrap][discovery]") {
    // With nothing found the screen says so.
    Fixture fx("discovery-empty");
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    const auto& frame = fx.shell->frame();

    CHECK(require_widget(frame, "label.discovery.empty")->text_key ==
          "discovery.empty");
    CHECK(frame.find("candidate.1") == nullptr);
}

TEST_CASE("picking a found folder fills the field it belongs to",
          "[first-run][bootstrap][discovery]") {
    Fixture fx("discovery-pick", true, two_candidates);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));

    click_widget(*fx.shell, require_widget(fx.shell->frame(), "candidate.1"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->config().content.fa_path.value ==
          "/library/steamapps/common/Supreme Commander Forged Alliance");
    // Into the right field.
    CHECK(fx.host->config().content.faf_path.value.empty());

    // The host has it, and the field shows it.
    CHECK(require_widget(fx.shell->frame(), "field.fa")->value ==
          "/library/steamapps/common/Supreme Commander Forged Alliance");

    // A FAF folder from the list chooses FAF, as from the dialog.
    CHECK(fx.host->config().content.profile.value !=
          cfg::ContentProfile::Faf);
    click_widget(*fx.shell, require_widget(fx.shell->frame(), "candidate.2"));
    REQUIRE(fx.shell->render_frame(0.016));
    CHECK(fx.host->config().content.faf_path.value ==
          "/Users/someone/Library/Application Support/FAForever");
    CHECK(fx.host->config().content.profile.value == cfg::ContentProfile::Faf);
}

TEST_CASE("the list is capped at what the panel has room for",
          "[first-run][bootstrap][discovery]") {
    // Six were found and four fit: the first four.
    auto many = [](content::RootKind k) {
        std::vector<content::DiscoveryCandidate> out;
        for (int i = 1; i <= 6; ++i) {
            out.push_back(candidate(k, "/lib" + std::to_string(i) + "/fa",
                                    "Steam library"));
        }
        return out;
    };
    Fixture fx("discovery-cap", true, many);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    const auto& frame = fx.shell->frame();

    CHECK(require_widget(frame, "candidate.1")->text == "/lib1/fa");
    CHECK(require_widget(frame, "candidate.4")->text == "/lib4/fa");
    CHECK(frame.find("candidate.5") == nullptr);
}

TEST_CASE("a found folder that does not validate is offered AND labelled",
          "[first-run][bootstrap][discovery]") {
    // One that is not complete is shown, and looks different.
    auto broken = [](content::RootKind k) -> std::vector<
                                                 content::DiscoveryCandidate> {
        if (k != content::RootKind::ForgedAlliance) return {};
        return {candidate(k, "/half/an/install", "Steam library",
                          /*usable=*/false)};
    };
    Fixture fx("discovery-unusable", true, broken);
    REQUIRE(fx.start());
    REQUIRE(fx.shell->render_frame(0.016));
    const auto& frame = fx.shell->frame();

    // It can be chosen, and then the field says what is missing.
    CHECK(require_widget(frame, "candidate.1")->enabled);
    CHECK(require_widget(frame, "candidate.1.note")->text ==
          "Forged Alliance, in a Steam library (incomplete)");
    // By a word and not only by the colour.
    CHECK(require_widget(frame, "candidate.1.note")->colour_role == "warning");
}

TEST_CASE("the recognised profile is displayed",
          "[first-run][bootstrap][discovery]") {
    // What the folder is: the game, or FAF.
    SECTION("nothing chosen yet") {
        Fixture fx("recognised-none");
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        CHECK(require_widget(fx.shell->frame(), "label.recognised")->text_key ==
              "recognised.none");
    }

    SECTION("a retail Forged Alliance folder") {
        // For the game's folder it says RetailOnly.
        Fixture fx("recognised-retail");
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        fx.host->set_field("content.faPath", "/some/fa");
        REQUIRE(fx.shell->render_frame(0.016));
        const ShellWidget* w =
            require_widget(fx.shell->frame(), "label.recognised");
        CHECK(w->text_key == "recognised.retail");
        CHECK(w->colour_role == "ok");
    }

    SECTION("a FAF folder is a different answer") {
        auto faf_everywhere = [](content::RootKind k, const fs::path& p) {
            content::RootValidation v;
            v.kind = k;
            v.path = p;
            v.usable = !p.empty();
            v.detected_profile = cfg::ContentProfile::Faf;
            v.can_record_fa_path = true;
            return v;
        };
        Fixture fx("recognised-faf", true, no_candidates, faf_everywhere);
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        fx.host->set_field("content.faPath", "/some/faf");
        REQUIRE(fx.shell->render_frame(0.016));
        CHECK(require_widget(fx.shell->frame(), "label.recognised")->text_key ==
              "recognised.faf");
    }

    SECTION("a folder that is not recognised at all") {
        auto unknown = [](content::RootKind k, const fs::path& p) {
            content::RootValidation v;
            v.kind = k;
            v.path = p;
            v.usable = false;
            v.detected_profile = cfg::ContentProfile::Unknown;
            return v;
        };
        Fixture fx("recognised-unknown", true, no_candidates, unknown);
        REQUIRE(fx.start());
        REQUIRE(fx.shell->render_frame(0.016));
        fx.host->set_field("content.faPath", "/not/a/game");
        REQUIRE(fx.shell->render_frame(0.016));
        const ShellWidget* w =
            require_widget(fx.shell->frame(), "label.recognised");
        CHECK(w->text_key == "recognised.unknown");
        CHECK(w->colour_role == "warning");
    }
}

TEST_CASE("reading the discovery list does not re-run discovery per frame",
          "[first-run][bootstrap][discovery]") {
    // Every frame is made from what the host has, but the host looks only once.
    int calls = 0;
    auto counting = [&calls](content::RootKind k) {
        ++calls;
        return two_candidates(k);
    };
    Fixture fx("discovery-memo", true, counting);
    REQUIRE(fx.start());
    for (int i = 0; i < 5; ++i) REQUIRE(fx.shell->render_frame(0.016));
    CHECK(calls == 2);
}

// -- What others rely on --

TEST_CASE("boot states are named for logs and gates", "[first-run][bootstrap]") {
    using osc::bootstrap::boot_state_name;

    CHECK(std::string(boot_state_name(BootState::Resolving)) == "resolving");
    CHECK(std::string(boot_state_name(BootState::Configuring)) == "configuring");
    CHECK(std::string(boot_state_name(BootState::Validated)) == "validated");
    CHECK(std::string(boot_state_name(BootState::NormalBoot)) == "normal-boot");
}

TEST_CASE("the scripted picker models choose, cancel and double-open",
          "[first-run][bootstrap]") {
    // The dialog for tests: how it behaves.
    using Status = DirectoryPicker::Status;

    ScriptedPicker picker;
    picker.queue({Status::Chosen, "/chosen/fa", {}});
    picker.queue({Status::Cancelled, {}, {}});

    // Nothing until it is opened.
    CHECK(picker.poll().status == Status::Idle);

    REQUIRE(picker.open("Select Forged Alliance", "/start"));
    CHECK(picker.last_title() == "Select Forged Alliance");
    CHECK(picker.last_start() == fs::path("/start"));

    // Not twice at a time.
    CHECK_FALSE(picker.open("again", "/start"));

    const auto chosen = picker.poll();
    CHECK(chosen.status == Status::Chosen);
    CHECK(chosen.path == fs::path("/chosen/fa"));

    // The answer is given once, and then it can be opened again.
    REQUIRE(picker.open("Select FAF data", "/start2"));
    CHECK(picker.poll().status == Status::Cancelled);
    CHECK(picker.open_count() == 2);

    // Without an answer it says Failed.
    REQUIRE(picker.open("third", "/start3"));
    CHECK(picker.poll().status == Status::Failed);
}
