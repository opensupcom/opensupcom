#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "sim/scm_parser.hpp"

#include <cstring>
#include <vector>

using Catch::Matchers::WithinAbs;

namespace {

template <typename T>
void put(std::vector<char>& bytes, size_t offset, T value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

} // namespace

TEST_CASE("SCM mesh preserves both TEXCOORD0 pairs", "[mesh][scm]") {
    // A corner of the format of version 5. It has two pairs of texture coordinates: colours go
    // by the first, and the normals and the other textures by the second.
    constexpr osc::u32 vert_offset = 64;
    constexpr osc::u32 index_offset = vert_offset + 68;
    std::vector<char> bytes(index_offset + 3 * sizeof(osc::u16), 0);
    std::memcpy(bytes.data(), "MODL", 4);
    put<osc::u32>(bytes, 4, 5);             // version
    put<osc::u32>(bytes, 12, 1);            // weighted bone count
    put<osc::u32>(bytes, 16, vert_offset);
    put<osc::u32>(bytes, 24, 1);            // vertex count
    put<osc::u32>(bytes, 28, index_offset);
    put<osc::u32>(bytes, 32, 3);            // index count

    size_t cursor = vert_offset;
    const osc::f32 vertex_floats[] = {
        1.0f, 2.0f, 3.0f,                    // position
        1.0f, 0.0f, 0.0f,                    // normal
        0.0f, 1.0f, 0.0f,                    // tangent
        0.0f, 0.0f, 1.0f,                    // authored binormal
        0.125f, 0.25f,                        // TEXCOORD0.xy
        0.625f, 0.875f,                       // TEXCOORD0.zw
    };
    std::memcpy(bytes.data() + cursor, vertex_floats,
                sizeof(vertex_floats));
    cursor += sizeof(vertex_floats);
    bytes[cursor] = 0;                        // four bone indices are zero

    const auto mesh = osc::sim::parse_scm_mesh(bytes);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->vertices.size() == 1);
    REQUIRE(mesh->indices.size() == 3);
    const auto& vertex = mesh->vertices.front();
    CHECK_THAT(vertex.u, WithinAbs(0.125f, 1e-6f));
    CHECK_THAT(vertex.v, WithinAbs(0.25f, 1e-6f));
    CHECK_THAT(vertex.u2, WithinAbs(0.625f, 1e-6f));
    CHECK_THAT(vertex.v2, WithinAbs(0.875f, 1e-6f));
    CHECK(sizeof(osc::sim::SCMMesh::Vertex) == 84);
}

TEST_CASE("SCM preserves the normal and both authored basis axes", "[mesh][scm]") {
    constexpr osc::u32 start = 64, indices = start + 68;
    std::vector<char> bytes(indices + 6, 0);
    std::memcpy(bytes.data(), "MODL", 4);
    put<osc::u32>(bytes, 4, 5);
    put<osc::u32>(bytes, 12, 1);
    put<osc::u32>(bytes, 16, start);
    put<osc::u32>(bytes, 24, 1);
    put<osc::u32>(bytes, 28, indices);
    put<osc::u32>(bytes, 32, 3);
    // Each number is another one, so that none can be in the wrong place. The third axis is the
    // file's own and is not worked out from the other two.
    const float basis[] = {1, 2, 3, 4, 5, 6, -7, -8, -9};
    std::memcpy(bytes.data() + start + 12, basis, sizeof(basis));
    const auto mesh = osc::sim::parse_scm_mesh(bytes);
    REQUIRE(mesh);
    REQUIRE(mesh->vertices.size() == 1);
    const auto& v = mesh->vertices[0];
    CHECK(v.nx == 1); CHECK(v.ny == 2); CHECK(v.nz == 3);
    CHECK(v.tx == 4); CHECK(v.ty == 5); CHECK(v.tz == 6);
    CHECK(v.bx == -7); CHECK(v.by == -8); CHECK(v.bz == -9);
}
