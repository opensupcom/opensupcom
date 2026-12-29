#include <catch2/catch_test_macros.hpp>
#include "core/localization.hpp"

TEST_CASE("LOC cache basic lookup", "[loc]") {
    osc::core::Localization loc;
    loc.add("test_key_001", "Hello World");
    loc.add("test_key_002", "Build Factory");

    REQUIRE(loc.lookup("test_key_001") == "Hello World");
    REQUIRE(loc.lookup("test_key_002") == "Build Factory");
    // As in the game: the name itself.
    REQUIRE(loc.lookup("missing_key") == "missing_key");
}

TEST_CASE("LOC cache from Lua string table", "[loc]") {
    osc::core::Localization loc;
    // As from strings_db.lua.
    loc.add("<LOC test_key>", "Formatted Value");
    REQUIRE(loc.lookup("<LOC test_key>") == "Formatted Value");
}

TEST_CASE("LOCF format substitution", "[loc]") {
    osc::core::Localization loc;
    loc.add("fmt_key", "Hello %s, you have %d items");
    // With values put in.
    auto result = loc.format("fmt_key", {"World", "42"});
    REQUIRE(result == "Hello World, you have 42 items");
}
