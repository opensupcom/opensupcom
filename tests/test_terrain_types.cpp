// A map has a number for the kind of ground of each ogrid, and /lua/TerrainTypes.lua has a
// table for each number. GetTerrainType(x, z) brings the two together, as in retail:
//   the table is loaded (exe 0x0057ea30) into 256 places, each entry at its TypeCode
//   a place outside the map has the number 1, 'Default' (0x007603a0)
//   a number without an entry is nil, not 'Default'
//   GetTerrainTypeOffset is the entry's HeightOffset, or 0 (0x00760420)
#include <catch2/catch_test_macros.hpp>

#include "registered_entity.hpp"
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "lua/lua_state.hpp"
#include "lua/moho_bindings.hpp"
#include "lua/sim_bindings.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/scmap_parser.hpp"
#include "map/terrain.hpp"
#include "sim/bone_data.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/virtual_file_system.hpp"
#include "vfs/zip_mount.hpp"

extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

using namespace osc;
using namespace osc::map;
using Catch::Matchers::WithinAbs;

namespace fs = std::filesystem;

namespace {

// -- A map that reaches as far as that layer --
// It is near the end of the file, so all before it has to be there. If trailing_bytes is 0 the
// reader has not lost its place.
class ScmapWriter {
public:
    void u8v(u8 v) { buf.push_back(v); }
    void i16v(i16 v) {
        buf.push_back(static_cast<u8>(v & 0xFF));
        buf.push_back(static_cast<u8>((v >> 8) & 0xFF));
    }
    void u32v(u32 v) {
        for (int i = 0; i < 4; i++) buf.push_back(static_cast<u8>((v >> (8 * i)) & 0xFF));
    }
    void f32v(f32 v) {
        u32 uv;
        std::memcpy(&uv, &v, 4);
        u32v(uv);
    }
    void cstr(const char* s) {
        while (*s) buf.push_back(static_cast<u8>(*s++));
        buf.push_back(0);
    }
    void bytes(const std::vector<u8>& b) {
        buf.insert(buf.end(), b.begin(), b.end());
    }
    void zeros(size_t n) { buf.insert(buf.end(), n, 0); }

