#include "renderer/pipeline_validation.hpp"
#include <spdlog/spdlog.h>
#include <algorithm>
#include <array>
#include <mutex>

namespace osc::renderer {
namespace {
std::mutex audit_mutex;
std::map<VkDevice, PipelineValidation> audits;
std::map<VkDevice, bool> failures;
std::string exceeds(const char* name, uint64_t used, uint32_t limit) {
    return used > limit ? std::string(name) + ": required=" + std::to_string(used)
        + " supported=" + std::to_string(limit) : "";
}
VkResult rejected(VkDevice device, const std::string& reason) {
    failures[device] = true;
    spdlog::error("[pipeline-validation] {}", reason);
    return VK_ERROR_VALIDATION_FAILED_EXT;
}
}

void PipelineValidation::descriptor_layout(VkDescriptorSetLayout h,
    const VkDescriptorSetLayoutCreateInfo& info) {
    auto& out = sets_[h];
    out.clear();
    if (info.bindingCount) out.assign(info.pBindings, info.pBindings + info.bindingCount);
    // The pointer is not needed here.
    for (auto& binding : out) binding.pImmutableSamplers = nullptr;
}
void PipelineValidation::pipeline_layout(VkPipelineLayout h,
    const VkPipelineLayoutCreateInfo& info) {
    auto& out = layouts_[h];
    out.clear();
    if (info.setLayoutCount) out.assign(info.pSetLayouts, info.pSetLayouts + info.setLayoutCount);
}
bool PipelineValidation::shader(VkShaderModule h, std::span<const uint32_t> w,
    const char* name, std::string& error) {
    if (w.size() < 5 || w[0] != 0x07230203) {
        error = "invalid SPIR-V header"; return false;
    }
    std::map<uint32_t, uint32_t> sets, bindings;
    std::map<uint32_t, std::vector<uint32_t>> types;
    std::map<uint32_t, uint32_t> variables, constants;
    std::map<uint32_t, uint32_t> blocks;
    for (size_t i = 5; i < w.size();) {
        const auto n = w[i] >> 16, op = w[i] & 0xffff;
        if (!n || n > w.size() - i) {
            error = "truncated SPIR-V instruction"; return false;
        }
        if (op == 71 && n == 4) { // OpDecorate / Binding / DescriptorSet
            if (w[i+2] == 33) bindings[w[i+1]] = w[i+3];
            if (w[i+2] == 34) sets[w[i+1]] = w[i+3];
        }
        if (op == 71 && n == 3 && (w[i+2] == 2 || w[i+2] == 3))
            blocks[w[i+1]] = w[i+2]; // Block / BufferBlock
        if (op >= 19 && op <= 33 && n >= 2)
            types[w[i+1]] = std::vector<uint32_t>(w.begin()+i, w.begin()+i+n);
        if (op == 43 && n == 4) constants[w[i+2]] = w[i+3]; // 32-bit OpConstant
        if (op == 59 && n >= 4) variables[w[i+2]] = w[i+1]; // OpVariable
        i += n;
    }
    Shader out{name, {}};
    for (const auto& [id, set] : sets) {
        if (!bindings.contains(id)) { error = "descriptor without Binding"; return false; }
        if (auto e = exceeds("shader maxBoundDescriptorSets", uint64_t(set)+1,
                             limits_.maxBoundDescriptorSets); !e.empty()) {
            error = out.name + " " + e; return false;
        }
        if (!variables.contains(id) || !types.contains(variables.at(id))) {
            error = "descriptor without variable/pointer type"; return false;
        }
        const auto& pointer = types.at(variables.at(id));
        if ((pointer[0]&0xffff) != 32 || pointer.size() != 4) {
            error = "descriptor has non-pointer type"; return false;
        }
        uint32_t type = pointer[3];
        uint64_t count = 1;
        while (types.contains(type) && (types.at(type)[0]&0xffff) == 28) {
            const auto& array = types.at(type);
            if (array.size() != 4 || !constants.contains(array[3]) || !constants.at(array[3])) {
                error = "descriptor array requires a fixed positive count"; return false;
            }
            count *= constants.at(array[3]);
            if (count > UINT32_MAX) { error = "descriptor array count overflow"; return false; }
            type = array[2];
        }
        if (!types.contains(type)) { error = "missing descriptor type"; return false; }
        const auto& t = types.at(type);
        VkDescriptorType descriptor;
        switch (t[0]&0xffff) {
        case 26: descriptor = VK_DESCRIPTOR_TYPE_SAMPLER; break;
        case 27: descriptor = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; break;
        case 25: // OpTypeImage: Dim at +3, Sampled at +7
            if (t.size() < 9) { error = "truncated image type"; return false; }
            if (t[3] == 6) descriptor = VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
            else if (t[3] == 5) descriptor = t[7] == 2
                ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
            else descriptor = t[7] == 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            break;
        case 30:
            if (pointer[2] == 12 || (blocks.contains(type) && blocks.at(type) == 3))
                descriptor = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            else if (pointer[2] == 2 && blocks.contains(type) && blocks.at(type) == 2)
                descriptor = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            else { error = "unrecognized buffer storage class"; return false; }
            break;
        default: error = "descriptor type outside fixed Vulkan 1.0 contract"; return false;
        }
        out.resources.push_back({set, bindings.at(id), static_cast<uint32_t>(count), descriptor});
    }
    if (h != VK_NULL_HANDLE) shaders_.insert_or_assign(h, std::move(out));
    error.clear();
    return true;
}

std::string PipelineValidation::validate(const VkPipelineLayoutCreateInfo& info) const {
    if (auto e = exceeds("maxBoundDescriptorSets", info.setLayoutCount,
                         limits_.maxBoundDescriptorSets); !e.empty()) return e;
    for (uint32_t i = 0; i < info.pushConstantRangeCount; ++i) {
        const auto& r = info.pPushConstantRanges[i];
        if (auto e = exceeds("maxPushConstantsSize", uint64_t(r.offset)+r.size,
                             limits_.maxPushConstantsSize); !e.empty()) return e;
    }
    // All of the layout, not only what a shader uses. A combined sampler counts as a sampler
    // and as an image. https://docs.vulkan.org/spec/latest/chapters/descriptorsets.html
    using Counts = std::array<uint64_t, 6>;
    Counts total{};
    std::array<Counts, 6> stages{};
    uint64_t dynamic_uniform = 0, dynamic_storage = 0;
    for (uint32_t i = 0; i < info.setLayoutCount; ++i) {
        auto it = sets_.find(info.pSetLayouts[i]);
        if (it == sets_.end()) return "unregistered descriptor set layout at set=" + std::to_string(i);
        for (const auto& b : it->second) {
            Counts count{};
            switch (b.descriptorType) {
            case VK_DESCRIPTOR_TYPE_SAMPLER: count[0] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
                count[0] = count[1] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
            case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: count[1] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: count[2] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
                dynamic_uniform += b.descriptorCount; [[fallthrough]];
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: count[3] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                dynamic_storage += b.descriptorCount; [[fallthrough]];
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: count[4] = b.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: count[5] = b.descriptorCount; break;
            default: return "descriptor type outside the Vulkan 1.0 audit contract";
            }
            for (size_t c = 0; c < count.size(); ++c) {
                total[c] += count[c];
                for (size_t s = 0; s < stages.size(); ++s)
                    if (b.stageFlags & (1u << s)) stages[s][c] += count[c];
            }
        }
    }
    total[3] -= dynamic_uniform;
    total[4] -= dynamic_storage;
    const Counts total_limits{limits_.maxDescriptorSetSamplers,
        limits_.maxDescriptorSetSampledImages, limits_.maxDescriptorSetStorageImages,
        limits_.maxDescriptorSetUniformBuffers, limits_.maxDescriptorSetStorageBuffers,
        limits_.maxDescriptorSetInputAttachments};
    const Counts stage_limits{limits_.maxPerStageDescriptorSamplers,
        limits_.maxPerStageDescriptorSampledImages, limits_.maxPerStageDescriptorStorageImages,
        limits_.maxPerStageDescriptorUniformBuffers, limits_.maxPerStageDescriptorStorageBuffers,
        limits_.maxPerStageDescriptorInputAttachments};
    constexpr const char* names[]{"samplers", "sampled images", "storage images",
                                "uniform buffers", "storage buffers", "input attachments"};
    for (size_t c = 0; c < total.size(); ++c) {
        if (auto e = exceeds(names[c], total[c], total_limits[c]); !e.empty()) return "layout " + e;
        for (size_t s = 0; s < stages.size(); ++s)
            if (auto e = exceeds(names[c], stages[s][c], stage_limits[c]); !e.empty())
                return "stage=" + std::to_string(1u << s) + " " + e;
    }
    // For maxPerStageResources it counts once, because samplers are not among them.
    for (const auto& stage : stages) {
        uint64_t resources = 0;
        for (size_t c = 1; c < stage.size(); ++c) resources += stage[c];
        if (auto e = exceeds("maxPerStageResources", resources, limits_.maxPerStageResources);
            !e.empty()) return e;
    }
    if (auto e = exceeds("maxDescriptorSetUniformBuffersDynamic", dynamic_uniform,
        limits_.maxDescriptorSetUniformBuffersDynamic); !e.empty()) return e;
    return exceeds("maxDescriptorSetStorageBuffersDynamic", dynamic_storage,
                   limits_.maxDescriptorSetStorageBuffersDynamic);
}

std::string PipelineValidation::validate(const VkGraphicsPipelineCreateInfo& info) const {
    auto layout = layouts_.find(info.layout);
    if (layout == layouts_.end()) return "unregistered pipeline layout";
    for (uint32_t s = 0; s < info.stageCount; ++s) {
        const auto& stage = info.pStages[s];
        auto shader = shaders_.find(stage.module);
        if (shader == shaders_.end()) return "unregistered shader module";
        for (auto resource : shader->second.resources) {
            const auto label = shader->second.name + " set=" + std::to_string(resource.set)
                + " binding=" + std::to_string(resource.binding);
            if (resource.set >= layout->second.size()) return label + " missing descriptor set";
            const auto& set = sets_.at(layout->second[resource.set]);
            auto binding = std::find_if(set.begin(), set.end(), [&](const auto& b) {
                return b.binding == resource.binding;
            });
            if (binding == set.end() || !binding->descriptorCount) return label + " missing binding";
            if (!(binding->stageFlags & stage.stage)) return label + " inaccessible to shader stage";
            if (binding->descriptorCount < resource.count) return label + " descriptor array too short";
            auto type = binding->descriptorType;
            if (type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC) type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            if (type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            if (type != resource.type) return label + " descriptor type mismatch";
        }
    }
    if (const auto* v = info.pVertexInputState) {
        if (auto e = exceeds("maxVertexInputAttributes", v->vertexAttributeDescriptionCount,
                             limits_.maxVertexInputAttributes); !e.empty()) return e;
        if (auto e = exceeds("maxVertexInputBindings", v->vertexBindingDescriptionCount,
                             limits_.maxVertexInputBindings); !e.empty()) return e;
        for (uint32_t i = 0; i < v->vertexAttributeDescriptionCount; ++i) {
            const auto& a = v->pVertexAttributeDescriptions[i];
            if (auto e = exceeds("vertex location", uint64_t(a.location)+1,
                                 limits_.maxVertexInputAttributes); !e.empty()) return e;
            if (auto e = exceeds("maxVertexInputAttributeOffset", a.offset,
                                 limits_.maxVertexInputAttributeOffset); !e.empty()) return e;
        }
        for (uint32_t i = 0; i < v->vertexBindingDescriptionCount; ++i) {
            const auto& b = v->pVertexBindingDescriptions[i];
            if (auto e = exceeds("vertex binding", uint64_t(b.binding)+1,
                                 limits_.maxVertexInputBindings); !e.empty()) return e;
            if (auto e = exceeds("maxVertexInputBindingStride", b.stride,
                                 limits_.maxVertexInputBindingStride); !e.empty()) return e;
        }
    }
    if (info.pColorBlendState)
        return exceeds("maxColorAttachments", info.pColorBlendState->attachmentCount,
                       limits_.maxColorAttachments);
    return {};
}
std::string PipelineValidation::shader_names(const VkGraphicsPipelineCreateInfo& info) const {
    std::string names;
    for (uint32_t i = 0; i < info.stageCount; ++i) {
        if (!names.empty()) names += " + ";
        auto it = shaders_.find(info.pStages[i].module);
        names += it == shaders_.end() ? "unregistered" : it->second.name;
    }
    return names;
}

void begin_pipeline_validation(VkDevice d, const VkPhysicalDeviceLimits& limits) {
    std::lock_guard lock(audit_mutex);
    audits.insert_or_assign(d, PipelineValidation(limits));
    failures[d] = false;
    spdlog::info("[pipeline-validation] device maxBoundDescriptorSets={} maxVertexInputAttributes={}",
                 limits.maxBoundDescriptorSets, limits.maxVertexInputAttributes);
}
void end_pipeline_validation(VkDevice d) {
    std::lock_guard lock(audit_mutex);
    audits.erase(d);
    failures.erase(d);
}
bool pipeline_validation_succeeded(VkDevice d) {
    std::lock_guard lock(audit_mutex);
    return audits.contains(d) && !failures.at(d);
}
VkResult checked_descriptor_set_layout(VkDevice d, const VkDescriptorSetLayoutCreateInfo* ci,
    const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
    std::lock_guard lock(audit_mutex);
    *out = VK_NULL_HANDLE;
    if (!audits.contains(d)) return rejected(d, "device not registered");
    if (ci->flags || ci->pNext) return rejected(d, "extended descriptor layout needs audit support");
    const auto result = vkCreateDescriptorSetLayout(d, ci, a, out);
    if (result != VK_SUCCESS) failures[d] = true;
    if (result == VK_SUCCESS) audits.at(d).descriptor_layout(*out, *ci);
    return result;
}
VkResult checked_pipeline_layout(VkDevice d, const VkPipelineLayoutCreateInfo* ci,
    const VkAllocationCallbacks* a, VkPipelineLayout* out) {
    std::lock_guard lock(audit_mutex);
    *out = VK_NULL_HANDLE;
    if (!audits.contains(d)) return rejected(d, "device not registered");
    if (auto error = audits.at(d).validate(*ci); !error.empty()) return rejected(d, error);
    const auto result = vkCreatePipelineLayout(d, ci, a, out);
    if (result != VK_SUCCESS) failures[d] = true;
    if (result == VK_SUCCESS) audits.at(d).pipeline_layout(*out, *ci);
    return result;
}
VkResult checked_shader_module(VkDevice d, const VkShaderModuleCreateInfo* ci,
    const VkAllocationCallbacks* a, VkShaderModule* out, const char* name) {
    std::lock_guard lock(audit_mutex);
    *out = VK_NULL_HANDLE;
    if (!audits.contains(d)) return rejected(d, "device not registered");
    // Before the driver sees even the shader.
    std::string error;
    auto& audit = audits.at(d);
    if (!audit.shader(VK_NULL_HANDLE, {ci->pCode, ci->codeSize / 4}, name, error))
        return rejected(d, error);
    const auto result = vkCreateShaderModule(d, ci, a, out);
    if (result != VK_SUCCESS) failures[d] = true;
    if (result == VK_SUCCESS) audit.shader(*out, {ci->pCode, ci->codeSize / 4}, name, error);
    return result;
}
VkResult checked_graphics_pipelines(VkDevice d, VkPipelineCache cache, uint32_t n,
    const VkGraphicsPipelineCreateInfo* ci, const VkAllocationCallbacks* a, VkPipeline* out) {
    std::lock_guard lock(audit_mutex);
    std::fill_n(out, n, VK_NULL_HANDLE);
    if (!audits.contains(d)) return rejected(d, "device not registered");
    auto& audit = audits.at(d);
    for (uint32_t i = 0; i < n; ++i)
        if (auto error = audit.validate(ci[i]); !error.empty())
            return rejected(d, audit.shader_names(ci[i]) + ": " + error);
    const auto result = vkCreateGraphicsPipelines(d, cache, n, ci, a, out);
    if (result != VK_SUCCESS) failures[d] = true;
    for (uint32_t i = 0; i < n; ++i)
        spdlog::info("[pipeline-validation] shaders={} result={}",
                     audit.shader_names(ci[i]), static_cast<int>(result));
    return result;
}
} // namespace osc::renderer
