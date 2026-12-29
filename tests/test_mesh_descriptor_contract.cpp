#include <catch2/catch_test_macros.hpp>
#include <shaderc/shaderc.hpp>

#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <vector>

TEST_CASE("compiled mesh resources fit eight sets with independent auxiliary bindings",
          "[renderer][shader][shield]") {
    // The finished shaders are asked what they need, and not their source. No device is allowed
    // more than eight sets in some places, and a ninth would only fail there.
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan,
                                 shaderc_env_version_vulkan_1_0);
    for (const bool vertex : {true, false}) {
        INFO((vertex ? "mesh vertex interface" : "mesh fragment interface"));
        const auto result = compiler.CompileGlslToSpv(
            vertex ? osc::renderer::shaders::mesh_vert
                   : osc::renderer::shaders::mesh_frag,
            vertex ? shaderc_vertex_shader : shaderc_fragment_shader,
            "mesh", options);
        INFO(result.GetErrorMessage());
        REQUIRE(result.GetCompilationStatus() == shaderc_compilation_status_success);
        const std::vector<uint32_t> words(result.cbegin(), result.cend());
        REQUIRE(words.size() >= 5);
        std::map<uint32_t, uint32_t> sets, bindings;
        for (size_t i = 5; i < words.size();) {
            const uint32_t count = words[i] >> 16;
            const uint32_t opcode = words[i] & 0xffff;
            REQUIRE(count > 0);
            REQUIRE(i + count <= words.size());
            // OpDecorate = 71, DecorationBinding = 33, DescriptorSet = 34.
            if (opcode == 71 && count == 4) {
                if (words[i + 2] == 34) sets[words[i + 1]] = words[i + 3];
                if (words[i + 2] == 33) bindings[words[i + 1]] = words[i + 3];
            }
            i += count;
        }
        REQUIRE_FALSE(sets.empty());
        std::set<uint32_t> auxiliary;
        for (const auto& [id, set] : sets) {
            INFO("descriptor ID=" << id << " set=" << set
                 << " requires " << set + 1 << " sets; supported budget=8");
            REQUIRE(set < 8);
            REQUIRE(bindings.count(id) == 1);
            if (set == 7) auxiliary.insert(bindings.at(id));
        }
        if (!vertex) REQUIRE(auxiliary == std::set<uint32_t>{0, 1});
    }

    // The renderer's own table. LookupName and SecondaryName each have a place.
    const auto layout = osc::renderer::TextureCache::auxiliary_bindings();
    REQUIRE(layout.size() == 2);
    for (uint32_t i = 0; i < layout.size(); ++i) {
        CHECK(layout[i].binding == i);
        CHECK(layout[i].descriptorCount == 1);
        CHECK(layout[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        CHECK(layout[i].stageFlags == VK_SHADER_STAGE_FRAGMENT_BIT);
    }
}
