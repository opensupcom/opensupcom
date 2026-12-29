// Where a unit hangs in a transport, as in retail (Moho 0x101d11d0, 0x101d15f0, 0x101d3420,
// 0x101d3730). Bones are sorted by name: "Attachpoint_Spr" is class 4, "_Lrg" 3, "_Med" 2, any
// other "Attachpoint" 1, "AttachSpecial" 5. A unit hangs on a bone of its class and takes up
// the Class<N>AttachSize bones of class 1 that are nearest to it; all of them have to be free.
// So uea0107 has room for six of class 1, or two of class 2 (2 each), or one of class 3 (4) and
// two of class 1. The skeleton here is the real one's, with its places.

#include <catch2/catch_test_macros.hpp>

#include "sim/bone_data.hpp"
#include "sim/entity_registry.hpp"
#include "sim/manipulator.hpp"
#include "sim/shield.hpp"
#include "sim/unit.hpp"

extern "C" {
#include <lua.h>
}

#include <algorithm>
#include <string>
#include <vector>

using osc::i32;
using osc::sim::BoneData;
using osc::sim::EntityRegistry;
using osc::sim::Unit;

namespace {

struct LuaGuard {
    lua_State* L = lua_open();
    ~LuaGuard() { lua_close(L); }
};

/// Its bones for units, in their order.
const BoneData& uea0107_bones() {
    static const BoneData bd = [] {
        struct Row { i32 idx; const char* name; float x, y, z; };
        static const Row rows[] = {
            {19, "Left_Attachpoint_sml_02", 4.367f, 7.828f, -0.190f},
            {20, "Right_Attachpoint_sml_02", -4.367f, 7.828f, -0.190f},
            {21, "Right_Attachpoint_sml_01", -4.367f, 7.828f, 9.673f},
            {22, "Left_Attachpoint_sml_01", 4.367f, 7.828f, 9.673f},
            {23, "Attachpoint_Med_01", 4.367f, 7.828f, 4.702f},
            {24, "Attachpoint_Lrg_02", 0.000f, 7.828f, 4.702f},
            {25, "Attachpoint_Med_03", -4.367f, 7.828f, 4.702f},
            {26, "Left_Attachpoint_sml_03", 4.367f, 7.828f, -10.096f},
            {27, "Right_Attachpoint_sml_03", -4.367f, 7.828f, -10.096f},
        };
        BoneData d;
        d.model_scale = 1.0f;
        d.bones.resize(28); // bones 0..18 are the hull; they are not slots
        for (i32 i = 0; i < 19; ++i)
            d.bones[static_cast<size_t>(i)].name = "Hull" + std::to_string(i);
        for (const Row& r : rows) {
            auto& b = d.bones[static_cast<size_t>(r.idx)];
            b.name = r.name;
            b.world_position = {r.x, r.y, r.z};
        }
        for (i32 i = 0; i < static_cast<i32>(d.bones.size()); ++i) {
            std::string lower = d.bones[static_cast<size_t>(i)].name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            d.name_to_index[lower] = i;
        }
        return d;
    }();
    return bd;
}

/// With the sizes of its blueprint.
Unit* make_uea0107(EntityRegistry& reg) {
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_position({0.0f, 0.0f, 0.0f});
    u->set_bone_data(&uea0107_bones());
    u->set_transport_class(10);          // a transport is not cargo
    u->set_class_generic_up_to(0);       // absent in the .bp: retail's default
    u->set_class_attach_size(2, 2);      // Class2AttachSize = 2
    u->set_class_attach_size(3, 4);      // Class3AttachSize = 4
    return static_cast<Unit*>(reg.find(reg.register_entity(std::move(u))));
}

Unit* make_cargo(EntityRegistry& reg, i32 transport_class) {
    auto u = std::make_unique<Unit>();
    u->set_army(0);
    u->set_position({100.0f, 0.0f, 100.0f});
    u->set_transport_class(transport_class);
    return static_cast<Unit*>(reg.find(reg.register_entity(std::move(u))));
}

bool is_small_bone(const std::string& n) {
    return n.find("Attachpoint") != std::string::npos &&
           n.find("Attachpoint_Med") == std::string::npos &&
           n.find("Attachpoint_Lrg") == std::string::npos;
}

} // namespace

TEST_CASE("class-1 cargo takes a small bone, one each, six of them") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);

    std::vector<std::string> bones;
    for (int i = 0; i < 6; ++i) {
        auto* c = make_cargo(reg, 1);
        c->attach_to_transport(t, reg, lua.L);
        REQUIRE(c->transport_id() == t->entity_id());
        CHECK(is_small_bone(c->attach_bone()));
        // Of class 1 it takes the bone on which it hangs.
        CHECK(c->transport_slot_bones().size() == 1);
        bones.push_back(c->attach_bone());
    }
    // Six of them.
    std::sort(bones.begin(), bones.end());
    CHECK(std::unique(bones.begin(), bones.end()) == bones.end());
    CHECK(t->cargo_ids().size() == 6);

    // No seventh, although other bones are free.
    const osc::u64 before = osc::sim::transport_slots_refused();
    auto* seventh = make_cargo(reg, 1);
    seventh->attach_to_transport(t, reg, lua.L);
    CHECK(seventh->transport_id() == 0);
    CHECK(t->cargo_ids().size() == 6);
    CHECK(osc::sim::transport_slots_refused() - before == 1);
}

