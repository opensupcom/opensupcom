#pragma once

#include <vulkan/vulkan.h>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace osc::renderer {

// Checks pipelines against the device's limits before they are made. It does not see what is
// wrong when something is drawn. Every pipeline has to go through it; a test looks for others
// in the source.
class PipelineValidation {
public:
    explicit PipelineValidation(VkPhysicalDeviceLimits limits) : limits_(limits) {}
    void descriptor_layout(VkDescriptorSetLayout handle,
                           const VkDescriptorSetLayoutCreateInfo& info);
    void pipeline_layout(VkPipelineLayout handle,
                         const VkPipelineLayoutCreateInfo& info);
    bool shader(VkShaderModule handle, std::span<const uint32_t> words,
                const char* name, std::string& error);
    std::string validate(const VkPipelineLayoutCreateInfo& info) const;
    std::string validate(const VkGraphicsPipelineCreateInfo& info) const;
    std::string shader_names(const VkGraphicsPipelineCreateInfo& info) const;
private:
    struct Resource { uint32_t set, binding, count; VkDescriptorType type; };
    struct Shader { std::string name; std::vector<Resource> resources; };
    VkPhysicalDeviceLimits limits_;
    std::map<VkDescriptorSetLayout, std::vector<VkDescriptorSetLayoutBinding>> sets_;
    std::map<VkPipelineLayout, std::vector<VkDescriptorSetLayout>> layouts_;
    std::map<VkShaderModule, Shader> shaders_;
};

void begin_pipeline_validation(VkDevice device, const VkPhysicalDeviceLimits& limits);
void end_pipeline_validation(VkDevice device);
bool pipeline_validation_succeeded(VkDevice device);
VkResult checked_descriptor_set_layout(VkDevice, const VkDescriptorSetLayoutCreateInfo*,
                                      const VkAllocationCallbacks*, VkDescriptorSetLayout*);
VkResult checked_pipeline_layout(VkDevice, const VkPipelineLayoutCreateInfo*,
                                const VkAllocationCallbacks*, VkPipelineLayout*);
VkResult checked_shader_module(VkDevice, const VkShaderModuleCreateInfo*,
                              const VkAllocationCallbacks*, VkShaderModule*, const char* name);
VkResult checked_graphics_pipelines(VkDevice, VkPipelineCache, uint32_t,
                                   const VkGraphicsPipelineCreateInfo*,
                                   const VkAllocationCallbacks*, VkPipeline*);
} // namespace osc::renderer
