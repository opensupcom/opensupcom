#include <catch2/catch_test_macros.hpp>

#include "renderer/shadow_projection.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/sampled_attachment.hpp"
#include "ui/console_var.hpp"

#include <cmath>

namespace {
using Vec = std::array<float, 3>;
Vec project(const std::array<float, 16>& m, const Vec& p) {
    Vec q{};
    const float w = m[3]*p[0] + m[7]*p[1] + m[11]*p[2] + m[15];
    for (int i = 0; i < 3; ++i)
        q[i] = (m[i]*p[0] + m[i+4]*p[1] + m[i+8]*p[2] + m[i+12])/w;
    return q;
}
}

TEST_CASE("sampled attachment handoff names color writes and fragment reads",
          "[renderer][shadow]") {
    const auto barrier = osc::renderer::color_attachment_sample_barrier(VK_NULL_HANDLE);
    REQUIRE(barrier.srcAccessMask == VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    REQUIRE(barrier.dstAccessMask == VK_ACCESS_SHADER_READ_BIT);
    REQUIRE(barrier.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    REQUIRE(barrier.newLayout == barrier.oldLayout);
    REQUIRE(barrier.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED);
    REQUIRE(barrier.dstQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED);
    REQUIRE(barrier.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT);
    REQUIRE(barrier.subresourceRange.levelCount == 1);
    REQUIRE(barrier.subresourceRange.layerCount == 1);
}

TEST_CASE("shadow camera orders the caster before its sun-ray receiver",
          "[renderer][shadow]") {
    // By where a ray meets a plane. With the light on the wrong side the shadow would look
    // right and lie in front of what throws it.
    for (const Vec sun : {Vec{0.62f,0.56f,0.55f}, Vec{-0.6f,0.8f,0.0f},
                          Vec{0.0f,1.0f,0.0f}, Vec{0.3f,0.5f,-0.7f}}) {
        for (float height : {0.1f,1.0f,8.0f}) {
            const auto fit = osc::renderer::fit_shadow_projection(
                {650,10,350}, {750,35,450}, sun, {0,-1,0});
            const Vec caster{700, 20+height, 400};
            const Vec ground{caster[0]-height*sun[0]/sun[1], 20,
                             caster[2]-height*sun[2]/sun[1]};
            const auto c = project(fit.matrix, caster);
            const auto g = project(fit.matrix, ground);
            INFO("sun=" << sun[0] << "," << sun[1] << "," << sun[2]
                 << " height=" << height << " casterZ=" << c[2]
                 << " receiverZ=" << g[2]);
            REQUIRE(fit.eye[1] > 35.0f);
            REQUIRE(std::abs(c[0]-g[0]) < 0.0001f);
            REQUIRE(std::abs(c[1]-g[1]) < 0.0001f);
            REQUIRE(c[2] < g[2]);
            REQUIRE(c[2] >= 0.0f);
            REQUIRE(g[2] <= 1.0f);
            // By the matrix itself, for ground at 20: how long the shadow is.
            const auto& m = fit.matrix;
            const float determinant = m[0]*m[9]-m[8]*m[1];
            REQUIRE(std::abs(determinant) > 1e-8f);
            const float bx = c[0]-m[4]*20-m[12];
            const float by = c[1]-m[5]*20-m[13];
            const float rx = (bx*m[9]-m[8]*by)/determinant;
            const float rz = (m[0]*by-bx*m[1])/determinant;
            const float length = std::hypot(rx-caster[0],rz-caster[2]);
            const float expected = height*std::hypot(sun[0],sun[2])/sun[1];
            INFO("length=" << length << " expected=" << expected);
            REQUIRE(std::abs(rx-ground[0]) < 0.002f);
            REQUIRE(std::abs(rz-ground[2]) < 0.002f);
            REQUIRE(std::abs(length-expected) < 0.002f);
        }
    }
}

TEST_CASE("shadow basis uses retail camera projected onto the light plane",
          "[renderer][shadow]") {
    const auto fit = osc::renderer::fit_shadow_projection(
        {0,0,0}, {20,8,20}, {0.6f,0.8f,0}, {0,-1,0});
    // cross(cross(light, camera), light), and not simply up.
    REQUIRE(std::abs(fit.up[0]-0.8f) < 0.00001f);
    REQUIRE(std::abs(fit.up[1]+0.6f) < 0.00001f);
    REQUIRE(std::abs(fit.up[2]) < 0.00001f);
    const auto parallel = osc::renderer::fit_shadow_projection(
        {0,0,0}, {20,8,20}, {0,1,0}, {0,-1,0});
    REQUIRE(parallel.up == Vec{0,0,-1});
    // Retail takes the sun as the map has it, not at length one (Moho 0x103c952b).
    const Vec fallback{0.6f,0.8f,0};
    const auto raw = osc::renderer::shadow_light_direction(
        {1.2f,1.6f,0}, true, fallback);
    REQUIRE(raw == Vec{1.2f,1.6f,0});
    REQUIRE(osc::renderer::shadow_light_direction(
        {1.2f,1.6f,0}, false, fallback) == fallback);
    REQUIRE(osc::renderer::shadow_light_direction(
        {0,0,0}, true, fallback) == fallback);
    const auto nonunit = osc::renderer::fit_shadow_projection(
        {0,0,0}, {20,8,20}, raw, {0,0,-1});
    REQUIRE(nonunit.eye == Vec{12010,16004,10});
    // Which matters here: at length one this would go the other way.
    const auto nonunit_parallel = osc::renderer::fit_shadow_projection(
        {0,0,0}, {20,8,20}, {1.2f,1.6f,0}, {0,-1,0});
    REQUIRE(nonunit_parallel.up == Vec{0,0,-1});
}

TEST_CASE("shadow fit contains every accepted corner across scale and pan",
          "[renderer][shadow]") {
    for (float extent : {1.0f,8.0f,35.0f,80.0f,160.0f}) {
        for (float pan : {0.0f,0.1f,1.0f,2.0f}) {
            const Vec lo{700+pan-extent,10,400-extent};
            const Vec hi{700+pan+extent,40,400+extent};
            const auto fit = osc::renderer::fit_shadow_projection(
                lo,hi,{0.62f,0.56f,0.55f},{0,-0.8f,-0.6f});
            INFO("extent=" << extent << " pan=" << pan);
            for (float element : fit.matrix) REQUIRE(std::isfinite(element));
            for (int corner = 0; corner < 8; ++corner) {
                const auto p = project(fit.matrix,
                    {(corner&1)?hi[0]:lo[0], (corner&2)?hi[1]:lo[1],
                     (corner&4)?hi[2]:lo[2]});
                REQUIRE(std::abs(p[0]) <= 1.0001f);
                REQUIRE(std::abs(p[1]) <= 1.0001f);
                REQUIRE(p[2] >= -0.0001f);
                REQUIRE(p[2] <= 1.0001f);
            }
        }
    }
}

TEST_CASE("shadow raster winding retains the upward terrain face",
          "[renderer][shadow]") {
    const auto fit = osc::renderer::fit_shadow_projection(
        {0,0,0}, {20,8,20}, {0.62f,0.56f,0.55f}, {0,-1,0});
    // The ground's triangles face up. The minus is Vulkan's own.
    const auto a = project(fit.matrix, {0,0,0});
    const auto b = project(fit.matrix, {0,0,1});
    const auto c = project(fit.matrix, {1,0,0});
    const float area = -0.5f*((b[0]-a[0])*(c[1]-a[1]) -
                              (c[0]-a[0])*(b[1]-a[1]));
    REQUIRE(area != 0.0f);
    const auto state = osc::renderer::shadow_caster_pipeline().rasterization_state();
    REQUIRE(state.cullMode == VK_CULL_MODE_BACK_BIT);
    const bool front = state.frontFace == VK_FRONT_FACE_CLOCKWISE
        ? area < 0.0f : area > 0.0f;
    REQUIRE(front);
}

TEST_CASE("shadow producers retain retail zero raster bias",
          "[renderer][shadow]") {
    const auto state = osc::renderer::shadow_caster_pipeline().rasterization_state();
    REQUIRE(state.depthBiasEnable == VK_FALSE);
    REQUIRE(state.depthBiasConstantFactor == 0.0f);
    REQUIRE(state.depthBiasSlopeFactor == 0.0f);
}

TEST_CASE("retail shadow switch supplies the matched no-shadow control",
          "[renderer][shadow]") {
    osc::ui::console_vars_reset();
    REQUIRE(osc::renderer::PresentationSwitches::current().render_shadows);
    const auto* def = osc::ui::find_console_var("ren_Shadows");
    REQUIRE(def != nullptr);
    REQUIRE(osc::ui::console_var_apply(*def, "false") == osc::ui::ConsoleResult::Ran);
    CHECK_FALSE(osc::renderer::PresentationSwitches::current().render_shadows);
    REQUIRE(osc::ui::console_var_apply(*def, "true") == osc::ui::ConsoleResult::Ran);
    CHECK(osc::renderer::PresentationSwitches::current().render_shadows);
    osc::ui::console_vars_reset();
}