TEST_CASE("class-2 cargo anchors on a Med bone and charges two small") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);

    auto* a = make_cargo(reg, 2);
    a->attach_to_transport(t, reg, lua.L);
    REQUIRE(a->transport_id() == t->entity_id());
    CHECK(a->attach_bone() == "Attachpoint_Med_01");
    // The two nearest are on the same side: sml_02 and sml_01.
    REQUIRE(a->transport_slot_bones().size() == 2);
    std::vector<i32> got = a->transport_slot_bones();
    std::sort(got.begin(), got.end());
    CHECK(got == std::vector<i32>{19, 22}); // Left_sml_02, Left_sml_01

    auto* b = make_cargo(reg, 2);
    b->attach_to_transport(t, reg, lua.L);
    REQUIRE(b->transport_id() == t->entity_id());
    CHECK(b->attach_bone() == "Attachpoint_Med_03");
    std::vector<i32> got_b = b->transport_slot_bones();
    std::sort(got_b.begin(), got_b.end());
    CHECK(got_b == std::vector<i32>{20, 21}); // the mirrored right-hand pair

    // There are only two such bones, so there is no room for a third.
    auto* c = make_cargo(reg, 2);
    c->attach_to_transport(t, reg, lua.L);
    CHECK(c->transport_id() == 0);
    CHECK(t->cargo_ids().size() == 2);

    // But for two of class 1.
    auto* d = make_cargo(reg, 1);
    d->attach_to_transport(t, reg, lua.L);
    CHECK(d->transport_id() == t->entity_id());
    CHECK(d->attach_bone().find("sml_03") != std::string::npos);
}

TEST_CASE("class-3 cargo takes the Lrg bone and charges four small") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);

    auto* big = make_cargo(reg, 3);
    big->attach_to_transport(t, reg, lua.L);
    REQUIRE(big->transport_id() == t->entity_id());
    CHECK(big->attach_bone() == "Attachpoint_Lrg_02");
    // The four in the middle; the sml_03 pair is too far away.
    std::vector<i32> got = big->transport_slot_bones();
    std::sort(got.begin(), got.end());
    CHECK(got == std::vector<i32>{19, 20, 21, 22});

    // That is where two of class 1 go.
    for (int i = 0; i < 2; ++i) {
        auto* c = make_cargo(reg, 1);
        c->attach_to_transport(t, reg, lua.L);
        CHECK(c->transport_id() == t->entity_id());
        CHECK(c->attach_bone().find("sml_03") != std::string::npos);
    }
    auto* third = make_cargo(reg, 1);
    third->attach_to_transport(t, reg, lua.L);
    CHECK(third->transport_id() == 0);
    CHECK(t->cargo_ids().size() == 3);

    // And none of class 2.
    auto* med = make_cargo(reg, 2);
    med->attach_to_transport(t, reg, lua.L);
    CHECK(med->transport_id() == 0);
}

TEST_CASE("unloading gives the charged bones back") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);

    auto* big = make_cargo(reg, 3);
    big->attach_to_transport(t, reg, lua.L);
    REQUIRE(big->transport_slot_bones().size() == 4);

    t->detach_cargo(big->entity_id(), reg, lua.L);
    CHECK(big->transport_slot_bones().empty());
    CHECK(big->attach_bone().empty());

    // All six are free again.
    for (int i = 0; i < 6; ++i) {
        auto* c = make_cargo(reg, 1);
        c->attach_to_transport(t, reg, lua.L);
        CHECK(c->transport_id() == t->entity_id());
    }
    CHECK(t->cargo_ids().size() == 6);
}

TEST_CASE("class-10 cargo has no list at all and is refused") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);

    // For class 10 there is no bone.
    auto* other = make_cargo(reg, 10);
    other->attach_to_transport(t, reg, lua.L);
    CHECK(other->transport_id() == 0);
    CHECK(t->cargo_ids().empty());
}

TEST_CASE("ClassGenericUpTo folds the small classes into one pool") {
    LuaGuard lua;
    EntityRegistry reg;
    auto* t = make_uea0107(reg);
    // ClassGenericUpTo = 3 makes one list of all bones up to class 3: the first one is taken,
    // and it takes up only itself. No blueprint of the games has it.
    t->set_class_generic_up_to(3);

    auto* big = make_cargo(reg, 3);
    big->attach_to_transport(t, reg, lua.L);
    REQUIRE(big->transport_id() == t->entity_id());
    CHECK(big->attach_bone() == "Left_Attachpoint_sml_02"); // bone 19, first
    CHECK(big->transport_slot_bones().size() == 1);
}
