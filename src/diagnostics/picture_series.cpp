#include "diagnostics/picture_series.hpp"

#include "audio/sound_manager.hpp"
#include "boot_context.hpp"
#include "config/command_line.hpp"
#include "diagnostics/skirmish.hpp"
#include "renderer/frame_capture.hpp"
#include "renderer/renderer.hpp"
#include "sim/entity_registry.hpp"
#include "sim/sim_state.hpp"
#include "ui/ui_control.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <spdlog/spdlog.h>
#include <utility>

extern "C" {
#include <lua.h>
}

namespace osc::diagnostics {

PictureSeries::PictureSeries(const BootContext& ctx, renderer::Renderer& renderer,
                             const cli::CommandLine& args)
    : renderer(renderer), sim_state(ctx.sim_state), sim_lua_state(ctx.sim_lua_state),
      capture_frames(args.list("--capture-frames")), capture_dir(args.text("--capture-dir", "capture")),
      capture_unit_kill_frame(args.integer("--capture-unit-kill-frame", -1)) {
    std::sort(capture_frames.begin(), capture_frames.end());
}

void PictureSeries::open(const cli::CommandLine& args) {
    if (!capture_frames.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(capture_dir, ec);
        if (ec) {
            spdlog::error("[capture] cannot create {}: {}",
                          capture_dir, ec.message());
        }
        const std::string mpath = capture_dir + "/manifest.tsv";
        capture_manifest = std::fopen(mpath.c_str(), "w");
        if (capture_manifest) {
            std::fprintf(capture_manifest,
                         "# frame\twidth\theight\tblack_fraction\tsignature\tpng\n");
            std::fflush(capture_manifest);
        } else {
            spdlog::error("[capture] cannot open {} for writing", mpath);
        }
        std::string want;
        for (int f : capture_frames)
            want += (want.empty() ? "" : ",") + std::to_string(f);
        spdlog::info("[capture] armed for frame(s) {} into {} — the "
                     "window must stay open until the last one",
                     want, capture_dir);
    }
    if (args.has("--audio-voice-probe")) {
        const std::string vpath = capture_dir + "/voices.tsv";
        voice_probe_file = std::fopen(vpath.c_str(), "w");
        if (voice_probe_file) {
            std::fprintf(voice_probe_file,
                         "# frame\tcamera_distance\tactive_voices\taudible_voices\n");
            spdlog::info("[audio-voice-probe] logging voice counts to {}",
                         vpath);
        } else {
            spdlog::error("[audio-voice-probe] cannot open {} for writing",
                          vpath);
        }
    }
}

void PictureSeries::probe_voices(long frame_index) {
    if (voice_probe_file && sim_state && sim_state->sound_manager()) {
        auto* sm = sim_state->sound_manager();
        std::fprintf(voice_probe_file, "%ld\t%.1f\t%zu\t%zu\n",
                     frame_index, renderer.camera().distance(),
                     sm->active_voice_count(),
                     sm->audible_voice_count());
        std::fflush(voice_probe_file);
    }
}

void PictureSeries::take(long frame_index) {
    while (next_capture < capture_frames.size() &&
           capture_frames[next_capture] <= frame_index) {
        const int want = capture_frames[next_capture++];
        std::vector<osc::u8> rgba;
        osc::u32 cw = 0, ch = 0;
        if (!renderer.capture_frame(rgba, cw, ch)) {
            spdlog::error("[capture] frame {} FAILED", want);
            continue;
        }
        const std::string png =
            capture_dir + "/frame_" + std::to_string(want) + ".png";
        const double black = osc::renderer::black_fraction(rgba);
        const std::string sig =
            osc::renderer::frame_signature(rgba, cw, ch);
        osc::renderer::write_png(png, rgba, cw, ch);
        if (capture_manifest) {
            std::fprintf(capture_manifest, "%d\t%u\t%u\t%.6f\t%s\t%s\n",
                         want, cw, ch, black, sig.c_str(),
                         png.c_str());
            std::fflush(capture_manifest);
        }
        // How much of it is black shows at once whether anything was drawn.
        spdlog::info("[capture] frame {} {}x{} black={:.1f}% -> {}",
                     want, cw, ch, black * 100.0, png);
        // The zoom at this frame; with --camera-target-dist it is on its way.
        {
            const auto& ccam = renderer.camera();
            constexpr osc::f32 RAD2DEG = 57.29577951f;
            spdlog::info(
                "[capture] zoom-curve frame={} zoom={:.5f} "
                "max_zoom={:.5f} t={:.6f} pitch_deg={:.5f} "
                "fov_deg={:.5f}",
                want, ccam.distance(), ccam.max_zoom(),
                ccam.zoom_fraction(), ccam.pitch() * RAD2DEG,
                ccam.zoom_fov() * RAD2DEG);
        }
        {
            const auto& fit = renderer.shadow_fit_stats();
            spdlog::info(
                "[capture] shadow-fit frame={} zoom={:.5f} "
                "world=({:.4f},{:.4f},{:.4f})..({:.4f},{:.4f},{:.4f}) "
                "light=({:.4f},{:.4f},{:.4f})..({:.4f},{:.4f},{:.4f}) "
                "cells={}",
                want, fit.zoom, fit.world_lo[0], fit.world_lo[1],
                fit.world_lo[2], fit.world_hi[0], fit.world_hi[1],
                fit.world_hi[2], fit.light_lo[0], fit.light_lo[1],
                fit.light_lo[2], fit.light_hi[0], fit.light_hi[1],
                fit.light_hi[2], fit.accepted_cells);
        }
        // How much was drawn for the reflection in the water. It is only made when
        // there are units.
        static const bool digests = std::getenv("OSC_CAPTURE_SYNC") != nullptr;
        if (digests && sim_state)
            spdlog::info("[capture] {}",
                         sync_digest_line(*sim_state, sim_state->tick_count()));
        {
            const auto& drawn = renderer.unit_draw_stats();
            spdlog::info("[capture] drawn units={} props={} projectiles={} others={} icons={} "
                         "too_far={} groups={} triangles={}",
                         drawn.units, drawn.props, drawn.projectiles, drawn.presentation_meshes,
                         renderer.strategic_icon_count(), drawn.culled_lod, drawn.mesh_groups,
                         drawn.triangles);
        }
        spdlog::info("[capture] reflection_draws={}",
                     renderer.reflection_draw_count());
        spdlog::info("[capture] shoreline_draw_vertices={}",
                     renderer.shoreline_draw_vertex_count());
        spdlog::info(
            "[capture] map_paint primitives={} segments={}",
            renderer.overlay_renderer().map_paint_primitives().size(),
            renderer.overlay_renderer().map_paint_segments().size());
        spdlog::info(
            "[capture] decal_submitted type1={} type4={} type6={} type8={}",
            renderer.submitted_decal_count(1),
            renderer.submitted_decal_count(4),
            renderer.submitted_decal_count(6),
            renderer.submitted_decal_count(8));
        // The decals that scripts have made, apart from those of the map.
        {
            const auto& rdc = renderer.runtime_decal_census();
            spdlog::info(
                "[capture] runtime_decals records={} normalOnly={} "
                "undrawable={} drawable={} noGeometry={} "
                "textureMissing={} stored={} postScene={} "
                "submitted={} postSceneSubmitted={} rebuilds={} "
                "rebuildUs={}",
                rdc.records, rdc.normal_only, rdc.undrawable,
                rdc.drawable, rdc.no_geometry, rdc.texture_missing,
                rdc.stored, rdc.post_scene, rdc.submitted,
                rdc.post_scene_submitted, rdc.rebuilds,
                rdc.rebuild_us);
        }
        // How often the ground has changed, and how many corners.
        spdlog::info(
            "[capture] terrain_refresh events={} count={} vertices={}",
            renderer.terrain_revision_events(),
            renderer.terrain_refresh_count(),
            renderer.terrain_refresh_vertices());
        // The ground in triangles, as the camera and the light have it, and what lies
        // under the marks once more.
        {
            const auto& ground = renderer.ground();
            const osc::u32 each = osc::renderer::GroundDetail::TRIANGLES;
            const osc::u32 seen = ground.seen().count;
            const osc::u32 lit = ground.lit().count;
            spdlog::info("[capture] ground seen={} lit={} marks={} "
                         "triangles",
                         seen * each, lit * each,
                         ground.under_marks() * each / 4);
        }
        // Which effects still make something and which are only fading.
        renderer.log_effect_capture_stats();
        // How many meshes were not found.
        spdlog::info("[capture] mesh_unresolved={}",
                     renderer.mesh_cache().unresolved_count());
        // And which, all of them.
        {
            const auto& ids = renderer.mesh_cache().unresolved_ids();
            std::vector<std::string> sorted(ids.begin(), ids.end());
            std::sort(sorted.begin(), sorted.end());
            std::string joined;
            for (const auto& id : sorted) {
                if (!joined.empty()) joined += ",";
                joined += id;
            }
            spdlog::info("[capture] mesh_unresolved_ids={}", joined);
        }
        spdlog::info("[capture] mesh_materials={}",
                     renderer.mesh_material_census());
        spdlog::info("[capture] mesh_unimplemented_instances={}",
                     renderer.unimplemented_mesh_instance_count());
        if (std::getenv("OSC_FOW_CENSUS_BP")) {
            const auto& c = renderer.fow_submission_census();
            spdlog::info(
                "[FOW-CENSUS] bp={} total={} own_allied={} enemies={} "
                "enemy_intel={} submitted={} culled_fow={} "
                "culled_other={}",
                c.blueprint, c.total, c.own_or_allied, c.enemies,
                c.enemies_with_intel, c.submitted, c.culled_fow,
                c.culled_other);
            spdlog::info(
                "[FOW-CENSUS] vision_circles={}/{} radius={:.3f}..{:.3f}",
                renderer.vision_circle_count(),
                renderer.vision_source_count(),
                renderer.vision_min_radius(),
                renderer.vision_max_radius());
        }
    }
}

void PictureSeries::kill_subject(long frame_index) {
    if (!capture_subject_killed && capture_unit_kill_frame >= 0 &&
        frame_index == capture_unit_kill_frame && sim_lua_state) {
        capture_subject_killed = true;
        lua_State* kL = sim_lua_state->raw();
        lua_getglobal(kL, "__osc_capture_subject");
        if (lua_istable(kL, -1)) {
            lua_pushstring(kL, "Kill");
            lua_gettable(kL, -2);
            if (lua_isfunction(kL, -1)) {
                lua_pushvalue(kL, -2); // self
                if (lua_pcall(kL, 1, 0, 0) == 0) {
                    spdlog::info("[capture] subject Kill()ed at "
                                 "frame {}", frame_index);
                } else {
                    spdlog::error("[capture] subject Kill() raised: "
                                  "{}",
                                  lua_tostring(kL, -1)
                                      ? lua_tostring(kL, -1)
                                      : "unknown error");
                    lua_pop(kL, 1);
                }
            } else {
                lua_pop(kL, 1); // non-function
                spdlog::error("[capture] subject has no Kill method");
            }
        } else {
            spdlog::error("[capture] --capture-unit-kill-frame set "
                          "but no subject was kept (was "
                          "--capture-unit given?)");
        }
        lua_pop(kL, 1); // subject / nil
    }
}

bool PictureSeries::all_taken() {
    if (!capture_frames.empty() &&
        next_capture >= capture_frames.size()) {
        spdlog::info("[capture] all {} frame(s) captured; exiting",
                     capture_frames.size());
        if (capture_manifest) std::fclose(capture_manifest);
        capture_manifest = nullptr;
        if (voice_probe_file) {
            std::fclose(voice_probe_file);
            voice_probe_file = nullptr;
        }
        return true;
    }
    return false;
}

void PictureSeries::say_what_is_next(long frame_index) const {
    if (!capture_frames.empty() && (frame_index % 60) == 0) {
        // So that one can see that it goes on.
        spdlog::info("[capture] frame {} of {} — waiting for {}",
                     frame_index, capture_frames.back(),
                     capture_frames[next_capture]);
    }
}

bool PictureSeries::close(long frame_index) {
    const bool all_captured = next_capture >= capture_frames.size();
    if (capture_manifest) {
        spdlog::error("[capture] window closed after {} frame(s) with "
                     "{} of {} capture(s) still pending — the run has "
                     "to reach frame {}",
                     frame_index, capture_frames.size() - next_capture,
                     capture_frames.size(), capture_frames.back());
        std::fclose(capture_manifest);
        capture_manifest = nullptr;
    }
    if (voice_probe_file) {
        // Which sounds they were.
        if (sim_state && sim_state->sound_manager()) {
            for (const auto& [key, n] :
                 sim_state->sound_manager()->audible_voice_histogram()) {
                spdlog::info("[audio-voice-probe] audible {}\t{}", n, key);
            }
        }
        std::fclose(voice_probe_file);
        voice_probe_file = nullptr;
    }
    return all_captured;
}

CaptureCamera::CaptureCamera(const BootContext& ctx, renderer::Renderer& renderer,
                             const cli::CommandLine& args)
    : renderer(renderer), sim_state(ctx.sim_state), sim_lua_state(ctx.sim_lua_state),
      cam_x(static_cast<f32>(args.number("--camera-x", NAN))),
      cam_z(static_cast<f32>(args.number("--camera-z", NAN))),
      cam_dist(static_cast<f32>(args.number("--camera-dist", NAN))),
      cam_yaw(static_cast<f32>(args.number("--camera-yaw", NAN))),
      cam_pitch(static_cast<f32>(args.number("--camera-pitch", NAN))),
      cam_target_dist(static_cast<f32>(args.number("--camera-target-dist", NAN))),
      cam_fov(static_cast<f32>(args.number("--camera-fov", NAN))),
      cam_pan_x(static_cast<f32>(args.number("--camera-pan-x", NAN))),
      cam_pan_z(static_cast<f32>(args.number("--camera-pan-z", NAN))),
      cam_pan_frame(args.integer("--camera-pan-frame", -1)) {}

void CaptureCamera::pan(long frame_index) {
    const bool scripted_pan_now =
        cam_pan_frame < 0 || frame_index + 1 == cam_pan_frame;
    if (camera_placed && scripted_pan_now &&
        (!std::isnan(cam_pan_x) || !std::isnan(cam_pan_z))) {
        auto& cam = renderer.camera();
        cam.set_target(
            cam.target_x() + (std::isnan(cam_pan_x) ? 0.0f : cam_pan_x),
            cam.target_z() + (std::isnan(cam_pan_z) ? 0.0f : cam_pan_z));
    }
}

void CaptureCamera::place() {
    if (!camera_placed && sim_state) {
        camera_placed = true;

        // OSC_STAGE_LUA: a piece of Lua that runs once in the simulation's state, to
        // put something in front of the camera.
        if (const char* stage = std::getenv("OSC_STAGE_LUA")) {
            if (sim_lua_state) {
                auto r = sim_lua_state->do_string(stage);
                if (!r)
                    spdlog::error("[stage] OSC_STAGE_LUA raised: {}",
                                  r.error().message);
                else
                    spdlog::info("[stage] OSC_STAGE_LUA ran ({} chars)",
                                 std::strlen(stage));
                lua_settop(sim_lua_state->raw(), 0);
            } else {
                spdlog::error("[stage] OSC_STAGE_LUA set but this boot "
                              "has no sim Lua state");
            }
        }

        auto& cam = renderer.camera();
        if (!std::isnan(cam_x) || !std::isnan(cam_z)) {
            cam.set_target(std::isnan(cam_x) ? cam.target_x() : cam_x,
                           std::isnan(cam_z) ? cam.target_z() : cam_z);
        }
        if (!std::isnan(cam_dist))  cam.set_distance(cam_dist);
        if (!std::isnan(cam_target_dist))
            cam.set_target_distance(cam_target_dist);
        if (!std::isnan(cam_yaw))   cam.set_yaw(cam_yaw);
        if (!std::isnan(cam_pitch)) cam.set_pitch(cam_pitch);
        if (!std::isnan(cam_fov))   cam.set_fov(cam_fov);
        if (!std::isnan(cam_target_dist)) cam.hold_still();
        if (!std::isnan(cam_x) || !std::isnan(cam_z) ||
            !std::isnan(cam_dist) || !std::isnan(cam_yaw) ||
            !std::isnan(cam_pitch)) {
            cam.hold_still();
            spdlog::info("[camera] placed at ({:.0f}, {:.0f}) "
                         "dist={:.0f} yaw={:.2f} pitch={:.2f}",
                         cam.target_x(), cam.target_z(),
                         cam.distance(), cam.yaw(), cam.pitch());
        }
        if (!std::isnan(cam_pan_x) || !std::isnan(cam_pan_z)) {
            spdlog::info(
                "[camera] scripted pan ({:.4f}, {:.4f}) frame={}",
                std::isnan(cam_pan_x) ? 0.0f : cam_pan_x,
                std::isnan(cam_pan_z) ? 0.0f : cam_pan_z,
                cam_pan_frame);
        }
        // The camera as it is, for a test that works it out by itself.
        constexpr osc::f32 RAD2DEG = 57.29577951f;
        spdlog::info("[camera] zoom-curve zoom={:.4f} max_zoom={:.4f} "
                     "t={:.6f} pitch_deg={:.4f} fov_deg={:.4f} "
                     "pinned={}",
                     cam.distance(), cam.max_zoom(),
                     cam.zoom_fraction(), cam.pitch() * RAD2DEG,
                     cam.zoom_fov() * RAD2DEG, cam.pitch_pinned() ? 1 : 0);
    }
}

void click_launch(const BootContext& ctx) {
    auto& ui_lua_state = ctx.ui_lua_state;
    auto& ui_registry = ctx.ui_registry;
    lua_State* uL = ui_lua_state.raw();
    bool clicked = false;
    for (const auto& qc : ui_registry.all()) {
        osc::ui::UIControl* c = qc.get();
        if (!c || c->destroyed() || c->lua_table_ref() < 0)
            continue;
        if (c->name() != "CreateLobby ScreenGroup") continue;
        lua_rawgeti(uL, LUA_REGISTRYINDEX, c->lua_table_ref());
        lua_pushstring(uL, "launchGameButton");
        lua_rawget(uL, -2);
        if (lua_istable(uL, -1)) {
            lua_pushstring(uL, "OnClick");
            lua_gettable(uL, -2);
            if (lua_isfunction(uL, -1)) {
                lua_pushvalue(uL, -2); // self
                if (lua_pcall(uL, 1, 0, 0) != 0) {
                    spdlog::warn("[lobbylaunch] OnClick error: {}",
                                 lua_tostring(uL, -1));
                    lua_pop(uL, 1);
                } else {
                    clicked = true;
                }
            } else {
                lua_pop(uL, 1);
            }
        }
        lua_pop(uL, 2);
        break;
    }
    spdlog::info("[lobbylaunch] shipped launch button click {}",
                 clicked ? "delivered"
                         : "FAILED (button not found)");
}

} // namespace osc::diagnostics
