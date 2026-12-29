#include <catch2/catch_test_macros.hpp>
#include <shaderc/shaderc.hpp>
#include "renderer/pipeline_validation.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/terrain_texture_layout.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>

using namespace osc::renderer;
namespace {
VkPhysicalDeviceLimits limits() {
    VkPhysicalDeviceLimits l{};
    l.maxBoundDescriptorSets = 8;
    l.maxPushConstantsSize = 128;
    l.maxDescriptorSetSamplers = l.maxDescriptorSetSampledImages = 96;
    l.maxDescriptorSetStorageImages = l.maxDescriptorSetUniformBuffers = 96;
    l.maxDescriptorSetStorageBuffers = l.maxDescriptorSetInputAttachments = 96;
    l.maxDescriptorSetUniformBuffersDynamic = l.maxDescriptorSetStorageBuffersDynamic = 8;
    l.maxPerStageDescriptorSamplers = l.maxPerStageDescriptorSampledImages = 32;
    l.maxPerStageDescriptorStorageImages = l.maxPerStageDescriptorUniformBuffers = 32;
    l.maxPerStageDescriptorStorageBuffers = l.maxPerStageDescriptorInputAttachments = 32;
    l.maxPerStageResources = 128;
    l.maxVertexInputAttributes = l.maxVertexInputBindings = 16;
    l.maxVertexInputAttributeOffset = l.maxVertexInputBindingStride = 2048;
    l.maxColorAttachments = 4;
    return l;
}
std::vector<uint32_t> compile(const char* source, const char* name, bool vertex) {
    shaderc::Compiler compiler;
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_0);
    options.SetOptimizationLevel(shaderc_optimization_level_performance);
    auto result = compiler.CompileGlslToSpv(source,
        vertex ? shaderc_vertex_shader : shaderc_fragment_shader, name, options);
    INFO(result.GetErrorMessage());
    REQUIRE(result.GetCompilationStatus() == shaderc_compilation_status_success);
    return {result.cbegin(), result.cend()};
}
const char* array_shader = R"(
#version 450
layout(set=0,binding=3) uniform sampler2D tex[2];
layout(location=0) out vec4 color;
void main() { color = texture(tex[0],vec2(0)) + texture(tex[1],vec2(0)); }
)";
}

TEST_CASE("every embedded shader uses the checked compiled interface", "[renderer]") {
    const auto root = std::filesystem::path(OSC_TEST_SOURCE_DIR).parent_path() / "src";
    unsigned files = 0;
    const std::regex unchecked("vk" "Create(GraphicsPipelines|ComputePipelines|RayTracingPipelines[A-Z]*|PipelineLayout|ShaderModule|DescriptorSetLayout)\\s*\\(");
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        if (entry.path().extension() != ".cpp" && entry.path().extension() != ".hpp") continue;
        if (entry.path() == root / "renderer/pipeline_validation.cpp") continue;
        std::ifstream stream(entry.path());
        REQUIRE(stream.good());
        const std::string text{std::istreambuf_iterator<char>(stream), {}};
        INFO(entry.path().string());
        REQUIRE_FALSE(std::regex_search(text, unchecked));
        ++files;
    }
    REQUIRE(files > 0);
    PipelineValidation audit(limits());
    unsigned count = 0;
    // Made from the declarations when the build is configured.
#define OSC_SHADER(name, vertex) do { \
    INFO(#name); \
    const auto words = compile(shaders::name, #name, vertex); \
    std::string error; \
    const bool valid = audit.shader(VK_NULL_HANDLE, words, #name, error); \
    INFO(error); REQUIRE(valid); ++count; \
} while (false);
#include "embedded_shader_census.inc"
#undef OSC_SHADER
    REQUIRE(count > 0);
    SUCCEED("compiled interface census=" << count << "/" << count);
}

TEST_CASE("actual layout count and push constants obey device limits", "[renderer]") {
    PipelineValidation audit(limits());
    VkPipelineLayoutCreateInfo layout{};
    layout.setLayoutCount = 9;
    // Refused before the null pointer is looked at.
    CHECK(audit.validate(layout).find("required=9 supported=8") != std::string::npos);
    layout.setLayoutCount = 0;
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 64, 68};
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push;
    CHECK(audit.validate(layout).find("required=132 supported=128") != std::string::npos);
    push.size = 64;
    CHECK(audit.validate(layout).empty());
}

