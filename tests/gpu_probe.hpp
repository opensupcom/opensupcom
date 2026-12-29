#pragma once
// Draws with the renderer's own shaders and settings into one pixel and reads it back, to
// answer one question: with this light, this eye and this texel, what comes out? Needs no
// window and no game. Without a Vulkan driver instance() is null, and the test skips with
// reason().

#include "core/types.hpp"
#include "renderer/pipeline_builder.hpp"

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace osc::test {

struct Rgba {
    f32 r = 0, g = 0, b = 0, a = 0;
};

class GpuProbe {
public:
    /// One device for the process, created on first use.
    static GpuProbe* instance();
    static const std::string& reason();

    struct Resource {
        /// Image and Sampler are the two halves of a Texture, for programs
        /// that bind them apart (terrain_frag).
        enum class Kind { Texture, Cube, Uniform, Storage, Image, Sampler };
        u32 binding = 0;
        Kind kind = Kind::Texture;
        /// The rows of a texture one after the other (any width); six for a cube,
        /// one per face in +X -X +Y -Y +Z -Z order.
        std::vector<Rgba> texels;
        std::vector<u8> bytes;
        u32 rows = 1;
    };
    using Set = std::vector<Resource>;

    struct Draw {
        const char* vertex_glsl = nullptr;
        const char* fragment_glsl = nullptr;
        /// Blend, cull and write mask under test. Shaders, vertex input, push
        /// constants and layouts are filled in by the probe.
        renderer::PipelineBuilder state;
        std::vector<VkVertexInputBindingDescription> bindings;
        std::vector<VkVertexInputAttributeDescription> attributes;
        std::vector<std::vector<u8>> vertex_buffers; ///< one per binding
        std::vector<Set> sets;
        std::vector<u8> push;
        u32 vertex_count = 0;
        std::vector<u16> indices; ///< instead of vertex_count
        u32 instance_count = 1;
        Rgba destination; ///< what is in the target before the draw
    };

    /// The target pixel after the draw, in a float target: the shader's own
    /// value, above one or below zero if it says so. A fragment that discards
    /// leaves `destination`, so use an impossible destination to detect one.
    Rgba pixel(const Draw& draw);

    /// The target pixel after `record`, which is called inside a render pass
    /// on render_pass() with viewport and scissor set. For whole renderer
    /// objects that bring their own pipelines. The target has the scene's
    /// format, so every step clamps to [0, 1] as in a frame.
    Rgba pass(const Rgba& destination,
              const std::function<void(VkCommandBuffer)>& record);
    VkRenderPass render_pass() const { return scene_pass_; }

    VkDevice device() const { return device_; }
    VkPhysicalDevice physical_device() const { return physical_; }
    VmaAllocator allocator() const { return allocator_; }
    VkQueue queue() const { return queue_; }
    VkCommandPool command_pool() const { return pool_; }

    ~GpuProbe();

private:
    GpuProbe() = default;
    bool init(std::string& why);
    VkCommandBuffer begin_commands();
    void submit_and_wait(VkCommandBuffer commands); ///< and free it
    VkShaderModule module_for(const char* source, bool vertex);

    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        void* mapped = nullptr;
    };
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
        VkImageView view = VK_NULL_HANDLE;
    };
    Buffer make_buffer(const void* data, VkDeviceSize size,
                       VkBufferUsageFlags usage);
    Image make_image(u32 width, u32 height, u32 layers,
                     VkImageUsageFlags usage, VkFormat format);
    Rgba run_pass(bool scene, const Rgba& destination,
                  const std::function<void(VkCommandBuffer)>& record);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkRenderPass value_pass_ = VK_NULL_HANDLE;
    VkRenderPass scene_pass_ = VK_NULL_HANDLE;
    std::map<std::pair<const char*, bool>, VkShaderModule> modules_;
};

} // namespace osc::test