    std::vector<u8> buf;
};

/// A whole map of version 56. `codes` has a number for each ogrid, row by row.
std::vector<u8> build_scmap(u32 map_w, u32 map_h, const std::vector<u8>& codes,
                            f32 water_elev = 10.0f) {
    ScmapWriter w;
    // -- the head --
    w.u8v('M'); w.u8v('a'); w.u8v('p'); w.u8v(0x1a);
    w.u32v(2);                 // version major
    w.u32v(0); w.u32v(0);      // unknown x2
    w.f32v(static_cast<f32>(map_w));
    w.f32v(static_cast<f32>(map_h));
    w.u32v(0); w.i16v(0);      // unknown i32 + i16
    w.u32v(0);                 // preview length
    w.u32v(56);                // version minor
    w.u32v(map_w); w.u32v(map_h);
    w.f32v(1.0f / 128.0f);     // height scale
    for (size_t i = 0; i < static_cast<size_t>(map_w + 1) * (map_h + 1); i++)
        w.i16v(1280);          // 10.0 world units everywhere
    w.u8v(0);                  // unknown flag byte
    w.cstr(""); w.cstr(""); w.cstr("");   // shader / background / sky cubemap
    w.u32v(0);                 // env cubemap count
    for (int i = 0; i < 23; i++) w.f32v(0.0f);  // lighting

    // -- the water, always there --
    w.u8v(1);                                  // has water
    w.f32v(water_elev);
    w.f32v(water_elev - 5.0f);
    w.f32v(water_elev - 10.0f);
    for (int i = 0; i < 20; i++) w.f32v(0.0f); // water property floats
    w.cstr(""); w.cstr("");                    // cubemap + ramp
    for (int i = 0; i < 4; i++) w.f32v(0.0f);  // wave normal frequencies
    for (int i = 0; i < 4; i++) { w.f32v(0.0f); w.f32v(0.0f); w.cstr(""); }
    w.u32v(0);                                 // wave generator count

    // -- the tiles, 24 bytes --
    w.zeros(24);

    // -- 10 colours and 9 normals --
    for (int i = 0; i < 10; i++) { w.cstr(""); w.f32v(10.0f); }
    for (int i = 0; i < 9; i++)  { w.cstr(""); w.f32v(10.0f); }

    w.u32v(0); w.u32v(0);      // two unknown u32
    w.u32v(0);                 // decal count
    w.u32v(0);                 // decal group count
    w.u32v(0); w.u32v(0);      // normal map width + height
    w.u32v(0);                 // normal map count
    w.u32v(0);                 // blend DDS 0 length
    w.u32v(0);                 // blend DDS 1 length
    w.u32v(1); w.u32v(0);      // one water map, empty

    // -- the water's maps --
    w.zeros(static_cast<size_t>(map_w / 2) * (map_h / 2) * 3);

    // -- the kinds of ground --
    w.bytes(codes);

    // -- the props --
    w.u32v(0);
    return w.buf;
}

/// Not the same when rows and columns change places.
std::vector<u8> ramp_codes(u32 w, u32 h) {
    std::vector<u8> codes(static_cast<size_t>(w) * h);
    for (u32 z = 0; z < h; z++)
        for (u32 x = 0; x < w; x++)
            codes[static_cast<size_t>(z) * w + x] = static_cast<u8>(10 * z + x);
    return codes;
}

/// Like the game's TerrainTypes.lua: one that blocks, one with a HeightOffset, and gaps.
constexpr const char* kFixtureTerrainTypes = R"LUA(
local EmitterBasePath = '/effects/emitters/'
TerrainClutter = { Grass = { density = 30 } }
TerrainTypes = {
    {
        Name = 'Default', TypeCode = 1, Blocking = false,
        FXImpact = { Land = { Default = { EmitterBasePath .. 'default.bp' } } },
    },
    {
        Name = 'Dirt09', TypeCode = 9, Blocking = true,
        FXImpact = {},
    },
    {
        Name = 'Rocky01', TypeCode = 150, Treads = 'rocktread',
        FXImpact = { Land = { Default = { EmitterBasePath .. 'rock.bp' } } },
    },
    {
        Name = 'Lava01', TypeCode = 230, Blocking = true,
        HeightOffset = -0.15, HealthEffectPerSecond = -0.02,
    },
    -- without a TypeCode it is passed over
    { Name = 'Unregistered' },
}
EditorColumns = { 'Name', 'TypeCode' }
)LUA";

/// With this table, so that the functions can be called without a game.
struct TerrainTypeFixture {
    fs::path root;
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    vfs::VirtualFileSystem fs_;