TEST_CASE("layout budgets include descriptors unused by the shader", "[renderer]") {
    PipelineValidation audit(limits());
    const auto set = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(1));
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 33,
                                 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{};
    si.bindingCount = 1; si.pBindings = &b;
    audit.descriptor_layout(set, si);
    VkPipelineLayoutCreateInfo layout{};
    layout.setLayoutCount = 1; layout.pSetLayouts = &set;
    CHECK(audit.validate(layout).find("required=33 supported=32") != std::string::npos);
    b.descriptorCount = 32;
    audit.descriptor_layout(set, si);
    CHECK(audit.validate(layout).empty());
}

TEST_CASE("compiled bindings require matching sets types stages and array counts", "[renderer]") {
    PipelineValidation audit(limits());
    const auto set = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(1));
    const auto layout = reinterpret_cast<VkPipelineLayout>(uintptr_t(2));
    const auto module = reinterpret_cast<VkShaderModule>(uintptr_t(3));
    auto words = compile(array_shader, "array", false);
    std::string error;
    REQUIRE(audit.shader(module, words, "array", error));
    VkDescriptorSetLayoutBinding b{3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2,
                                 VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo si{};
    si.bindingCount = 1; si.pBindings = &b;
    VkPipelineLayoutCreateInfo li{};
    li.setLayoutCount = 1; li.pSetLayouts = &set;
    audit.descriptor_layout(set, si);
    REQUIRE(audit.validate(li).empty());
    audit.pipeline_layout(layout, li);
    VkPipelineShaderStageCreateInfo stage{};
    stage.module = module; stage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkGraphicsPipelineCreateInfo pi{};
    pi.layout = layout; pi.stageCount = 1; pi.pStages = &stage;
    REQUIRE(audit.validate(pi).empty());
    SECTION("binding") { b.binding = 4; }
    SECTION("count") { b.descriptorCount = 1; }
    SECTION("type") { b.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; }
    SECTION("stage") { b.stageFlags = VK_SHADER_STAGE_VERTEX_BIT; }
    audit.descriptor_layout(set, si);
    CHECK_FALSE(audit.validate(pi).empty());
}

TEST_CASE("malformed SPIR-V never produces a partial successful audit", "[renderer]") {
    PipelineValidation audit(limits());
    auto words = compile(array_shader, "array", false);
    words.push_back(0);
    std::string error;
    CHECK_FALSE(audit.shader(VK_NULL_HANDLE, words, "truncated", error));
    CHECK(error == "truncated SPIR-V instruction");
}

TEST_CASE("terrain shares three original samplers within the actual GPU budget", "[renderer]") {
    auto l = limits();
    l.maxPerStageDescriptorSamplers = 16;
    PipelineValidation audit(l);
    const auto set = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(1));
    const auto bindings = terrain_texture_bindings();
    VkDescriptorSetLayoutCreateInfo si{};
    si.bindingCount = static_cast<uint32_t>(bindings.size()); si.pBindings = bindings.data();
    audit.descriptor_layout(set, si);
    VkPipelineLayoutCreateInfo li{};
    li.setLayoutCount = 1; li.pSetLayouts = &set;
    const auto error = audit.validate(li);
    INFO(error);
    REQUIRE(error.empty());
    unsigned samplers = 0, images = 0;
    for (const auto& b : bindings) {
        if (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE) images += b.descriptorCount;
        if (b.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) samplers += b.descriptorCount;
    }
    CHECK(images == 26);
    CHECK(samplers == 3);
    const auto repeat = reinterpret_cast<VkSampler>(uintptr_t(41));
    const auto clamp = reinterpret_cast<VkSampler>(uintptr_t(42));
    const auto point = reinterpret_cast<VkSampler>(uintptr_t(43));
    const auto infos = terrain_sampler_infos(repeat, clamp, point);
    CHECK(infos[0].sampler == repeat);
    CHECK(infos[1].sampler == clamp);
    CHECK(infos[2].sampler == point);
}
