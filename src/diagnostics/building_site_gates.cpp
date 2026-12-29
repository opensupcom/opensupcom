/// The place of a building and the ground under it: `--flatten-test`, `--tarmac-test`, and a part
/// of `--smoke-test`.

#include "diagnostics/answer.hpp"
#include "diagnostics/gates.hpp"

#include "boot_context.hpp"
#include "core/types.hpp"
#include "lua/lua_state.hpp"
#include "map/heightmap.hpp"
#include "map/pathfinder.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/terrain.hpp"
#include "sim/entity.hpp"
#include "sim/ieffect.hpp"
#include "sim/sim_state.hpp"

extern "C" {
#include <lua.h>
}

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace osc::diagnostics {

/// The ground under a building is levelled (FlattenMapRect, exe 0x00760720): the corners from
/// x0 to x0+w and z0 to z0+h, in steps of 1/128, for good. FAF calls it once for each corner.
/// UEB0101 on a slope:
/// A the slope is no plane before;
/// B afterwards the inside is the surface through its four corners, and has moved;
/// C two ogrids outside nothing has changed;
/// D it is level, or it follows the four corners, by which script there is;
/// E one beyond the map's edge has a width of 0, and FAF's script passes NaN then, for which
/// retail writes 65535 (exe 0x00477e94). A script that levels must not do so.
int run_flatten_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] flatten: no sim/terrain");
        return 1;
    }
    auto* terrain = sim_state->terrain();
    lua_State* gL = sim_lua_state->raw();
    int failures = 0;

    // Its skirt is 8 x 8 around it. The slope has to be steeper than A asks for.
    const osc::f32 water =
        terrain->has_water() ? terrain->water_elevation() : -1.0e30f;
    double site_x = -1, site_z = -1, site_dev = 0;
    const osc::u32 mw = terrain->map_width(), mh = terrain->map_height();
    const int kOff[7][2] = {{0, 0}, {-2, -2}, {2, 2}, {-4, 0},
                            {4, 0}, {0, -4},  {0, 4}};
    for (osc::u32 cz = 16; cz + 16 < mh && site_x < 0; cz += 2) {
        for (osc::u32 cx = 16; cx + 16 < mw; cx += 2) {
            const osc::f32 hc = terrain->get_terrain_height(
                static_cast<osc::f32>(cx), static_cast<osc::f32>(cz));
            if (hc <= water + 0.5f) continue;
            osc::f32 dev = 0;
            bool land = true;
            for (const auto& o : kOff) {
                const osc::f32 h = terrain->get_terrain_height(
                    static_cast<osc::f32>(cx + o[0]),
                    static_cast<osc::f32>(cz + o[1]));
                if (h <= water + 0.5f) { land = false; break; }
                dev = std::max(dev, std::fabs(h - hc));
            }
            if (land && dev >= 0.75f) {
                site_x = cx;
                site_z = cz;
                site_dev = dev;
                break;
            }
        }
    }
    if (site_x < 0) {
        // Without a slope the test says nothing, so it fails.
        spdlog::error("[FAIL] flatten A: no sloped land site found on this "
                      "map ({}x{}) — the gate has no denominator here",
                      mw, mh);
        return 1;
    }
    spdlog::info("[flatten] site ({}, {}), pre-create skirt deviation {:.3f}",
                 site_x, site_z, site_dev);

    // The heights before, with 2 ogrids more on each side.
    const double x = site_x, z = site_z;
    const int W = 8;                       // half-window, in ogrids
    const int WS = 2 * W + 1;
    const int gx_lo = static_cast<int>(x) - W;
    const int gz_lo = static_cast<int>(z) - W;
    std::vector<osc::f32> pre(static_cast<size_t>(WS) * WS);
    const auto pre_at = [&](int gx, int gz) -> osc::f32 {
        const int px = gx - gx_lo, pz = gz - gz_lo;
        if (px < 0 || pz < 0 || px >= WS || pz >= WS) return 0.0f;
        return pre[static_cast<size_t>(pz) * WS + px];
    };
    const auto in_window = [&](int gx, int gz) {
        const int px = gx - gx_lo, pz = gz - gz_lo;
        return px >= 0 && pz >= 0 && px < WS && pz < WS;
    };
    for (int gz = 0; gz < WS; ++gz)
        for (int gx = 0; gx < WS; ++gx)
            pre[static_cast<size_t>(gz) * WS + gx] =
                terrain->get_terrain_height(static_cast<osc::f32>(gx_lo + gx),
                                            static_cast<osc::f32>(gz_lo + gz));

    const double outside[][2] = {
        {x - 6, z}, {x + 6, z}, {x, z - 6}, {x, z + 6}};
    osc::f32 pre_out[4];
    for (int i = 0; i < 4; ++i)
        pre_out[i] = terrain->get_terrain_height(
            static_cast<osc::f32>(outside[i][0]),
            static_cast<osc::f32>(outside[i][1]));

    // Between four corners. Level ground is the case where all are equal.
    const auto bilinear = [](osc::f32 h00, osc::f32 h10, osc::f32 h01,
                             osc::f32 h11, int i, int j, int w, int h) {
        const osc::f32 fx = w > 0 ? static_cast<osc::f32>(i) / w : 0.0f;
        const osc::f32 fz = h > 0 ? static_cast<osc::f32>(j) / h : 0.0f;
        return h00 * (1 - fx) * (1 - fz) + h10 * fx * (1 - fz) +
               h01 * (1 - fx) * fz + h11 * fx * fz;
    };

    const Answer put = ask(gL, script::gate_put_unit, "__osc_fl_u", "ueb0101", 1, x, z);
    if (!put) {
        spdlog::error("[FAIL] flatten: CreateUnit raised: {}", put.error);
        return 1;
    }
    const auto* factory = sim_state->entity_registry().find(put.id());
    if (!factory) {
        spdlog::error("[FAIL] flatten: CreateUnit('ueb0101') returned no "
                      "unit — the structure path was never exercised");
        return 1;
    }
    const double uy = factory->position().y;

    for (int i = 0; i < 10; ++i) sim_state->tick();

    // As the script itself asks for it (GetSkirtRect).
    const auto skirt = [&](int which) -> double {
        auto sr = sim_lua_state->do_string(
            "local a,b,c,d = __osc_fl_u:GetSkirtRect() "
            "return tostring(a)..' '..tostring(b)..' '..tostring(c)..' '"
            "..tostring(d)");
        double v[4] = {0, 0, 0, 0};
        if (sr && lua_isstring(gL, -1))
            std::sscanf(lua_tostring(gL, -1), "%lf %lf %lf %lf", &v[0], &v[1],
                        &v[2], &v[3]);
        lua_settop(gL, 0);
        return v[which];
    };
    // As the scripts round it.
    const int ix0 = static_cast<int>(std::floor(skirt(0)));
    const int iz0 = static_cast<int>(std::floor(skirt(1)));
    const int ix1 = static_cast<int>(std::ceil(skirt(2)));
    const int iz1 = static_cast<int>(std::ceil(skirt(3)));
    const int rw = ix1 - ix0, rh = iz1 - iz0;
    if (rw <= 0 || rh <= 0 || !in_window(ix0, iz0) || !in_window(ix1, iz1)) {
        spdlog::error("[FAIL] flatten: skirt rect ({},{})-({},{}) is degenerate "
                      "or outside the sampled window — nothing was measured",
                      ix0, iz0, ix1, iz1);
        return 1;
    }

    const double quant = 2.0 / 128.0 + 1.0e-4;
    const auto post = [&](int gx, int gz) {
        return terrain->get_terrain_height(static_cast<osc::f32>(gx),
                                           static_cast<osc::f32>(gz));
    };
    const osc::f32 p00 = post(ix0, iz0), p10 = post(ix1, iz0);
    const osc::f32 p01 = post(ix0, iz1), p11 = post(ix1, iz1);

    // A. How far the ground was from where it is now.
    osc::f32 max_dev = 0;
    for (int j = 0; j <= rh; ++j)
        for (int i = 0; i <= rw; ++i)
            max_dev = std::max(
                max_dev, std::fabs(pre_at(ix0 + i, iz0 + j) -
                                   bilinear(p00, p10, p01, p11, i, j, rw, rh)));
    spdlog::info("[flatten] A: rect ({},{})-({},{}) max pre-create deviation "
                 "from the flattened surface = {:.3f}",
                 ix0, iz0, ix1, iz1, max_dev);
    if (max_dev < 0.5f) {
        spdlog::error("[FAIL] flatten A: the relief already agreed with the "
                      "flattened surface (deviation {:.3f} < 0.5) — such a "
                      "fixture cannot distinguish flattening from not "
                      "flattening", max_dev);
        failures++;
    }

    // B. On the surface through the four corners, to two steps of the height map.
    int inside_n = 0, on_surface = 0, moved = 0, reported = 0;
    for (int j = 0; j <= rh; ++j)
        for (int i = 0; i <= rw; ++i) {
            const int gx = ix0 + i, gz = iz0 + j;
            ++inside_n;
            const osc::f32 h = post(gx, gz);
            const osc::f32 want = bilinear(p00, p10, p01, p11, i, j, rw, rh);
            if (std::fabs(h - want) <= quant) ++on_surface;
            else if (reported++ < 8)
                spdlog::error("[FAIL] flatten B: vertex ({}, {}) at {:.4f}, "
                              "corner bilinear says {:.4f}", gx, gz, h, want);
            if (h != pre_at(gx, gz)) ++moved;
        }
    spdlog::info("[flatten] B: {}/{} skirt vertices lie on the bilinear "
                 "surface through their own corners", on_surface, inside_n);
    spdlog::info("[flatten] B2: {}/{} skirt vertices actually MOVED", moved,
                 inside_n);
    if (on_surface != inside_n) failures++;
    if (moved == 0) {
        spdlog::error("[FAIL] flatten B2: not one vertex moved — the flatten "
                      "did nothing and B measured the untouched relief");
        failures++;
    }

    // D. Which of the two scripts it is.
    const osc::f32 corner_span =
        std::max(std::max(p00, p10), std::max(p01, p11)) -
        std::min(std::min(p00, p10), std::min(p01, p11));
    const bool corpus_gradient = corner_span > static_cast<osc::f32>(quant);
    if (corner_span <= static_cast<osc::f32>(quant)) {
        spdlog::info("[flatten] D: LEVEL — the four post corners agree within "
                     "quantization (span {:.4f}), i.e. FlattenMapRect with a "
                     "single elevation", corner_span);
        if (std::fabs(p00 - uy) > quant) {
            spdlog::error("[FAIL] flatten D: a LEVEL flatten must level to the "
                          "unit's own Y — corners at {:.4f}, unit Y {:.4f}",
                          p00, uy);
            failures++;
        }
    } else {
        spdlog::info("[flatten] D: GRADIENT — the post corners span {:.4f}, "
                     "i.e. FlattenGradientMapRect's bilinear ramp (unit Y "
                     "{:.4f})", corner_span, uy);
        const osc::f32 cpre[4] = {pre_at(ix0, iz0), pre_at(ix1, iz0),
                                  pre_at(ix0, iz1), pre_at(ix1, iz1)};
        const osc::f32 cpost[4] = {p00, p10, p01, p11};
        int kept = 0;
        for (int i = 0; i < 4; ++i)
            if (std::fabs(cpre[i] - cpost[i]) <= quant) ++kept;
        spdlog::info("[flatten] D2: {}/4 rect corners kept their pre-create "
                     "height, as FlattenGradientMapRect writes them back "
                     "unchanged", kept);
        if (kept != 4) failures++;
    }

    int untouched = 0;
    for (int i = 0; i < 4; ++i) {
        const osc::f32 h = terrain->get_terrain_height(
            static_cast<osc::f32>(outside[i][0]),
            static_cast<osc::f32>(outside[i][1]));
        if (h == pre_out[i]) ++untouched;
        else
            spdlog::error("[FAIL] flatten C: outside point ({}, {}) moved "
                          "{:.4f} -> {:.4f}", outside[i][0], outside[i][1],
                          pre_out[i], h);
    }
    spdlog::info("[flatten] C: {}/4 outside points untouched", untouched);
    if (untouched != 4) failures++;

    // E. Beyond the map's edge. FAF's script divides by the width of 0. The wall of 65535 is
    // what retail makes of it, so ours has to be the same.
    {
        const osc::u32 nan_before = sim_state->nan_flatten_calls();
        const double ex = static_cast<double>(mw) + 40.0;  // past the east edge
        const double ez = static_cast<double>(mh) * 0.5;   // mid-map in z
        const Answer off = ask(gL, script::gate_put_factory_off_map, ex, uy, ez);
        double ev[6];
        for (int i = 0; i < 6; ++i) ev[i] = off.number(static_cast<std::size_t>(i), 0);
        if (ev[4] <= 0) {
            spdlog::error("[FAIL] flatten E: off-map CreateUnit raised or "
                          "ScenarioInfo.size unreadable — the fixture "
                          "never stood");
            failures++;
        } else {
            for (int i = 0; i < 10; ++i) sim_state->tick();
            // As the scripts round it.
            const int csx = static_cast<int>(ev[4]) - 1;
            const int csz = static_cast<int>(ev[5]) - 1;
            const auto clampi = [](int val, int hi) {
                return val < 0 ? 0 : (val > hi ? hi : val);
            };
            const int ex0 = clampi(static_cast<int>(std::floor(ev[0])), csx);
            const int ez0 = clampi(static_cast<int>(std::floor(ev[1])), csz);
            const int ex1 = clampi(static_cast<int>(std::ceil(ev[2])), csx);
            const int ez1 = clampi(static_cast<int>(std::ceil(ev[3])), csz);
            const int erw = ex1 - ex0, erh = ez1 - ez0;
            const osc::u32 nan_delta =
                sim_state->nan_flatten_calls() - nan_before;
            if (erw != 0 || erh <= 0) {
                spdlog::error("[FAIL] flatten E: off-map skirt clamped to "
                              "({},{})-({},{}) (w={} h={}) — the "
                              "precondition (zero width, nonzero height) "
                              "never happened",
                              ex0, ez0, ex1, ez1, erw, erh);
                failures++;
            } else if (corpus_gradient) {
                // All corners are NaN then.
                const int expect_nan = (erw + 1) * (erh + 1);
                spdlog::info("[flatten] E: {}/{} FlattenMapRect calls carried "
                             "elevation=nan through a zero-width skirt "
                             "(off-map structure)", nan_delta, expect_nan);
                if (static_cast<int>(nan_delta) != expect_nan) {
                    spdlog::error("[FAIL] flatten E: expected {} NaN calls, "
                                  "measured {}", expect_nan, nan_delta);
                    failures++;
                }
                // One column of 65535.
                const osc::f32 wall =
                    65535.0f * terrain->heightmap().scale();
                int at_max = 0;
                for (int j = 0; j <= erh; ++j) {
                    const osc::f32 h = terrain->get_terrain_height(
                        static_cast<osc::f32>(ex0),
                        static_cast<osc::f32>(ez0 + j));
                    if (std::fabs(h - wall) <= quant) ++at_max;
                    else
                        spdlog::error("[FAIL] flatten E2: edge vertex ({}, {}) "
                                      "at {:.4f}, retail's NaN write says "
                                      "{:.4f}", ex0, ez0 + j, h, wall);
                }
                spdlog::info("[flatten] E2: {}/{} edge vertices sit at "
                             "retail's NaN value (raw 65535 = {:.4f})",
                             at_max, erh + 1, wall);
                if (at_max != erh + 1) failures++;
            } else {
                spdlog::info("[flatten] E: {} NaN FlattenMapRect calls from "
                             "an off-map structure (LEVEL corpus flattens "
                             "once with the unit's own y)", nan_delta);
                if (nan_delta != 0) {
                    spdlog::error("[FAIL] flatten E: a LEVEL corpus must not "
                                  "emit NaN elevations, measured {}",
                                  nan_delta);
                    failures++;
                }
            }
            sim_lua_state->do_string("__osc_fl_e = nil return 1");
            lua_settop(gL, 0);
        }
    }

    sim_lua_state->do_string("__osc_fl_u = nil return 1");
    lua_settop(gL, 0);

    if (failures == 0) spdlog::info("[PASS] flatten gate");
    else spdlog::info("[FAIL] flatten gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

/// can_build_at refuses bad places, and so does an order. A good place gets its building.
int run_placement_validity_gate(const osc::BootContext& ctx) {
    auto& sim_state = ctx.sim_state;
    auto& sim_lua_state = ctx.sim_lua_state;

    spdlog::info("=== B23/B24 gate: placement validity enforcement ===");
    auto* grid = sim_state->pathfinding_grid();
    lua_State* gL = sim_lua_state->raw();
    int b23_fail = 0;

    auto count_bp = [&](const char* bp) -> int {
        int n = 0;
        sim_state->entity_registry().for_each([&](const osc::sim::Entity& e) {
            if (!e.destroyed() && e.blueprint_id() == bp) ++n;
        });
        return n;
    };

    // Water beside land, and open land. The commander is within reach of the water, so that a
    // building there would be begun at once.
    osc::f32 water_x = -1, water_z = -1;
    osc::f32 water_acu_x = -1, water_acu_z = -1;
    osc::f32 land_x = -1, land_z = -1;
    // In the squares of two ogrids a site is judged by.
    const osc::u32 squares_x = grid->grid_width() / 2, squares_z = grid->grid_height() / 2;
    const auto middle = [](osc::u32 square) { return static_cast<osc::f32>(square) * 2.f + 1.f; };
    for (osc::u32 gz = 5; gz + 5 < squares_z &&
                         (water_x < 0 || land_x < 0); ++gz) {
        for (osc::u32 gx = 5; gx + 5 < squares_x &&
                             (water_x < 0 || land_x < 0); ++gx) {
            auto cell = grid->site_cell(gx, gz);
            // Water beside land.
            if (water_x < 0 && cell == osc::map::CellPassability::Water) {
                for (int dz = -2; dz <= 2 && water_x < 0; ++dz) {
                    for (int dx = -2; dx <= 2 && water_x < 0; ++dx) {
                        osc::u32 nx = static_cast<osc::u32>(
                            static_cast<int>(gx) + dx);
                        osc::u32 nz = static_cast<osc::u32>(
                            static_cast<int>(gz) + dz);
                        if (nx >= 5 && nz >= 5 &&
                            nx + 5 < squares_x &&
                            nz + 5 < squares_z &&
                            grid->site_cell(nx, nz) ==
                                osc::map::CellPassability::Passable) {
                            water_x = middle(gx), water_z = middle(gz);
                            water_acu_x = middle(nx), water_acu_z = middle(nz);
                        }
                    }
                }
            }
            // Open land.
            if (land_x < 0 && cell == osc::map::CellPassability::Passable) {
                bool open = true;
                for (osc::u32 z2 = (gz > 2 ? gz - 2 : 0);
                     z2 <= gz + 2 && open; ++z2)
                    for (osc::u32 x2 = (gx > 2 ? gx - 2 : 0);
                         x2 <= gx + 2 && open; ++x2)
                        if (grid->site_cell(x2, z2) !=
                            osc::map::CellPassability::Passable)
                            open = false;
                if (open) land_x = middle(gx), land_z = middle(gz);
            }
        }
    }

    // -- can_build_at by itself --
    if (water_x >= 0) {
        bool can = sim_state->can_build_at("ueb1101", water_x, water_z);
        if (!can)
            spdlog::info("[PASS] B23.1: can_build_at REFUSES land pgen on "
                         "water at ({:.0f},{:.0f})", water_x, water_z);
        else {
            spdlog::error("[FAIL] B23.1: can_build_at ALLOWED land pgen on "
                          "water");
            b23_fail++;
        }
    } else
        spdlog::info("[SKIP] B23.1: no water cells on this map");

    if (land_x >= 0) {
        bool can = sim_state->can_build_at("ueb1101", land_x, land_z);
        if (can)
            spdlog::info("[PASS] B23.2: can_build_at ACCEPTS land pgen on "
                         "land at ({:.0f},{:.0f})", land_x, land_z);
        else {
            spdlog::error("[FAIL] B23.2: can_build_at REFUSED land pgen on "
                          "valid land");
            b23_fail++;
        }
    } else {
        spdlog::error("[FAIL] B23.2: no open land found on this map");
        b23_fail++;
    }

    // -- By orders --
    if (water_x >= 0 && water_acu_x >= 0 && land_x >= 0) {
        // One commander at the water and one on land, so that one's order does not hold up the
        // other's.
        const bool acu_ok =
            ask(gL, script::gate_put_unit, "__osc_b23_acu_w", "uel0001", 1, water_acu_x, water_acu_z).id() &&
            ask(gL, script::gate_put_unit, "__osc_b23_acu_l", "uel0001", 1, land_x, land_z).id();

        if (!acu_ok) {
            spdlog::error("[FAIL] B23: could not create builder ACUs");
            b23_fail++;
        } else {
            sim_state->tick(); // let the ACUs settle

            // B23.3: on the water, within reach.
            int before = count_bp("ueb1101");
            ask(gL, script::gate_build_at, "__osc_b23_acu_w", "ueb1101", water_x, water_z).logged("b23");
            for (int i = 0; i < 10; ++i) sim_state->tick();
            int after = count_bp("ueb1101");
            if (after == before) {
                spdlog::info("[PASS] B23.3: sim REFUSED build on water "
                             "(ueb1101: {} → {})", before, after);
            } else {
                spdlog::error("[FAIL] B23.3: sim created ueb1101 on water "
                              "({} → {})", before, after);
                b23_fail++;
            }

            // B23.4: on land, 3 ogrids from the commander.
            osc::f32 build_x = land_x + 3.0f;
            osc::f32 build_z = land_z;
            before = count_bp("ueb1101");
            ask(gL, script::gate_build_at, "__osc_b23_acu_l", "ueb1101", build_x, build_z).logged("b23");
            for (int i = 0; i < 30; ++i) sim_state->tick();
            after = count_bp("ueb1101");
            if (after > before) {
                spdlog::info("[PASS] B23.4: sim ACCEPTED build on land "
                             "(ueb1101: {} → {})", before, after);
            } else {
                spdlog::error("[FAIL] B23.4: sim refused valid land build "
                              "(ueb1101: {} → {})", before, after);
                b23_fail++;
            }

            // B23.5: on top of what has just been built. Its orders are cleared first, so only
            // can_build_at can refuse.
            sim_lua_state->do_string(
                "if __osc_b23_acu_l then "
                "IssueClearCommands({__osc_b23_acu_l}) end");
            for (int i = 0; i < 3; ++i) sim_state->tick();

            before = count_bp("ueb1101");
            ask(gL, script::gate_build_at, "__osc_b23_acu_l", "ueb1101", build_x, build_z).logged("b23");
            for (int i = 0; i < 30; ++i) sim_state->tick();
            after = count_bp("ueb1101");
            if (after == before) {
                spdlog::info("[PASS] B23.5: sim REFUSED double-stack "
                             "(ueb1101: {} → {})", before, after);
            } else {
                spdlog::error("[FAIL] B23.5: sim allowed double-stack "
                              "(ueb1101: {} → {})", before, after);
                b23_fail++;
            }

            sim_lua_state->do_string(
                "if __osc_b23_acu_w then __osc_b23_acu_w:Destroy() end\n"
                "if __osc_b23_acu_l then __osc_b23_acu_l:Destroy() end\n"
                "__osc_b23_acu_w = nil\n"
                "__osc_b23_acu_l = nil\n");
        }
    } else if (water_x < 0) {
        spdlog::info("[SKIP] B23.3: no water cells on this map");
    } else {
        spdlog::error("[FAIL] B23: missing test positions");
        b23_fail++;
    }

    spdlog::info("=== B23/B24 gate: {} ===",
                 b23_fail == 0 ? "all checks passed" : "FAILURES");
    if (b23_fail > 0) return 1;
    return 0;  // fell off the end: main() carries on
}

/// A building levels the ground and lays its tarmac. The tarmac only comes when it is built
/// (OnStartBuild, OnStartBeingBuilt), so these are built and not created.
/// A every corner within GetSkirtRect() is where the script puts it, and two ogrids outside
/// nothing has moved;
/// B TarmacBag has a decal, and there is one at that place among the effects.
int run_tarmac_gate(const osc::BootContext& ctx) {
    auto& sim_lua_state = ctx.sim_lua_state;
    auto& sim_state = ctx.sim_state;
    if (!sim_lua_state || !sim_state || !sim_state->terrain()) {
        spdlog::error("[FAIL] tarmac: no sim/terrain");
        return 1;
    }
    auto* terrain = sim_state->terrain();
    lua_State* gL = sim_lua_state->raw();

    // Six UEF buildings that have both in both games and need no deposit.
    const char* kBuilder = "uel0105"; // T1 UEF engineer: a player's own path
    const char* kSubjects[] = {"ueb0101", "ueb0102", "ueb1101",
                               "ueb1105", "ueb1106", "ueb3101"};
    const int kNumSubjects =
        static_cast<int>(sizeof(kSubjects) / sizeof(kSubjects[0]));

    const auto num = [&](const char* chunk) -> double {
        if (!sim_lua_state->do_string(chunk)) { lua_settop(gL, 0); return -1; }
        const double v = lua_isnumber(gL, -1) ? lua_tonumber(gL, -1) : -1;
        lua_settop(gL, 0);
        return v;
    };
    const auto str = [&](const char* chunk) -> std::string {
        if (!sim_lua_state->do_string(chunk)) { lua_settop(gL, 0); return ""; }
        const std::string v = lua_isstring(gL, -1) ? lua_tostring(gL, -1) : "";
        lua_settop(gL, 0);
        return v;
    };

    // Counted among the effects, because the script's bag may be full without them.
    const auto decal_count = [&]() -> int {
        int n = 0;
        for (const auto& fx : sim_state->effect_registry().all())
            if (fx && !fx->destroyed() &&
                fx->type() == osc::sim::EffectType::DECAL)
                ++n;
        return n;
    };

    // On a slope, dry, and not so steep that the engineer refuses.
    const osc::f32 water =
        terrain->has_water() ? terrain->water_elevation() : -1.0e30f;
    const osc::u32 mw = terrain->map_width(), mh = terrain->map_height();
    struct Site { double x, z, dev; };
    std::vector<Site> sites;
    for (osc::u32 cz = 24; cz + 24 < mh &&
                           static_cast<int>(sites.size()) < kNumSubjects;
         cz += 3) {
        for (osc::u32 cx = 24; cx + 24 < mw &&
                               static_cast<int>(sites.size()) < kNumSubjects;
             cx += 3) {
            const osc::f32 hc = terrain->get_terrain_height(
                static_cast<osc::f32>(cx), static_cast<osc::f32>(cz));
            if (hc <= water + 1.0f) continue;
            osc::f32 dev = 0;    // over the widest skirt any subject has
            osc::f32 near = 0;   // over the SMALLEST (a 1x1 mex's 3x3 rect)
            bool land = true;
            const auto h_at = [&](int dx, int dz) {
                return terrain->get_terrain_height(
                    static_cast<osc::f32>(static_cast<int>(cx) + dx),
                    static_cast<osc::f32>(static_cast<int>(cz) + dz));
            };
            for (int dz = -6; dz <= 6 && land; ++dz)
                for (int dx = -6; dx <= 6 && land; ++dx) {
                    const osc::f32 h = h_at(dx, dz);
                    if (h <= water + 1.0f) { land = false; break; }
                    dev = std::max(dev, std::fabs(h - hc));
                    if (dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1)
                        near = std::max(near, std::fabs(h - hc));
                }
            // Steep enough right where the smallest skirt is. `bend` is how far that ground is
            // from the surface through its own corners, for FAF's way of levelling.
            osc::f32 bend = 0;
            for (int dz = -1; dz <= 1 && land; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const osc::f32 fx = 0.5f * (dx + 1), fz = 0.5f * (dz + 1);
                    const osc::f32 through =
                        (h_at(-1, -1) * (1 - fx) + h_at(1, -1) * fx) * (1 - fz) +
                        (h_at(-1, 1) * (1 - fx) + h_at(1, 1) * fx) * fz;
                    bend = std::max(bend, std::fabs(h_at(dx, dz) - through));
                }
            if (!land || dev < 0.5f || dev > 4.0f || near < 0.3f || bend < 0.05f) continue;
            bool far_enough = true;
            // Another army's commander would shoot at a builder it can reach.
            for (size_t army = 1; army < sim_state->army_count(); ++army) {
                const auto start = sim_state->army_at(army)->start_position();
                if (std::hypot(start.x - static_cast<osc::f32>(cx),
                               start.z - static_cast<osc::f32>(cz)) < 80.0f)
                    far_enough = false;
            }
            for (const auto& s : sites)
                if (std::fabs(s.x - static_cast<double>(cx)) < 30 &&
                    std::fabs(s.z - static_cast<double>(cz)) < 30)
                    far_enough = false;
            if (!far_enough) continue;
            // Ground that is even enough to build on and to get there.
            const auto open = [&](const char* bp, osc::u32 off) {
                return sim_state->can_build_at(bp, static_cast<osc::f32>(cx + off),
                                               static_cast<osc::f32>(cz + off));
            };
            if (!open(kSubjects[sites.size()], 0) || !open("ueb1101", 6) ||
                !open("ueb1101", 10) || !open("ueb1101", 14))
                continue;
            sites.push_back({static_cast<double>(cx), static_cast<double>(cz),
                             static_cast<double>(dev)});
        }
    }
    if (static_cast<int>(sites.size()) < kNumSubjects) {
        // Without slopes the test says nothing, so it fails.
        spdlog::error("[FAIL] tarmac: only {} sloped dry sites on this map "
                      "({}x{}), need {} — the gate has no denominator here",
                      sites.size(), mw, mh, kNumSubjects);
        return 1;
    }

    int built = 0;      // THE DENOMINATOR: structures that really came into being
    int levelled = 0;   // A
    int outside_ok = 0; // A, second arm
    int bagged = 0;     // B, Lua's own record
    int engine_decals = 0; // B, the engine's record
    int refused = 0;    // excluded, and counted so the exclusion is visible

    for (int i = 0; i < kNumSubjects; ++i) {
        const char* bp = kSubjects[i];
        const double sx = sites[i].x, sz = sites[i].z;
        // Off the place, so that it does not stand on it.
        const double bx = sx + 14.0, bz = sz + 14.0;

        const std::string setup_r = ask(gL, script::gate_tarmac_build, kBuilder, bx, bz, bp, sx, sz).text();
        if (setup_r != "ok") {
            spdlog::warn("[tarmac] {}: setup returned '{}' — excluded",
                         bp, setup_r);
            ++refused;
            continue;
        }

        // The heights before, with room around.
        const int W = 16;
        const int gx_lo = static_cast<int>(sx) - W;
        const int gz_lo = static_cast<int>(sz) - W;
        std::vector<osc::f32> pre(static_cast<size_t>(2 * W + 1) * (2 * W + 1));
        for (int gz = 0; gz <= 2 * W; ++gz)
            for (int gx = 0; gx <= 2 * W; ++gx)
                pre[static_cast<size_t>(gz) * (2 * W + 1) + gx] =
                    terrain->get_terrain_height(
                        static_cast<osc::f32>(gx_lo + gx),
                        static_cast<osc::f32>(gz_lo + gz));

        const int decals_before = decal_count();

        // Both happen when it is begun, so it need not be finished.
        bool got = false;
        for (int t = 0; t < 900 && !got; ++t) {
            sim_state->tick();
            got = num("if __osc_tm_sub then return 1 else return 0 end") > 0;
        }
        if (!got) {
            std::string why = "nothing refuses it";
            sim_state->can_build_at(bp, static_cast<osc::f32>(sx), static_cast<osc::f32>(sz),
                                    0, -1, &why);
            const std::string at = str(
                "if __osc_tm_b:IsDead() then return 'dead' end\n"
                "local x,y,z = unpack(__osc_tm_b:GetPosition())\n"
                "return string.format('%.1f,%.1f with %d orders', x, z, "
                "table.getn(__osc_tm_b:GetCommandQueue()))");
            spdlog::warn("[tarmac] {}: the builder never started it in 900 "
                         "ticks — excluded from the denominator (site {:.0f},{:.0f}: {}, "
                         "builder from {:.0f},{:.0f} is at {})", bp, sx, sz, why, bx, bz, at);
            ++refused;
            continue;
        }
        for (int t = 0; t < 5; ++t) sim_state->tick();
        ++built;

        const double uy = num("local x,y,z = unpack(__osc_tm_sub:GetPosition()) "
                              "return y");
        const double rx0 = num("local a,b,c,d = __osc_tm_sub:GetSkirtRect() return a");
        const double rz0 = num("local a,b,c,d = __osc_tm_sub:GetSkirtRect() return b");
        const double rx1 = num("local a,b,c,d = __osc_tm_sub:GetSkirtRect() return c");
        const double rz1 = num("local a,b,c,d = __osc_tm_sub:GetSkirtRect() return d");

        // -- A --
        const int ix0 = static_cast<int>(std::ceil(rx0));
        const int iz0 = static_cast<int>(std::ceil(rz0));
        const int ix1 = static_cast<int>(std::floor(rx1));
        const int iz1 = static_cast<int>(std::floor(rz1));
        // Vanilla levels it, and FAF makes a surface through its four corners. Level ground is
        // a case of that too, so this is what is asked, and that the inside has moved.
        int inside_n = 0, on_surface = 0, moved = 0, work = 0;
        osc::f32 pre_dev = 0;
        const osc::f32 quant = 2.0f / 128.0f + 1.0e-4f;
        const auto pre_at = [&](int gx, int gz) -> osc::f32 {
            const int px = gx - gx_lo, pz = gz - gz_lo;
            if (px < 0 || pz < 0 || px > 2 * W || pz > 2 * W) return 0.0f;
            return pre[static_cast<size_t>(pz) * (2 * W + 1) + px];
        };
        const auto post_at = [&](int gx, int gz) {
            return terrain->get_terrain_height(static_cast<osc::f32>(gx),
                                               static_cast<osc::f32>(gz));
        };
        const auto bilinear = [](osc::f32 h00, osc::f32 h10, osc::f32 h01,
                                 osc::f32 h11, int i, int j, int w, int h) {
            const osc::f32 fx = w > 0 ? static_cast<osc::f32>(i) / w : 0.0f;
            const osc::f32 fz = h > 0 ? static_cast<osc::f32>(j) / h : 0.0f;
            return h00 * (1 - fx) * (1 - fz) + h10 * fx * (1 - fz) +
                   h01 * (1 - fx) * fz + h11 * fx * fz;
        };
        const int rw = ix1 - ix0, rh = iz1 - iz0;
        const osc::f32 q00 = post_at(ix0, iz0), q10 = post_at(ix1, iz0);
        const osc::f32 q01 = post_at(ix0, iz1), q11 = post_at(ix1, iz1);
        for (int j = 0; j <= rh; ++j)
            for (int i = 0; i <= rw; ++i) {
                const int gx = ix0 + i, gz = iz0 + j;
                const int px = gx - gx_lo, pz = gz - gz_lo;
                if (px < 0 || pz < 0 || px > 2 * W || pz > 2 * W) continue;
                ++inside_n;
                // How far the ground was from where it is now.
                const osc::f32 want =
                    bilinear(q00, q10, q01, q11, i, j, rw, rh);
                const osc::f32 gap = std::fabs(pre_at(gx, gz) - want);
                pre_dev = std::max(pre_dev, gap);
                if (gap > quant) ++work;   // this vertex HAD to be rewritten
                const osc::f32 h = post_at(gx, gz);
                if (std::fabs(h - want) <= quant) ++on_surface;
                if (h != pre_at(gx, gz)) ++moved;
            }
        // At least one corner was off by more than a step of the height map, and has moved. No
        // fixed distance: on a small skirt there is little to do.
        const bool has_denominator = inside_n > 0 && work >= 1;
        const bool a_ok =
            has_denominator && on_surface == inside_n && moved > 0;
        const int inside_level = on_surface;
        if (a_ok) ++levelled;

        int out_n = 0, out_same = 0;
        for (int gz = iz0 - 2; gz <= iz1 + 2; ++gz)
            for (int gx = ix0 - 2; gx <= ix1 + 2; ++gx) {
                if (gx >= ix0 - 1 && gx <= ix1 + 1 &&
                    gz >= iz0 - 1 && gz <= iz1 + 1) continue;
                const int px = gx - gx_lo, pz = gz - gz_lo;
                if (px < 0 || pz < 0 || px > 2 * W || pz > 2 * W) continue;
                ++out_n;
                if (terrain->get_terrain_height(static_cast<osc::f32>(gx),
                                                static_cast<osc::f32>(gz)) ==
                    pre[static_cast<size_t>(pz) * (2 * W + 1) + px])
                    ++out_same;
            }
        if (out_n > 0 && out_same == out_n) ++outside_ok;

        // -- B --
        const double bag = num(
            "if not __osc_tm_sub.TarmacBag then return 0 end "
            "if not __osc_tm_sub.TarmacBag.Decals then return 0 end "
            "return table.getn(__osc_tm_sub.TarmacBag.Decals)");
        const int decals_after = decal_count();
        const int made = decals_after - decals_before;
        int in_footprint = 0;
        for (const auto& fx : sim_state->effect_registry().all()) {
            if (!fx || fx->destroyed()) continue;
            if (fx->type() != osc::sim::EffectType::DECAL) continue;
            if (fx->offset_x() >= rx0 - 1 && fx->offset_x() <= rx1 + 1 &&
                fx->offset_z() >= rz0 - 1 && fx->offset_z() <= rz1 + 1)
                ++in_footprint;
        }
        if (bag >= 1) ++bagged;
        if (made >= 1 && in_footprint >= 1) ++engine_decals;

        spdlog::info("[tarmac] {}: skirt ({:.1f},{:.1f})-({:.1f},{:.1f}) "
                     "Y={:.3f} preDev={:.3f} | A onSurface {}/{} work {} "
                     "moved {} outside {}/{} cornerSpan {:.3f} | "
                     "B TarmacBag={} engineDecals={} inFootprint={}",
                     bp, rx0, rz0, rx1, rz1, uy, pre_dev, inside_level,
                     inside_n, work, moved, out_same, out_n,
                     std::max(std::max(q00, q10), std::max(q01, q11)) -
                         std::min(std::min(q00, q10), std::min(q01, q11)),
                     static_cast<int>(bag), made, in_footprint);
        if (!has_denominator)
            spdlog::warn("[tarmac] {}: not one vertex under this structure was "
                         "off the flattened surface before the create (preDev "
                         "{:.3f}) — its A arm had no work to observe and is "
                         "counted as a failure, not a skip", bp, pre_dev);
        if (has_denominator && moved == 0)
            spdlog::warn("[tarmac] {}: not one vertex under this structure "
                         "moved — the flatten did nothing", bp);

        sim_lua_state->do_string("__osc_tm_sub = nil return 1");
        lua_settop(gL, 0);
    }

    spdlog::info("[tarmac] population: {} of {} subjects were actually built "
                 "({} excluded)", built, kNumSubjects, refused);
    // No semicolons in these lines: CMake would split them there.
    spdlog::info("[tarmac] A FLATTEN: {} of {} structures flattened their "
                 "skirt | {} of {} left the ground outside it untouched",
                 levelled, built, outside_ok, built);
    spdlog::info("[tarmac] B TARMAC: {} of {} structures carry a TarmacBag "
                 "decal | {} of {} produced an engine DECAL record inside "
                 "the footprint", bagged, built, engine_decals, built);

    int failures = 0;
    if (built < kNumSubjects) {
        spdlog::error("[FAIL] tarmac: only {} of {} subjects were built — "
                      "the population is short and every ratio below is "
                      "measured over less than it claims", built,
                      kNumSubjects);
        failures++;
    }
    if (built == 0 || levelled != built) {
        spdlog::error("[FAIL] tarmac A: {} of {} structures flattened their "
                      "skirt rect onto the bilinear surface through its own "
                      "corners", levelled, built);
        failures++;
    }
    if (built == 0 || outside_ok != built) {
        spdlog::error("[FAIL] tarmac A: {} of {} structures left the ground "
                      "outside the rect untouched", outside_ok, built);
        failures++;
    }
    if (built == 0 || bagged != built) {
        spdlog::error("[FAIL] tarmac B: {} of {} structures carry a TarmacBag "
                      "decal — the shipped CreateTarmac did not run or found "
                      "no Display.Tarmacs", bagged, built);
        failures++;
    }
    if (built == 0 || engine_decals != built) {
        spdlog::error("[FAIL] tarmac B: {} of {} structures produced an "
                      "engine DECAL record under their footprint — the Lua "
                      "asked for a texture patch and the engine did not "
                      "record one", engine_decals, built);
        failures++;
    }

    if (failures == 0) spdlog::info("[PASS] tarmac gate");
    else spdlog::info("[FAIL] tarmac gate ({} failure(s))", failures);
    return failures == 0 ? 0 : 1;
}

} // namespace osc::diagnostics