    explicit TerrainTypeFixture(const char* terrain_types_lua) {
        root = fs::temp_directory_path() /
               ("osc_tt_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
        fs::create_directories(root / "lua");
        std::ofstream out(root / "lua" / "TerrainTypes.lua", std::ios::binary);
        out << terrain_types_lua;
        out.close();
        fs_.mount("/", std::make_unique<vfs::DirectoryMount>(root));
        lua.set_vfs(&fs_);
        // In the program's order.
        osc::lua::register_moho_bindings(lua, sim);
        osc::lua::register_sim_bindings(lua, sim);
    }

    ~TerrainTypeFixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    /// 4x4 with these numbers.
    void set_map(std::vector<u8> codes, u32 w = 4, u32 h = 4) {
        std::vector<u16> heights(static_cast<size_t>(w + 1) * (h + 1), 1280);
        auto terrain = std::make_unique<Terrain>(
            Heightmap(w, h, 1.0f / 128.0f, std::move(heights)), 0.0f, false);
        terrain->set_terrain_types(std::move(codes));
        sim.set_terrain(std::move(terrain));
    }

    int load() { return osc::lua::load_terrain_types(lua, fs_); }

    /// Its value stays on the stack.
    void eval(const std::string& expr) {
        std::string code = "return " + expr;
        REQUIRE(luaL_loadbuffer(lua.raw(), code.c_str(), code.size(), "=probe") == 0);
        REQUIRE(lua_pcall(lua.raw(), 0, 1, 0) == 0);
    }

    std::string str(const std::string& expr) {
        eval(expr);
        std::string r = lua_isstring(lua.raw(), -1) ? lua_tostring(lua.raw(), -1) : "<not a string>";
        lua_pop(lua.raw(), 1);
        return r;
    }
    double num(const std::string& expr) {
        eval(expr);
        double r = lua_isnumber(lua.raw(), -1) ? lua_tonumber(lua.raw(), -1) : -12345.0;
        lua_pop(lua.raw(), 1);
        return r;
    }
    /// "true", "false", "nil" or "<other>".
    std::string tri(const std::string& expr) {
        eval(expr);
        int t = lua_type(lua.raw(), -1);
        std::string r = t == LUA_TNIL     ? "nil"
                        : t == LUA_TBOOLEAN ? (lua_toboolean(lua.raw(), -1) ? "true" : "false")
                                            : "<other>";
        lua_pop(lua.raw(), 1);
        return r;
    }
};

/// The game's lua.scd, by OSC_FA_PATH or FA_PATH; empty without a game.
fs::path game_lua_scd() {
    for (const char* var : {"FA_PATH", "OSC_FA_PATH"}) {
        const char* fa = std::getenv(var);
        if (!fa || !*fa) continue;
        fs::path p = fs::path(fa) / "gamedata" / "lua.scd";
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

} // namespace

// -- 1. The map --

TEST_CASE("SCMAP parser recovers the terrain type layer", "[map][terraintype]") {
    const u32 w = 8, h = 8;
    auto codes = ramp_codes(w, h);
    auto file = build_scmap(w, h, codes);

    auto result = parse_scmap(file);
    REQUIRE(result.ok());
    const auto& data = result.value();

    // To its last byte.
    CHECK(data.trailing_bytes == 0);

    REQUIRE(data.terrain_types.size() == static_cast<size_t>(w) * h);
    CHECK(data.terrain_types == codes);
}

TEST_CASE("Terrain reads terrain type codes row-major, z outer", "[map][terraintype]") {
    const u32 w = 8, h = 8;
    std::vector<u16> heights(static_cast<size_t>(w + 1) * (h + 1), 1280);
    Terrain terrain(Heightmap(w, h, 1.0f / 128.0f, std::move(heights)), 0.0f, false);
    terrain.set_terrain_types(ramp_codes(w, h));

    // Row by row, z * width + x (exe 0x007603c2).
    CHECK(terrain.terrain_type_code_at(3.0f, 5.0f) == 53); // 10*5 + 3
    CHECK(terrain.terrain_type_code_at(5.0f, 3.0f) == 35); // NOT the same cell
    CHECK(terrain.terrain_type_code_at(0.0f, 0.0f) == 0);

    // Cut off and not rounded.
    CHECK(terrain.terrain_type_code_at(3.99f, 5.01f) == 53);

    // Below 0 is outside.
    CHECK(terrain.terrain_type_code_at(-1.0f, -1.0f) == -1);
    CHECK(terrain.terrain_type_code_at(-0.5f, 2.0f) == -1);
    CHECK(terrain.terrain_type_code_at(8.0f, 2.0f) == -1);  // == map_width
    CHECK(terrain.terrain_type_code_at(2.0f, 8.0f) == -1);
}

TEST_CASE("Terrain with no terrain type layer answers 'no code'", "[map][terraintype]") {
    std::vector<u16> heights(9 * 9, 1280);
    Terrain terrain(Heightmap(8, 8, 1.0f / 128.0f, std::move(heights)), 0.0f, false);
    CHECK(terrain.terrain_types().empty());
    CHECK(terrain.terrain_type_code_at(3.0f, 3.0f) == -1);
}

// -- 2. The table --

TEST_CASE("GetTerrainType returns the authored terrain type table", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    REQUIRE(f.load() == 4); // the entry with no TypeCode is skipped, as retail skips it

    // Default, one that blocks, Rocky01, one that blocks and has a HeightOffset, and a number
    // without an entry.
    std::vector<u8> codes(16, 1);
    codes[0] = 1; codes[1] = 9; codes[2] = 150; codes[3] = 230;
    codes[4] = 77;
    f.set_map(codes);

    CHECK(f.str("GetTerrainType(0, 0).Name") == "Default");
    CHECK(f.str("GetTerrainType(1, 0).Name") == "Dirt09");
    CHECK(f.str("GetTerrainType(2, 0).Name") == "Rocky01");
    CHECK(f.str("GetTerrainType(3, 0).Name") == "Lava01");

    // All of its fields.
    CHECK(f.str("GetTerrainType(2, 0).Treads") == "rocktread");
    CHECK(f.str("GetTerrainType(2, 0).FXImpact.Land.Default[1]") == "/effects/emitters/rock.bp");
}

TEST_CASE("GetTerrainType answers .Blocking truthfully", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    REQUIRE(f.load() == 4);

    std::vector<u8> codes(16, 1);
    codes[0] = 1; codes[1] = 9; codes[2] = 150; codes[3] = 230;
    f.set_map(codes);

    // As NavGenerator.lua asks.
    CHECK(f.tri("GetTerrainType(0, 0).Blocking") == "false");
    CHECK(f.tri("GetTerrainType(1, 0).Blocking") == "true");
    CHECK(f.tri("GetTerrainType(3, 0).Blocking") == "true");
    // Without the field it does not block.
    CHECK(f.tri("GetTerrainType(2, 0).Blocking") == "nil");

    // As it keeps it.
    CHECK(f.tri("not GetTerrainType(1, 0).Blocking") == "false");
    CHECK(f.tri("not GetTerrainType(2, 0).Blocking") == "true");
}

TEST_CASE("GetTerrainType out of range is code 1, unknown code is nil", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    REQUIRE(f.load() == 4);

    std::vector<u8> codes(16, 150);
    codes[0] = 77; // a code the table does not define
    f.set_map(codes);

    // (-1, -1) is 'Default', as the game's own file says.
    CHECK(f.str("GetTerrainType(-1, -1).Name") == "Default");
    CHECK(f.str("GetTerrainType(99, 99).Name") == "Default");

    // Without an entry it is nil.
    CHECK(f.tri("GetTerrainType(0, 0)") == "nil");
    // And a field of nil is nil.
    CHECK(f.tri("GetTerrainType(0, 0).Blocking") == "nil");
}

TEST_CASE("GetTerrainTypeOffset returns the terrain type's HeightOffset", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    REQUIRE(f.load() == 4);

    std::vector<u8> codes(16, 1);
    codes[3] = 230;   // Lava01, HeightOffset = -0.15
    codes[2] = 150;   // Rocky01, no HeightOffset
    f.set_map(codes);

    CHECK_THAT(f.num("GetTerrainTypeOffset(3, 0)"), WithinAbs(-0.15, 1e-6));
    CHECK_THAT(f.num("GetTerrainTypeOffset(2, 0)"), WithinAbs(0.0, 1e-9));
    CHECK_THAT(f.num("GetTerrainTypeOffset(0, 0)"), WithinAbs(0.0, 1e-9));
    // Outside as well.
    CHECK_THAT(f.num("GetTerrainTypeOffset(-1, -1)"), WithinAbs(0.0, 1e-9));

    // A number, because scripts add it.
    CHECK(f.str("type(GetTerrainTypeOffset(3, 0))") == "number");
}

TEST_CASE("A map with no terrain type layer still answers Default", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    REQUIRE(f.load() == 4);
    // Before there is a map.
    CHECK(f.str("GetTerrainType(5, 5).Name") == "Default");
    CHECK_THAT(f.num("GetTerrainTypeOffset(5, 5)"), WithinAbs(0.0, 1e-9));
}

TEST_CASE("A missing TerrainTypes.lua reports nothing rather than inventing", "[lua][terraintype]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    std::error_code ec;
    fs::remove(f.root / "lua" / "TerrainTypes.lua", ec);
    CHECK(f.load() == 0);
    f.set_map(std::vector<u8>(16, 150));
    CHECK(f.tri("GetTerrainType(0, 0)") == "nil");
}

// -- 3. The game's own table --

TEST_CASE("The shipped TerrainTypes.lua loads with the recovered contract",
          "[lua][terraintype]") {
    auto scd = game_lua_scd();
    if (scd.empty()) {
        WARN("FA_PATH/OSC_FA_PATH not set or gamedata/lua.scd missing — skipping");
        return;
    }

    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    vfs::VirtualFileSystem vfs_;
    // As the game mounts it.
    vfs_.mount("/", std::make_unique<vfs::ZipMount>(scd));
    lua.set_vfs(&vfs_);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    // 59 entries.
    CHECK(osc::lua::load_terrain_types(lua, vfs_) == 59);

    // Four kinds.
    std::vector<u16> heights(9, 1280);
    auto terrain = std::make_unique<Terrain>(
        Heightmap(2, 2, 1.0f / 128.0f, std::move(heights)), 0.0f, false);
    terrain->set_terrain_types({1, 9, 230, 220});
    sim.set_terrain(std::move(terrain));

    auto probe = [&](const char* expr) {
        std::string code = std::string("return ") + expr;
        REQUIRE(luaL_loadbuffer(lua.raw(), code.c_str(), code.size(), "=probe") == 0);
        REQUIRE(lua_pcall(lua.raw(), 0, 1, 0) == 0);
    };
    auto s = [&](const char* expr) {
        probe(expr);
        std::string r = lua_isstring(lua.raw(), -1) ? lua_tostring(lua.raw(), -1) : "<not a string>";
        lua_pop(lua.raw(), 1);
        return r;
    };
    auto b = [&](const char* expr) {
        probe(expr);
        int t = lua_type(lua.raw(), -1);
        std::string r = t == LUA_TNIL ? "nil"
                        : t == LUA_TBOOLEAN ? (lua_toboolean(lua.raw(), -1) ? "true" : "false")
                                            : "<other>";
        lua_pop(lua.raw(), 1);
        return r;
    };
    auto n = [&](const char* expr) {
        probe(expr);
        double r = lua_isnumber(lua.raw(), -1) ? lua_tonumber(lua.raw(), -1) : -12345.0;
        lua_pop(lua.raw(), 1);
        return r;
    };

    // 1 is 'Default'.
    CHECK(s("GetTerrainType(0, 0).Name") == "Default");
    CHECK(s("GetTerrainType(-1, -1).Name") == "Default");
    CHECK(b("GetTerrainType(0, 0).Blocking") == "false");

    // The two that block, and no others.
    CHECK(s("GetTerrainType(1, 0).Name") == "Dirt09");
    CHECK(b("GetTerrainType(1, 0).Blocking") == "true");
    CHECK(s("GetTerrainType(0, 1).Name") == "Lava01");
    CHECK(b("GetTerrainType(0, 1).Blocking") == "true");
    CHECK_THAT(n("GetTerrainTypeOffset(0, 1)"), WithinAbs(-0.15, 1e-6));

    CHECK(s("GetTerrainType(1, 1).Name") == "Water01");
    CHECK(b("GetTerrainType(1, 1).Blocking") == "nil");

    // As Unit.lua goes into it.
    CHECK(s("type(GetTerrainType(0, 0).FXImpact)") == "table");
    CHECK(s("type(GetTerrainType(0, 0).FXIdle)") == "table");
    CHECK(s("type(GetTerrainType(0, 0).FXMovement)") == "table");

    // Whether a unit leaves tracks: anything but 'None' does.
    CHECK(s("GetTerrainType(1, 0).Treads") == "Default");
}

// -- Where nobody can go --
// Retail's path search reads Blocking first (exe 0x0056b8c0, 0x0057ea19), before the water and
// the slope: nothing gets through such an ogrid, on land, on water or below. Four maps of the
// game have some.

TEST_CASE("Terrain::terrain_blocks_at follows STIMap::IsBlockingAt",
          "[map][terraintype][pathing]") {
    // (1,0) and (0,1) block.
    std::vector<u8> codes(16, 1);
    codes[1] = 9;   // (x=1, z=0)
    codes[4] = 230; // (x=0, z=1)
    std::vector<u16> heights(25, 1280);
    Terrain t(Heightmap(4, 4, 1.0f / 128.0f, std::move(heights)), 0.0f, false);
    t.set_terrain_types(codes);

    // Until the table is handed over nothing blocks.
    CHECK_FALSE(t.has_terrain_blocking());
    CHECK_FALSE(t.terrain_blocks_at(1, 0));

    std::array<bool, 256> blocking{};
    blocking[9] = true;
    blocking[230] = true;
    t.set_terrain_blocking(blocking);

    CHECK(t.has_terrain_blocking());
    CHECK(t.terrain_blocks_at(1, 0));
    CHECK(t.terrain_blocks_at(0, 1));
    CHECK_FALSE(t.terrain_blocks_at(0, 0));
    CHECK_FALSE(t.terrain_blocks_at(3, 3));

    // Row by row.
    CHECK_FALSE(t.terrain_blocks_at(2, 0));
    CHECK_FALSE(t.terrain_blocks_at(0, 2));

    // Outside the map it does block (exe 0x0057ea21), unlike with GetTerrainType.
    CHECK(t.terrain_blocks_at(-1, -1));
    CHECK(t.terrain_blocks_at(-1, 0));
    CHECK(t.terrain_blocks_at(0, -1));
    CHECK(t.terrain_blocks_at(4, 0));
    CHECK(t.terrain_blocks_at(0, 4));
    CHECK(t.terrain_blocks_at(9999, 9999));
}

TEST_CASE("A blocking ogrid is impassable to every layer, naval included",
          "[map][terraintype][pathing]") {
    // One ogrid a cell. Half of the map is under water, so there is one of each kind on land
    // and in water.
    const u32 w = 4, h = 4;
    std::vector<u16> heights(static_cast<size_t>(w + 1) * (h + 1));
    for (u32 z = 0; z <= h; z++)
        for (u32 x = 0; x <= w; x++)
            heights[static_cast<size_t>(z) * (w + 1) + x] =
                static_cast<u16>(z < 2 ? 5 * 128 : 20 * 128);

    std::vector<u8> codes(static_cast<size_t>(w) * h, 1);
    codes[0] = 230;                         // (0,0) blocking, and submerged
    codes[static_cast<size_t>(3) * w + 3] = 9; // (3,3) blocking, and dry land

    Terrain t(Heightmap(w, h, 1.0f / 128.0f, heights), 10.0f, true);
    t.set_terrain_types(codes);

    PathfindingGrid grid(t);
    const auto who = [](u8 caps, f32 deepest) {
        Footprint b;
        b.caps = caps;
        b.max_water_depth = deepest;
        return b;
    };
    const Footprint ship = who(kLayerWater, 0), sub = who(kLayerSub | kLayerWater, 0),
                    tank = who(kLayerLand, 0), walker = who(kLayerLand | kLayerSeabed, 25);
    // First: without the table one can stand anywhere.
    for (const Footprint& b : {ship, sub, walker}) REQUIRE(grid.may_stand(b, {0, 0}));
    for (const Footprint& b : {tank, walker}) REQUIRE(grid.may_stand(b, {2, 2}));

    std::array<bool, 256> blocking{};
    blocking[9] = true;
    blocking[230] = true;
    t.set_terrain_blocking(blocking);

    // Also for ships.
    for (const Footprint& b : {ship, sub, tank, walker}) {
        CHECK(grid.ground_layers(b, {0, 0}) == 0);
        CHECK(grid.ground_layers(b, {2, 2}) == 0); // it touches (3,3): see ground_layers
    }
    // Another one is as before.
    CHECK(grid.may_stand(ship, {1, 0}));
    CHECK(grid.may_stand(tank, {1, 2}));
    // A building on it changes nothing.
    grid.take_ground({0, 0, 1, 1}, kLayerLand | kLayerWater);
    grid.free_ground({0, 0, 1, 1}, kLayerLand | kLayerWater);
    CHECK_FALSE(grid.may_stand(ship, {0, 0}));
}

TEST_CASE("A building site is refused when ANY ogrid of a square blocks",
          "[map][terraintype][pathing]") {
    // In squares of four ogrids one is enough to block it.
    const u32 w = 4, h = 4;
    std::vector<u16> heights(static_cast<size_t>(w + 1) * (h + 1), 20 * 128);
    std::vector<u8> codes(static_cast<size_t>(w) * h, 1);
    codes[static_cast<size_t>(1) * w + 1] = 9; // ogrid (1,1) -> cell (0,0)
    codes[static_cast<size_t>(2) * w + 3] = 9; // ogrid (3,2) -> cell (1,1)

    Terrain t(Heightmap(w, h, 1.0f / 128.0f, heights), 0.0f, false);
    t.set_terrain_types(codes);
    std::array<bool, 256> blocking{};
    blocking[9] = true;
    t.set_terrain_blocking(blocking);

    const PathfindingGrid grid(t);
    CHECK(grid.site_cell(0, 0) == CellPassability::Blocked);
    CHECK(grid.site_cell(1, 1) == CellPassability::Blocked);
    CHECK(grid.site_cell(1, 0) == CellPassability::Passable);
    CHECK(grid.site_cell(0, 1) == CellPassability::Passable);
}

TEST_CASE("load_terrain_types fills retail's 256-byte Blocking cache",
          "[lua][terraintype][pathing]") {
    TerrainTypeFixture f(kFixtureTerrainTypes);
    std::array<bool, 256> blocking{};
    // Full of ones before, to see that it is cleared.
    blocking.fill(true);
    REQUIRE(osc::lua::load_terrain_types(f.lua, f.fs_, &blocking) == 4);

    CHECK(blocking[9]);   // Dirt09  Blocking = true
    CHECK(blocking[230]); // Lava01  Blocking = true
    CHECK_FALSE(blocking[1]);   // Default  Blocking = false
    CHECK_FALSE(blocking[150]); // Rocky01  has no Blocking field at all
    CHECK_FALSE(blocking[0]);   // a code no entry claims
    CHECK_FALSE(blocking[77]);

    u32 blocking_codes = 0;
    for (bool b : blocking) blocking_codes += b ? 1u : 0u;
    CHECK(blocking_codes == 2);
}

TEST_CASE("The shipped TerrainTypes.lua declares exactly two blocking codes",
          "[lua][terraintype][pathing]") {
    auto scd = game_lua_scd();
    if (scd.empty()) {
        WARN("FA_PATH/OSC_FA_PATH not set or gamedata/lua.scd missing — skipping");
        return;
    }
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    vfs::VirtualFileSystem vfs_;
    vfs_.mount("/", std::make_unique<vfs::ZipMount>(scd));
    lua.set_vfs(&vfs_);
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    std::array<bool, 256> blocking{};
    blocking.fill(true);
    CHECK(osc::lua::load_terrain_types(lua, vfs_, &blocking) == 59);

    // Two of the 59: 9 'Dirt09' and 230 'Lava01'.
    std::vector<int> codes;
    for (int i = 0; i < 256; i++)
        if (blocking[static_cast<size_t>(i)]) codes.push_back(i);
    CHECK(codes == std::vector<int>{9, 230});
}

// -- 4. Tracks --

// CreateSplatOnBone takes the name of a bone, as the blueprints have it.
TEST_CASE("CreateSplatOnBone accepts a bone NAME, as the blueprints pass one",
          "[lua][terraintype][effects]") {
    osc::lua::LuaState lua;
    osc::sim::SimState sim{lua.raw(), nullptr};
    osc::lua::register_moho_bindings(lua, sim);
    osc::lua::register_sim_bindings(lua, sim);

    osc::sim::BoneData bones;
    bones.bones.resize(3);
    bones.bones[0].name = "Root";
    bones.bones[1].name = "Left_Tread";
    bones.bones[2].name = "UEL0201";
    bones.name_to_index = {{"root", 0}, {"left_tread", 1}, {"uel0201", 2}};

    auto& entity = osc::test::registered<osc::sim::Entity>(sim);
    entity.set_bone_data(&bones);

    lua_State* L = lua.raw();
    lua_pushstring(L, "__probe_entity");
    lua_newtable(L);
    lua_pushstring(L, "_c_object");
    lua_pushlightuserdata(L, &entity);
    lua_rawset(L, -3);
    lua_rawset(L, LUA_GLOBALSINDEX);

    auto splat_bone = [&](const char* bone_expr) -> int {
        std::string code =
            std::string("CreateSplatOnBone(__probe_entity, "
                        "{0,0,0}, ") + bone_expr +
            ", 'tank_treads_albedo', 0.5, 0.5, 130, 10, 1)";
        const auto before = sim.effect_registry().count();
        REQUIRE(luaL_loadbuffer(L, code.c_str(), code.size(), "=splat") == 0);
        REQUIRE(lua_pcall(L, 0, 0, 0) == 0);
        // It returns nothing, so the newest one is looked at.
        REQUIRE(sim.effect_registry().count() == before + 1);
        const auto& fx = sim.effect_registry().all().back();
        return fx->bone_index();
    };

    CHECK(splat_bone("'UEL0201'") == 2);     // the shipped tread bone name
    CHECK(splat_bone("'Left_Tread'") == 1);
    CHECK(splat_bone("'left_tread'") == 1);  // find_bone is case-insensitive
    CHECK(splat_bone("1") == 1);             // an index still works
    CHECK(splat_bone("0") == 0);             // the 9 numeric tread entries

    // A name that is not there is -1, as in retail, and not the first bone.
    CHECK(splat_bone("'NoSuchBone'") == -1);
}
