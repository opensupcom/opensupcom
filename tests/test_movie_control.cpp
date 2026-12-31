// A film to its end: what the engine tells the script, with a film and without one.
// The credits, the timeline and the briefings go on from OnFinished.
#include <catch2/catch_test_macros.hpp>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"
#include "ui/ui_dispatch.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"
#include "video/video_decoder.hpp"

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

extern "C" {
#include <lua.h>
}

namespace {

// Twelve frames of one blue, 32 x 32 points, 25 a second. Made for this test:
//   ffmpeg -f lavfi -i "color=c=0x3060a0:s=32x32:r=25" -frames:v 12 -c:v mpeg1video
//          -bitexact -f mpeg film.mpg     (its padding packets are taken out)
constexpr unsigned char kFilm[] = {
    0x00, 0x00, 0x01, 0xba, 0x21, 0x00, 0x01, 0x00, 0x01, 0xc3, 0x33, 0x67, 0x00, 0x00, 0x01, 0xbb, 0x00, 0x09,
    0xc3, 0x33, 0x67, 0x00, 0x21, 0xff, 0xe0, 0xe0, 0xe6, 0x00, 0x00, 0x01, 0xe0, 0x01, 0x43, 0x31, 0x00, 0x03,
    0x7b, 0xb1, 0x11, 0x00, 0x03, 0x5f, 0x91, 0x00, 0x00, 0x01, 0xb3, 0x02, 0x00, 0x20, 0x13, 0xff, 0xff, 0xe0,
    0x18, 0x00, 0x00, 0x01, 0xb8, 0x00, 0x08, 0x00, 0x40, 0x00, 0x00, 0x01, 0x00, 0x00, 0x0f, 0xff, 0xf8, 0x00,
    0x00, 0x01, 0x01, 0x13, 0xf3, 0x74, 0xa5, 0x2f, 0xa3, 0xbc, 0x5b, 0x94, 0xa5, 0x22, 0x20, 0x00, 0x00, 0x01,
    0x02, 0x13, 0xf3, 0x74, 0xa5, 0x2f, 0xa3, 0xbc, 0x5b, 0x94, 0xa5, 0x22, 0x20, 0x00, 0x00, 0x01, 0x00, 0x00,
    0x57, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0,
    0x00, 0x00, 0x01, 0x00, 0x00, 0x97, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00,
    0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x00, 0xd7, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01,
    0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x01, 0x17, 0xff, 0xf8,
    0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01,
    0x00, 0x01, 0x57, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12,
    0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x01, 0x97, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0,
    0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x01, 0xd7, 0xff, 0xf8, 0x80, 0x00, 0x00,
    0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x02, 0x17,
    0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00,
    0x00, 0x01, 0x00, 0x02, 0x57, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01,
    0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x02, 0x97, 0xff, 0xf8, 0x80, 0x00, 0x00, 0x01, 0x01, 0x12,
    0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x00, 0x02, 0xd7, 0xff, 0xf8, 0x80,
    0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0xc0, 0x00, 0x00, 0x01, 0x02, 0x12, 0x79, 0xc0,
};

struct FilmFixture {
    osc::vfs::VirtualFileSystem vfs;
    osc::lua::LuaState lua;
    osc::ui::UIControlRegistry registry;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::ui::UIDispatch dispatch;

