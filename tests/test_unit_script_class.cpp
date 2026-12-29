#include <catch2/catch_test_macros.hpp>
#include "blueprints/blueprint_store.hpp"
#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "sim/sim_state.hpp"
#include "vfs/virtual_file_system.hpp"

extern "C" {
#include <lua.h>
}

namespace {
// The modules come from here, and whether a file is there from the VFS.
class ScriptFiles final : public osc::vfs::MountPoint {
public:
    bool file_exists(std::string_view path) const override {
        auto p = osc::vfs::VirtualFileSystem::normalize(path);
        return p == "/lua/explicit.lua" || p == "/units/probe/probe_script.lua" ||
               p == "/env/sand_script.lua";
    }
    std::optional<std::vector<char>> read_file(std::string_view) const override {
        return std::nullopt;
    }
    std::vector<std::string> find_files(std::string_view, std::string_view) const override {
        return {};
    }
    std::optional<osc::vfs::FileInfo> get_file_info(std::string_view) const override {
        return std::nullopt;
    }
    std::string provider_id() const override { return "test:unit-script-class"; }
};
}

TEST_CASE("Unit script module and class override conventional exports",
          "[lua][unit-script-class]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::make_unique<ScriptFiles>());
    lua.set_vfs(&vfs);
    lua.set_blueprint_store(&store);
    osc::sim::SimState sim(lua.raw(), &store);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    sim.add_army("ARMY_1", "ARMY_1");
    auto setup = lua.do_string(R"(
        function makeclass(marker)
            local c = {marker=marker}
            c.__index=c
            c.OnCreate=function(self) self.createdAs=self.marker end
            return c
        end
        __unit_class=makeclass('base')
        chosen=makeclass('named')
        chosen.SetParent=function(self, parent) self.Parent=parent end
        explicit={Chosen=chosen, TypeClass=makeclass('explicit-default'),
                  PROBE=makeclass('wrong-by-id')}
        conventional={TypeClass=makeclass('conventional')}
        function import(path)
            imported=path
            if path == '/lua/explicit.lua' then return explicit end
            assert(path == '/units/probe/probe_script.lua')
            return conventional
        end
        bp={BlueprintId='probe', ScriptModule='/lua/explicit.lua',
            ScriptClass='Chosen', Categories={'MOBILE'},
            Defense={MaxHealth=100}, Physics={MaxSpeed=1}}
    )");
    REQUIRE(setup.ok());
    lua_getglobal(lua.raw(), "bp");
    store.register_blueprint(lua.raw(), osc::blueprints::BlueprintType::Unit,
                             lua_gettop(lua.raw()));
    lua_pop(lua.raw(), 1);
    REQUIRE(store.find("probe") != nullptr);
    SECTION("both fields beat the existing ID script and TypeClass") {
        auto r = lua.do_string(R"(
            u=CreateUnit('probe',1,10,20,10,0,0,0,1)
            assert(imported == '/lua/explicit.lua', 'explicit module ignored')
            assert(u.createdAs == 'named', 'explicit class ignored')
            u:SetParent('carrier')
            assert(u.Parent == 'carrier')
        )");
        if (!r) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
    }
    SECTION("missing explicit export falls back to base, never another export") {
        auto r = lua.do_string(R"(
            bp.ScriptClass='Missing'
            u=CreateUnit('probe',1,10,20,10,0,0,0,1)
            assert(u.createdAs == 'base', 'wrong export substituted')
        )");
        if (!r) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
    }
    SECTION("empty class uses TypeClass in explicit module") {
        auto r = lua.do_string(R"(
            bp.ScriptClass=''
            u=CreateUnit('probe',1,10,20,10,0,0,0,1)
            assert(u.createdAs == 'explicit-default')
        )");
        if (!r) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
    }
    SECTION("explicit class is independent of explicit module") {
        auto r = lua.do_string(R"(
            bp.ScriptModule=''
            conventional.Chosen=chosen
            u=CreateUnit('probe',1,10,20,10,0,0,0,1)
            assert(imported == '/units/probe/probe_script.lua')
            assert(u.createdAs == 'named')
        )");
        if (!r) UNSCOPED_INFO(r.error().message);
        REQUIRE(r.ok());
    }
}

TEST_CASE("A prop has the class of the script beside its blueprint",
          "[lua][prop-script-class]") {
    osc::lua::LuaState lua;
    osc::blueprints::BlueprintStore store(lua.raw());
    osc::vfs::VirtualFileSystem vfs;
    vfs.mount("/", std::make_unique<ScriptFiles>());
    lua.set_vfs(&vfs);
    lua.set_blueprint_store(&store);
    osc::sim::SimState sim(lua.raw(), &store);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);
    auto setup = lua.do_string(R"(
        function makeclass(marker)
            local c = {marker=marker}
            c.__index=c
            c.OnCreate=function(self) self.createdAs=self.marker end
            return c
        end
        __prop_class=makeclass('base')
        beside={TypeClass=makeclass('beside'), Chosen=makeclass('chosen')}
        explicit={TypeClass=makeclass('explicit-default'), Chosen=makeclass('named')}
        function import(path)
            if path == '/lua/explicit.lua' then return explicit end
            assert(path == '/env/sand_script.lua', path)
            return beside
        end
        props={ sand={}, rock={}, tree={ScriptModule='/lua/explicit.lua', ScriptClass='Chosen'},
                bush={ScriptModule='/lua/explicit.lua'} }
        for name, bp in props do
            bp.BlueprintId='/env/' .. name .. '_prop.bp'
            bp.Source=bp.BlueprintId
        end
    )");
    REQUIRE(setup.ok());
    lua_getglobal(lua.raw(), "props");
    for (const char* name : {"sand", "rock", "tree", "bush"}) {
        lua_pushstring(lua.raw(), name);
        lua_rawget(lua.raw(), -2);
        store.register_blueprint(lua.raw(), osc::blueprints::BlueprintType::Prop,
                                 lua_gettop(lua.raw()));
        lua_pop(lua.raw(), 1);
    }
    lua_pop(lua.raw(), 1);
    auto r = lua.do_string(R"(
        local function class(name)
            return CreateProp({10, 0, 10}, '/env/' .. name .. '_prop.bp').createdAs
        end
        for _ = 1, 2 do -- asked for once, known afterwards
            assert(class('sand') == 'beside', 'the script beside it was not used')
            assert(class('rock') == 'base', 'a class for a prop without a script')
        end
        assert(class('tree') == 'named')
        assert(class('bush') == 'explicit-default')
    )");
    if (!r) UNSCOPED_INFO(r.error().message);
    REQUIRE(r.ok());
}
