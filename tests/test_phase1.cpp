#include <catch2/catch_test_macros.hpp>
#include "sim/sim_callback_queue.hpp"
#include "core/preferences.hpp"
#include "core/localization.hpp"
#include <filesystem>

using Callback = osc::sim::SimInput::Callback;

// -- Callbacks from the interface to the simulation --

TEST_CASE("SimCallbackQueue push and drain", "[phase1][simcallback]") {
    osc::sim::SimCallbackQueue queue;
    REQUIRE(queue.empty());

    Callback call{"TestCallback", {}};
    call.value.set("key1", "value1");
    call.value.set("key2", osc::f64(42.0));
    call.value.set("key3", true);

    queue.push({.unit_ids = {1, 2, 3}, .what = call});
    REQUIRE_FALSE(queue.empty());

    auto drained = queue.drain();
    REQUIRE(queue.empty());
    REQUIRE(drained.size() == 1);
    const auto& came = std::get<Callback>(drained[0].what);
    REQUIRE(came.name == "TestCallback");
    REQUIRE(*came.value.find("key1")->as_string() == "value1");
    REQUIRE(*came.value.find("key2")->as_number() == 42.0);
    REQUIRE(*came.value.find("key3")->as_bool() == true);
    REQUIRE(drained[0].unit_ids.size() == 3);
    REQUIRE(drained[0].unit_ids[0] == 1);
}

TEST_CASE("SimCallbackQueue drain clears queue", "[phase1][simcallback]") {
    osc::sim::SimCallbackQueue queue;

    queue.push({.what = Callback{"First", {}}});
    queue.push({.what = Callback{"Second", {}}});

    auto batch = queue.drain();
    REQUIRE(batch.size() == 2);
    REQUIRE(std::get<Callback>(batch[0].what).name == "First");
    REQUIRE(std::get<Callback>(batch[1].what).name == "Second");
    REQUIRE(queue.empty());

    auto empty = queue.drain();
    REQUIRE(empty.empty());
}

TEST_CASE("SimCallbackQueue empty entry", "[phase1][simcallback]") {
    osc::sim::SimCallbackQueue queue;

    queue.push({.what = Callback{"NoArgs", {}}}); // without value and units

    auto drained = queue.drain();
    REQUIRE(drained.size() == 1);
    REQUIRE(std::get<Callback>(drained[0].what).name == "NoArgs");
    // nil and no empty table, because the script gets exactly what was passed.
    REQUIRE(std::get<Callback>(drained[0].what).value.is_nil());
    REQUIRE(drained[0].unit_ids.empty());
}

// -- Preferences --

TEST_CASE("Preferences typed get/set roundtrip", "[phase1][preferences]") {
    osc::core::Preferences prefs;

    prefs.set_string("str_key", "hello");
    REQUIRE(prefs.get_string("str_key", "") == "hello");

    prefs.set_float("float_key", 1.5f);
    REQUIRE(prefs.get_float("float_key", 0.0f) == 1.5f);

    prefs.set_bool("bool_key", false);
    REQUIRE(prefs.get_bool("bool_key", true) == false);

    prefs.set_int("int_key", 7);
    REQUIRE(prefs.get_int("int_key", 0) == 7);
}

TEST_CASE("Preferences defaults returned for missing keys", "[phase1][preferences]") {
    osc::core::Preferences prefs;
    REQUIRE(prefs.get_string("missing", "fallback") == "fallback");
    REQUIRE(prefs.get_float("missing", 3.14f) == 3.14f);
    REQUIRE(prefs.get_bool("missing", true) == true);
    REQUIRE(prefs.get_int("missing", -1) == -1);
}

TEST_CASE("Preferences save and load persistence", "[phase1][preferences]") {
    namespace fs = std::filesystem;
    auto tmp = fs::temp_directory_path() / "osc_test_phase1_prefs.json";
    fs::remove(tmp);

    {
        osc::core::Preferences prefs;
        prefs.set_string("map", "SCMP_009");
        prefs.set_float("zoom", 200.0f);
        prefs.set_bool("fog", true);
        prefs.set_int("army", 2);
        prefs.save(tmp.string());
    }
    {
        osc::core::Preferences prefs;
        prefs.load(tmp.string());
        REQUIRE(prefs.get_string("map", "") == "SCMP_009");
        REQUIRE(prefs.get_float("zoom", 0.0f) == 200.0f);
        REQUIRE(prefs.get_bool("fog", false) == true);
        REQUIRE(prefs.get_int("army", 0) == 2);
    }

    fs::remove(tmp);
}

TEST_CASE("Localization basic lookup", "[phase1][localization]") {
    osc::core::Localization loc;
    loc.add("unit_factory", "Land Factory");
    loc.add("unit_engineer", "Engineer");

    REQUIRE(loc.lookup("unit_factory") == "Land Factory");
    REQUIRE(loc.lookup("unit_engineer") == "Engineer");
    // The name itself, as in the game.
    REQUIRE(loc.lookup("missing_key") == "missing_key");
}

TEST_CASE("Localization LOC wrapper format", "[phase1][localization]") {
    osc::core::Localization loc;
    loc.add("<LOC build_key>", "Build Unit");

    REQUIRE(loc.lookup("<LOC build_key>") == "Build Unit");
    // This one, too.
    REQUIRE(loc.lookup("<LOC unknown>") == "<LOC unknown>");
}

TEST_CASE("Localization format substitution", "[phase1][localization]") {
    osc::core::Localization loc;
    loc.add("greet_key", "Hello %s, you have %s items");

    std::vector<std::string> args = {"Brandon", "5"};
    auto result = loc.format("greet_key", args);
    REQUIRE(result == "Hello Brandon, you have 5 items");
}

TEST_CASE("Localization size tracks entries", "[phase1][localization]") {
    osc::core::Localization loc;
    REQUIRE(loc.size() == 0);
    loc.add("a", "Alpha");
    loc.add("b", "Beta");
    REQUIRE(loc.size() == 2);
}