    FilmFixture() {
        const auto folder = std::filesystem::path(OSC_TEST_TMP_DIR) / "films";
        std::filesystem::create_directories(folder);
        std::ofstream(folder / "there.mpg", std::ios::binary)
            .write(reinterpret_cast<const char*>(kFilm), sizeof kFilm);
        std::ofstream(folder / "broken.mpg", std::ios::binary) << "no film";
        vfs.mount("/movies", std::make_unique<osc::vfs::DirectoryMount>(folder));
        lua.set_vfs(&vfs);
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_ui_bindings(lua, registry);
        run("films = moho.movie_methods finished = 0 "
            "film = { OnFinished = function(self) finished = finished + 1 end } "
            "InternalCreateMovie(film, GetFrame(0))");
    }
    void run(const std::string& chunk) {
        auto r = lua.do_string(chunk);
        INFO(chunk);
        if (!r) FAIL(r.error().message);
    }
    double number(const std::string& expression) {
        run("return " + expression);
        const double n = lua_tonumber(lua.raw(), -1);
        lua_settop(lua.raw(), 0);
        return n;
    }
    /// A second of film, as the renderer runs it, and what the frame loop does then.
    void second() {
        for (int i = 0; i < 60; ++i) {
            for (const auto& c : registry.all())
                if (c && c->movie_playing() && c->video_decoder()) c->video_decoder()->advance(1.0 / 60);
            dispatch.update_controls(lua.raw(), registry, 1.0 / 60);
        }
    }
};

} // namespace

TEST_CASE("a film that is over says OnFinished, once", "[video][ui]") {
    FilmFixture f;
    CHECK(f.number("films.InternalSet(film, '/movies/there.sfd') and films.MovieWidth(film) or 0") == 32);
    f.second();
    CHECK(f.number("finished") == 0); // it has not been started
    f.run("films.Play(film)");
    f.dispatch.update_controls(f.lua.raw(), f.registry, 1.0 / 60);
    CHECK(f.number("finished") == 0); // nor is it over at once
    f.second();
    f.second();
    CHECK(f.number("finished") == 1);
}

TEST_CASE("a film's size is a value of its own, as movie.lua asks for it", "[video][ui]") {
    FilmFixture f;
    f.run("shown = film.MovieWidth");
    CHECK(f.number("shown() + film.MovieHeight()") == 0);
    f.run("films.InternalSet(film, '/movies/there.sfd')");
    CHECK(f.number("shown()") == 32); // the same value, so what is laid out by it follows
    CHECK(f.number("film.MovieHeight()") == 32);
    f.run("films.InternalSet(film, '/movies/missing.sfd')");
    CHECK(f.number("shown() + film.MovieHeight()") == 0);
}

TEST_CASE("a film that is repeated or stopped does not say OnFinished", "[video][ui]") {
    FilmFixture f;
    f.run("films.InternalSet(film, '/movies/there.sfd') films.Loop(film, true) films.Play(film)");
    f.second();
    f.second();
    CHECK(f.number("finished") == 0);
    f.run("films.Stop(film) films.Loop(film, false)");
    f.second();
    CHECK(f.number("finished") == 0);
}

TEST_CASE("a film that is not there, or no film, is over when it starts", "[video][ui]") {
    // movie.lua calls OnLoaded only after InternalSet has said true, and the timeline takes no
    // key before that.
    for (const char* name : {"/movies/missing.sfd", "/movies/broken.sfd"}) {
        INFO(name);
        FilmFixture f;
        f.run(std::string("loaded = films.InternalSet(film, '") + name + "') and films.IsLoaded(film)");
        CHECK(f.number("loaded and 1 or 0") == 1);
        CHECK(f.number("finished") == 0);
        f.run("films.Play(film)");
        f.second();
        CHECK(f.number("finished") == 1);
        // The menu's background, repeated for ever, is not.
        f.run("films.Loop(film, true) films.Play(film)");
        f.second();
        CHECK(f.number("finished") == 1);
    }
}

TEST_CASE("OnFinished may destroy its film and start another", "[video][ui]") {
    FilmFixture f;
    f.run("film.OnFinished = function(self) finished = finished + 1 self:Destroy() "
          "next = { OnFinished = function() finished = finished + 10 end } "
          "InternalCreateMovie(next, GetFrame(0)) films.InternalSet(next, '/movies/missing.sfd') "
          "films.Play(next) end "
          "film.Destroy = moho.control_methods.Destroy "
          "films.InternalSet(film, '/movies/missing.sfd') films.Play(film)");
    f.second();
    CHECK(f.number("finished") == 11);
}
