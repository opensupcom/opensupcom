#pragma once
// A flat piece of ground of 64 by 64 ogrids seen from straight above, one pixel to
// the ogrid, on a real device: what is drawn over it in the scene pass, read back.
#include <catch2/catch_test_macros.hpp>

#include "gpu_probe.hpp"
#include "renderer/pipeline_validation.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>

namespace osc::test {

inline void must(VkResult r) { REQUIRE(r == VK_SUCCESS); }

class GroundProbe {
public:
    static constexpr u32 SIZE = 64;

    explicit GroundProbe(GpuProbe& probe) : gpu(probe), dev(probe.device()) {
        color = image(COLOR, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
        depth = image(DEPTH, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                      VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);

        std::array<VkAttachmentDescription, 2> att{};
        att[0].format = COLOR;
        att[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        att[1].format = DEPTH;
        att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        for (auto& a : att) {
            a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.loadOp = a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        }
        const VkAttachmentReference c{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference d{
            1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &c;
        sub.pDepthStencilAttachment = &d;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = static_cast<u32>(att.size());
        rp.pAttachments = att.data();
        rp.subpassCount = 1;
        rp.pSubpasses = &sub;
        must(vkCreateRenderPass(dev, &rp, nullptr, &pass));

        const std::array<VkImageView, 2> views{color.view, depth.view};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = pass;
        fb.attachmentCount = static_cast<u32>(views.size());
        fb.pAttachments = views.data();
        fb.width = fb.height = SIZE;
        fb.layers = 1;
        must(vkCreateFramebuffer(dev, &fb, nullptr, &frame));

        // The scene's constants, of which only the matrix is read: x to the
        // right, z down, and the ground (y 0) at half the depth.
        std::array<f32, 128> scene{};
        const f32 s = 2.0f / SIZE;
        const f32 m[16] = {s, 0, 0, 0,  0, 0, -1.0f / 1024, 0,
                           0, s, 0, 0,  -1, -1, 0.5f, 1};
        std::copy(std::begin(m), std::end(m), scene.begin());
        ubo = buffer(sizeof(scene), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        std::memcpy(ubo.mapped, scene.data(), sizeof(scene));
        read = buffer(SIZE * SIZE * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

        const VkDescriptorSetLayoutBinding bind{
            0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo lay{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        lay.bindingCount = 1;
        lay.pBindings = &bind;
        must(renderer::checked_descriptor_set_layout(dev, &lay, nullptr, &layout));
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
        VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets = pc.poolSizeCount = 1;
        pc.pPoolSizes = &size;
        must(vkCreateDescriptorPool(dev, &pc, nullptr, &pool));
        VkDescriptorSetAllocateInfo sa{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sa.descriptorPool = pool;
        sa.descriptorSetCount = 1;
        sa.pSetLayouts = &layout;
        must(vkAllocateDescriptorSets(dev, &sa, &set));
        const VkDescriptorBufferInfo info{ubo.buffer, 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w.pBufferInfo = &info;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }

    ~GroundProbe() {
        vkDeviceWaitIdle(dev);
        vkDestroyDescriptorPool(dev, pool, nullptr);
        vkDestroyDescriptorSetLayout(dev, layout, nullptr);
        vkDestroyFramebuffer(dev, frame, nullptr);
        vkDestroyRenderPass(dev, pass, nullptr);
        for (auto& i : {color, depth}) {
            vkDestroyImageView(dev, i.view, nullptr);
            vmaDestroyImage(gpu.allocator(), i.image, i.memory);
        }
        for (auto& b : {ubo, read})
            vmaDestroyBuffer(gpu.allocator(), b.buffer, b.memory);
    }

    GroundProbe(const GroundProbe&) = delete;
    GroundProbe& operator=(const GroundProbe&) = delete;

    VkRenderPass render_pass() const { return pass; }
    VkDescriptorSetLayout scene_layout() const { return layout; }

    /// Seen from the side: what stands on the ground is moved along x by so much of
    /// the picture for every 1024 it is high. The ground stays where it is.
    void lean(f32 x) { static_cast<f32*>(ubo.mapped)[4] = x / 1024; }

    std::array<f32, 16> view_proj() const {
        std::array<f32, 16> out{};
        std::memcpy(out.data(), ubo.mapped, sizeof(out));
        return out;
    }

    /// What `inside` draws over ground of this colour, with the scene's constants.
    void draw(const std::function<void(VkCommandBuffer, VkDescriptorSet)>& inside,
              std::array<f32, 4> ground = {0, 0, 0, 1}) {
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = gpu.command_pool();
        ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ca.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        must(vkAllocateCommandBuffers(dev, &ca, &cmd));
        VkCommandBufferBeginInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cb.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        must(vkBeginCommandBuffer(cmd, &cb));
        std::array<VkClearValue, 2> clear{};
        clear[0].color = {{ground[0], ground[1], ground[2], ground[3]}};
        clear[1].depthStencil = {0.5f, 0};
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = pass;
        rb.framebuffer = frame;
        rb.renderArea.extent = {SIZE, SIZE};
        rb.clearValueCount = static_cast<u32>(clear.size());
        rb.pClearValues = clear.data();
        vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport view{0, 0, SIZE, SIZE, 0, 1};
        vkCmdSetViewport(cmd, 0, 1, &view);
        vkCmdSetScissor(cmd, 0, 1, &rb.renderArea);
        inside(cmd, set);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {SIZE, SIZE, 1};
        vkCmdCopyImageToBuffer(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               read.buffer, 1, &copy);
        must(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        must(vkQueueSubmit(gpu.queue(), 1, &submit, VK_NULL_HANDLE));
        must(vkQueueWaitIdle(gpu.queue()));
        vmaInvalidateAllocation(gpu.allocator(), read.memory, 0, VK_WHOLE_SIZE);
        vkFreeCommandBuffers(dev, gpu.command_pool(), 1, &cmd);
    }

    /// r, g, b, a of the pixel over a point of the ground.
    std::array<u8, 4> at(f32 x, f32 z) const {
        const auto* p = static_cast<const u8*>(read.mapped) +
                        (static_cast<u32>(z) * SIZE + static_cast<u32>(x)) * 4;
        return {p[0], p[1], p[2], p[3]};
    }

private:
    static constexpr VkFormat COLOR = VK_FORMAT_R8G8B8A8_UNORM;
    static constexpr VkFormat DEPTH = VK_FORMAT_D32_SFLOAT_S8_UINT;
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        VkImageView view = VK_NULL_HANDLE;
    };
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation memory = nullptr;
        void* mapped = nullptr;
    };

    Image image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
        Image out;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = format;
        ci.extent = {SIZE, SIZE, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = usage;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        must(vmaCreateImage(gpu.allocator(), &ci, &ai, &out.image, &out.memory,
                            nullptr));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = out.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = format;
        vi.subresourceRange = {aspect, 0, 1, 0, 1};
        must(vkCreateImageView(dev, &vi, nullptr, &out.view));
        return out;
    }
    Buffer buffer(VkDeviceSize size, VkBufferUsageFlags usage) {
        Buffer out;
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size = size;
        ci.usage = usage;
        VmaAllocationCreateInfo ai{};
        ai.usage = VMA_MEMORY_USAGE_CPU_ONLY;
        ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        VmaAllocationInfo info{};
        must(vmaCreateBuffer(gpu.allocator(), &ci, &ai, &out.buffer, &out.memory,
                             &info));
        out.mapped = info.pMappedData;
        return out;
    }

    GpuProbe& gpu;
    VkDevice dev;
    Image color, depth;
    Buffer ubo, read;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer frame = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
};

} // namespace osc::test
