#pragma once
// The renderer objects a frame draws particles with, over a one-pixel target.

#include <catch2/catch_test_macros.hpp>

#include "gpu_probe.hpp"

#include "renderer/particle_renderer.hpp"
#include "renderer/particle_system.hpp"
#include "renderer/pipeline_validation.hpp"
#include "renderer/texture_cache.hpp"

#include <array>
#include <cstring>

namespace osc::test {

using namespace osc::renderer;

/// The renderer objects a frame uses for particles, over a one-pixel target.
/// Texel (128, 64, 192) with a chosen alpha, white ramp.
class ParticleStage {
public:
    ParticleStage(GpuProbe& gpu, u8 texel_alpha) : gpu_(gpu) {
        texture_layout_ = layout(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        scene_layout_ = layout(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        VkSamplerCreateInfo sampler{};
        sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        REQUIRE(vkCreateSampler(gpu.device(), &sampler, nullptr, &sampler_) ==
                VK_SUCCESS);
        textures_.init(gpu.device(), gpu.allocator(), gpu.command_pool(),
                       gpu.queue(), texture_layout_, sampler_, nullptr);
        const u8 texel[4] = {128, 64, 192, texel_alpha};
        const u8 white[4] = {255, 255, 255, 255};
        REQUIRE(textures_.upload_rgba("/t.dds", texel, 1, 1));
        REQUIRE(textures_.upload_rgba("/ramp.dds", white, 1, 1));
        textures_.flush_uploads();
        particles_.init(gpu.device(), gpu.allocator(), gpu.render_pass(),
                        texture_layout_, scene_layout_, sampler_);

        // OSC_SCENE_UBO: world XY is clip XY; the camera looks down -Z.
        std::array<f32, 64> scene{};
        scene[0] = scene[5] = scene[15] = 1.0f;
        scene[14] = 0.5f;
        scene[18] = 100.0f;           // eye.z
        scene[44] = scene[49] = 1.0f; // camRight = +X, camUp = +Y
        VkBufferCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = sizeof(scene);
        info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        VmaAllocationCreateInfo allocation{};
        allocation.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocation.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VmaAllocationInfo mapped{};
        REQUIRE(vmaCreateBuffer(gpu.allocator(), &info, &allocation, &scene_,
                                &scene_memory_, &mapped) == VK_SUCCESS);
        std::memcpy(mapped.pMappedData, scene.data(), sizeof(scene));
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
        VkDescriptorPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool.maxSets = pool.poolSizeCount = 1;
        pool.pPoolSizes = &size;
        REQUIRE(vkCreateDescriptorPool(gpu.device(), &pool, nullptr, &pool_) ==
                VK_SUCCESS);
        VkDescriptorSetAllocateInfo set{};
        set.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        set.descriptorPool = pool_;
        set.descriptorSetCount = 1;
        set.pSetLayouts = &scene_layout_;
        REQUIRE(vkAllocateDescriptorSets(gpu.device(), &set, &scene_set_) ==
                VK_SUCCESS);
        VkDescriptorBufferInfo buffer{scene_, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = scene_set_;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &buffer;
        vkUpdateDescriptorSets(gpu.device(), 1, &write, 0, nullptr);
    }
    ~ParticleStage() {
        vkDeviceWaitIdle(gpu_.device());
        particles_.destroy(gpu_.device(), gpu_.allocator());
        textures_.destroy(gpu_.device(), gpu_.allocator());
        vmaDestroyBuffer(gpu_.allocator(), scene_, scene_memory_);
        vkDestroyDescriptorPool(gpu_.device(), pool_, nullptr);
        vkDestroySampler(gpu_.device(), sampler_, nullptr);
        vkDestroyDescriptorSetLayout(gpu_.device(), texture_layout_, nullptr);
        vkDestroyDescriptorSetLayout(gpu_.device(), scene_layout_, nullptr);
    }

    TextureCache& textures() { return textures_; }

    Rgba over(ParticleSystem& system, const Rgba& scene) {
        particles_.update(system.build_instances(0, 0, 0), system, textures_, 0);
        return gpu_.pass(scene, [&](VkCommandBuffer commands) {
            particles_.render(commands, scene_set_, 0);
        });
    }

    /// The same for those that bend what is behind them, which is this texture.
    Rgba bent_over(ParticleSystem& system, const Rgba& scene, const char* behind) {
        particles_.update(system.build_instances(0, 0, 0), system, textures_, 0);
        return gpu_.pass(scene, [&](VkCommandBuffer commands) {
            if (particles_.bends())
                particles_.render_bends(commands, scene_set_, textures_.get(behind)->descriptor_set, 0);
        });
    }

private:
    VkDescriptorSetLayout layout(VkDescriptorType type) {
        VkDescriptorSetLayoutBinding binding{};
        binding.descriptorType = type;
        binding.descriptorCount = 1;
        binding.stageFlags =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = 1;
        info.pBindings = &binding;
        VkDescriptorSetLayout out = VK_NULL_HANDLE;
        REQUIRE(checked_descriptor_set_layout(gpu_.device(), &info, nullptr,
                                              &out) == VK_SUCCESS);
        return out;
    }

    GpuProbe& gpu_;
    VkDescriptorSetLayout texture_layout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout scene_layout_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkBuffer scene_ = VK_NULL_HANDLE;
    VmaAllocation scene_memory_ = nullptr;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet scene_set_ = VK_NULL_HANDLE;
    TextureCache textures_;
    ParticleRenderer particles_;
};

} // namespace osc::test
