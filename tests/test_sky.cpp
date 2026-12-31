#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "renderer/camera.hpp"
#include "renderer/sky_dome.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>

using namespace osc;
using namespace osc::renderer;
using Catch::Matchers::WithinAbs;

namespace {

using Vec = std::array<f32, 3>;
Vec minus(const Vec& a, const Vec& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec cross(const Vec& a, const Vec& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
f32 dot(const Vec& a, const Vec& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec at(const SkyPoint& p) { return {p.x, p.y, p.z}; }

constexpr f32 MAP = 1024;

/// As over a shipped map of this size.
map::Sky sky_over_the_map() {
    map::Sky sky;
    sky.center = {MAP / 2, 0, MAP / 2};
    sky.base = -40;
    sky.radius = std::hypot(MAP / 2, MAP / 2) / std::cos(sky.angle);
    sky.height = 290;
    return sky;
}

struct View {
    Vec eye, target;
    f32 fov = 0.7f, aspect = 1.6f;
    [[nodiscard]] Frustum frustum() const {
        return Frustum(math::mat4_mul(math::perspective(fov, aspect, 1, 20000),
                                      math::look_at(eye[0], eye[1], eye[2], target[0], target[1], target[2], 0, 1, 0.001f)));
    }
    [[nodiscard]] SkyInView of(const map::Sky& sky) const {
        return sky_in_view(sky, sky_dome(sky), frustum(), eye, MAP, MAP);
    }
};

/// How far along the ray its first point on the inside of the dome is.
std::optional<f32> dome_hit(const std::vector<SkyPoint>& dome, const Vec& eye, const Vec& ray) {
    std::optional<f32> first;
    for (size_t i = 0; i + 2 < dome.size(); i += 3) {
        const Vec a = at(dome[i]), ab = minus(at(dome[i + 1]), a), ac = minus(at(dome[i + 2]), a);
        const Vec p = cross(ray, ac);
        const f32 det = dot(ab, p); // positive from the front
        if (det <= 0) continue;
        const Vec from = minus(eye, a), q = cross(from, ab);
        const f32 u = dot(from, p) / det, v = dot(ray, q) / det, t = dot(ac, q) / det;
        if (u >= 0 && v >= 0 && u + v <= 1 && t > 0 && (!first || t < *first)) first = t;
    }
    return first;
}

} // namespace

TEST_CASE("the dome of a sky is a cap of one ball, seen from inside", "[renderer][sky]") {
    const auto sky = sky_over_the_map();
    const auto dome = sky_dome(sky);
    REQUIRE(dome.size() == static_cast<size_t>(sky.columns * (sky.rows * 2 - 1) * 3));
    const Vec inside{sky.center[0], sky.base + 1, sky.center[2]};
    f32 low = 1e9f, high = -1e9f;
    for (size_t i = 0; i < dome.size(); i += 3) {
        const Vec a = at(dome[i]);
        CHECK(dot(cross(minus(at(dome[i + 1]), a), minus(at(dome[i + 2]), a)), minus(inside, a)) > 0);
    }
    const f32 ball = sky.radius / std::cos(sky.angle), middle = sky.base - ball * std::sin(sky.angle);
    for (const auto& p : dome) {
        low = std::min(low, p.y);
        high = std::max(high, p.y);
        CHECK_THAT(std::hypot(p.x - sky.center[0], p.y - middle, p.z - sky.center[2]), WithinAbs(ball, 0.01));
        if (p.y == sky.base) CHECK_THAT(std::hypot(p.x - sky.center[0], p.z - sky.center[2]), WithinAbs(sky.radius, 0.01));
    }
    CHECK_THAT(low, WithinAbs(sky.base, 0.01));
    CHECK_THAT(high, WithinAbs(middle + ball, 0.01));

    // A file may say anything.
    auto broken = sky;
    broken.columns = -5, broken.rows = 2'000'000'000;
    CHECK(sky_dome(broken).size() < 10'000);
    broken.radius = std::nanf("");
    CHECK(sky_dome(broken).empty());
}

TEST_CASE("the sky is drawn for who looks at it, and for nobody else", "[renderer][sky]") {
    const auto sky = sky_over_the_map();
    const Vec middle{MAP / 2, 60, MAP / 2};
    CHECK(View{middle, {MAP, 60, MAP / 2}}.of(sky).dome);
    CHECK_FALSE(View{middle, {MAP / 2 + 60, 0, MAP / 2}}.of(sky).dome);
    CHECK_FALSE(View{{MAP / 2, 2000, MAP / 2}, {MAP / 2, 0, MAP / 2}}.of(sky).dome); // from above it
    // Beyond the edge of the map one looks under the rim, into the dark.
    CHECK_FALSE(View{{MAP - 20, 60, MAP / 2}, {MAP + 20, 0, MAP / 2}}.of(sky).dome);

    auto with_planet = sky;
    with_planet.planets.push_back({{MAP / 2 + 2000, 300, MAP / 2}, 0, {100, 100}, {0, 0}, {1, 1}});
    CHECK(View{middle, {MAP, 90, MAP / 2}}.of(with_planet).planets);
    CHECK_FALSE(View{middle, {0, 90, MAP / 2}}.of(with_planet).planets);
    CHECK_FALSE(View{middle, {MAP / 2 + 60, 0, MAP / 2}}.of(with_planet).planets);
}

TEST_CASE("no ray that reaches the sky is forgotten", "[renderer][sky]") {
    const auto sky = sky_over_the_map();
    const auto dome = sky_dome(sky);
    std::mt19937 numbers(7);
    const auto between = [&](f32 low, f32 high) {
        return low + (high - low) * static_cast<f32>(numbers()) / static_cast<f32>(std::mt19937::max());
    };
    int seen = 0, unseen = 0, spared = 0;
    for (int n = 0; n < 1500; ++n) {
        View view{{between(-200, MAP + 200), between(3, n % 2 ? 1200.0f : 200.0f), between(-200, MAP + 200)}, {},
                  between(0.4f, 1.1f), between(1, 2.4f)};
        // Half of them nearly level.
        const f32 turn = between(0, 6.283f), down = n % 3 ? between(-0.2f, 0.6f) : between(0.6f, 1.5f);
        const Vec ahead{std::cos(turn) * std::cos(down), -std::sin(down), std::sin(turn) * std::cos(down)};
        view.target = {view.eye[0] + ahead[0], view.eye[1] + ahead[1], view.eye[2] + ahead[2]};
        Vec right = cross(ahead, {0, 1, 0.001f});
        const f32 length = std::sqrt(dot(right, right));
        for (f32& f : right) f /= length;
        const Vec up = cross(right, ahead);
        bool any = false;
        for (int i = 0; i < 17 * 17 && !any; ++i) {
            const f32 x = (static_cast<f32>(i % 17) / 8 - 1) * 0.999f * std::tan(view.fov / 2) * view.aspect;
            const f32 y = (static_cast<f32>(i / 17) / 8 - 1) * 0.999f * std::tan(view.fov / 2);
            Vec ray;
            for (size_t k = 0; k < 3; ++k) ray[k] = ahead[k] + x * right[k] + y * up[k];
            const auto sky_at = dome_hit(dome, view.eye, ray);
            // The flattest map there is lies at 0.
            const f32 ground_at = ray[1] < 0 ? view.eye[1] / -ray[1] : -1;
            const f32 gx = view.eye[0] + ray[0] * ground_at, gz = view.eye[2] + ray[2] * ground_at;
            const bool ground = ground_at > 0 && gx >= 0 && gz >= 0 && gx <= MAP && gz <= MAP;
            any = sky_at && !(ground && ground_at < *sky_at);
        }
        const bool drawn = sky_in_view(sky, dome, view.frustum(), view.eye, MAP, MAP).dome;
        INFO("eye " << view.eye[0] << " " << view.eye[1] << " " << view.eye[2] << " turn " << turn << " down " << down);
        if (any) CHECK(drawn);
        ++(any ? seen : unseen);
        spared += !any && !drawn;
    }
    // Of either kind there were many, and most of those without a sky have cost nothing.
    CHECK(seen > 300);
    CHECK(unseen > 300);
    CHECK(spared > unseen * 3 / 4);
}
