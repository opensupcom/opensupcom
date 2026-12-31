#include "renderer/cartographic_renderer.hpp"
#include "renderer/draw_counter.hpp"

#include "core/game_profile.hpp"
#include "map/terrain.hpp"
#include "renderer/cartographic_map.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/sampled_attachment.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/ui_viewport.hpp"
#include "renderer/vision_renderer.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>

namespace osc::renderer {

namespace {

struct MapPush {
    f32 view_proj[16];
    f32 map[4]; ///< width, depth, height of the quad, FAF's effect file
};
struct EdgePush {
    i32 rect[4];
};
struct LinePush {
    f32 ends[4];
    f32 color[4];
    f32 size[4]; ///< width and height of the view, width of the line
};
constexpr VkDeviceSize UBO_BYTES = 256; // SceneUBO, renderer.cpp
constexpr VkShaderStageFlags BOTH =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

} // namespace

void CartographicRenderer::init(VkDevice device, VmaAllocator allocator,
                                VkRenderPass frame_pass,
                                VkSampleCountFlagBits samples,
                                VkRenderPass screen_pass,
                                VkDescriptorSetLayout texture,
                                VkDescriptorSetLayout scene_ubo,
                                VkFormat color, VkFormat depth,
                                VkSampler sampler) {
    device_ = device;
    allocator_ = allocator;
    frame_pass_ = frame_pass;
    samples_ = samples;
    texture_layout_ = texture;
    ubo_layout_ = scene_ubo;
    color_format_ = color;
    depth_format_ = depth;
    sampler_ = sampler;

    const std::array<VkDescriptorPoolSize, 2> sizes{{
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_VIEWS},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, MAX_VIEWS * FRAMES_IN_FLIGHT}}};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = MAX_VIEWS * (1 + FRAMES_IN_FLIGHT);
    pool.poolSizeCount = static_cast<u32>(sizes.size());
    pool.pPoolSizes = sizes.data();
    if (vkCreateDescriptorPool(device, &pool, nullptr, &pool_) != VK_SUCCESS) {
        spdlog::error("CartographicRenderer: no descriptor pool");
        return;
    }

    const std::array<VkShaderModule, 6> modules{
        compile_glsl(device, shaders::cartographic_map_vert,
                     "cartographic_map.vert", true),
        compile_glsl(device, shaders::cartographic_map_frag,
                     "cartographic_map.frag", false),
        compile_glsl(device, shaders::vision_overlay_vert,
                     "vision_overlay.vert", true),
        compile_glsl(device, shaders::cartographic_edge_frag,
                     "cartographic_edge.frag", false),
        compile_glsl(device, shaders::cartographic_line_vert,
                     "cartographic_line.vert", true),
        compile_glsl(device, shaders::cartographic_line_frag,
                     "cartographic_line.frag", false)};
    if (std::find(modules.begin(), modules.end(), VkShaderModule{}) ==
        modules.end()) {
        // Terrain_Stage0 writes the depth the fog's volumes are held against.
        map_pipeline_ = PipelineBuilder()
            .set_shaders(modules[0], modules[1])
            .set_depth_test(true, true)
            .set_depth_compare(VK_COMPARE_OP_ALWAYS)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(MapPush), BOTH)
            .add_descriptor_set_layout(texture)
            .add_descriptor_set_layout(texture)
            .build(device, frame_pass, &map_layout_);
        edge_pipeline_ = PipelineBuilder()
            .set_shaders(modules[2], modules[3])
            .set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(EdgePush), VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(texture)
            .build(device, screen_pass, &edge_layout_);
        line_pipeline_ = PipelineBuilder()
            .set_shaders(modules[4], modules[5])
            .set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(LinePush), BOTH)
            .build(device, screen_pass, &line_layout_);
    } else {
        spdlog::error("CartographicRenderer: shader compilation failed");
    }
    for (VkShaderModule m : modules)
        if (m) vkDestroyShaderModule(device, m, nullptr);
}

void CartographicRenderer::free_picture(Target& target) {
    if (target.framebuffer)
        vkDestroyFramebuffer(device_, target.framebuffer, nullptr);
    for (AllocatedImage* image : {&target.color, &target.depth}) {
        if (image->view) vkDestroyImageView(device_, image->view, nullptr);
        if (image->image)
            vmaDestroyImage(allocator_, image->image, image->allocation);
        *image = {};
    }
    target.sampled.free(device_, allocator_);
    target.framebuffer = VK_NULL_HANDLE;
    target.width = target.height = 0;
}

void CartographicRenderer::destroy() {
    if (!device_) return;
    for (Target& target : targets_) {
        free_picture(target);
        for (AllocatedBuffer& buffer : target.ubo)
            if (buffer.buffer)
                vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
    }
    targets_.clear();
    views_.clear();
    for (VkPipeline* p : {&map_pipeline_, &edge_pipeline_, &line_pipeline_}) {
        if (*p) vkDestroyPipeline(device_, *p, nullptr);
        *p = VK_NULL_HANDLE;
    }
    for (VkPipelineLayout* l : {&map_layout_, &edge_layout_, &line_layout_}) {
        if (*l) vkDestroyPipelineLayout(device_, *l, nullptr);
        *l = VK_NULL_HANDLE;
    }
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
}

void CartographicRenderer::set_map(const map::Terrain& terrain,
                                   TextureCache& textures) {
    const CartographicMap map = build_cartographic_map(terrain);
    map_ = {map.map_width, map.map_height, map.plane_y};
    const auto heights = map.elevation_rgba();
    const auto lookup = map.lookup_rgba();
    const auto* e = textures.upload_rgba("__cartographic_elevation",
                                         heights.data(), map.width, map.height,
                                         VK_NULL_HANDLE, TextureLife::Scene);
    const auto* l = textures.upload_rgba("__cartographic_lookup", lookup.data(),
                                         CartographicMap::STEPS, 1,
                                         VK_NULL_HANDLE, TextureLife::Scene);
    elevation_ = e ? e->descriptor_set : VK_NULL_HANDLE;
    lookup_ = l ? l->descriptor_set : VK_NULL_HANDLE;
}

bool CartographicRenderer::make_target(Target& target, u32 width, u32 height) {
    const auto image = [&](AllocatedImage& out, VkFormat format,
                           VkImageUsageFlags usage, VkImageAspectFlags aspect) {
        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = format;
        ci.extent = {width, height, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = usage;
        VmaAllocationCreateInfo alloc{};
        alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        if (vmaCreateImage(allocator_, &ci, &alloc, &out.image, &out.allocation,
                           nullptr) != VK_SUCCESS)
            return false;
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = out.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {aspect, 0, 1, 0, 1};
        return vkCreateImageView(device_, &view, nullptr, &out.view) ==
               VK_SUCCESS;
    };
    if (target.framebuffer) vkDeviceWaitIdle(device_); // still sampled
    free_picture(target);
    if (!image(target.color, color_format_,
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
               VK_IMAGE_ASPECT_COLOR_BIT))
        return false;
    std::vector<VkImageView> views;
    if (samples_ == VK_SAMPLE_COUNT_1_BIT) {
        if (!image(target.depth, depth_format_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                   VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
            return false;
        views = {target.color.view, target.depth.view};
    } else {
        if (!target.sampled.make(device_, allocator_, {width, height}, color_format_,
                                 depth_format_, samples_, false))
            return false;
        views = {target.sampled.color.view, target.sampled.depth.view, target.color.view};
    }
    VkFramebufferCreateInfo fb{};
    fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fb.renderPass = frame_pass_;
    fb.attachmentCount = static_cast<u32>(views.size());
    fb.pAttachments = views.data();
    fb.width = width;
    fb.height = height;
    fb.layers = 1;
    if (vkCreateFramebuffer(device_, &fb, nullptr, &target.framebuffer) !=
        VK_SUCCESS)
        return false;

    if (!target.picture) {
        std::array<VkDescriptorSetLayout, 1 + FRAMES_IN_FLIGHT> layouts;
        layouts.fill(ubo_layout_);
        layouts[0] = texture_layout_;
        std::array<VkDescriptorSet, 1 + FRAMES_IN_FLIGHT> sets{};
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = pool_;
        ai.descriptorSetCount = static_cast<u32>(layouts.size());
        ai.pSetLayouts = layouts.data();
        if (vkAllocateDescriptorSets(device_, &ai, sets.data()) != VK_SUCCESS)
            return false;
        target.picture = sets[0];
        for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
            VkBufferCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            ci.size = UBO_BYTES;
            ci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
            VmaAllocationCreateInfo alloc{};
            alloc.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
            alloc.flags =
                VMA_ALLOCATION_CREATE_MAPPED_BIT |
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
            alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            VmaAllocationInfo info{};
            if (vmaCreateBuffer(allocator_, &ci, &alloc, &target.ubo[i].buffer,
                                &target.ubo[i].allocation, &info) != VK_SUCCESS)
                return false;
            target.ubo_mapped[i] = info.pMappedData;
            target.ubo_set[i] = sets[1 + i];
            const VkDescriptorBufferInfo buffer{target.ubo[i].buffer, 0,
                                                UBO_BYTES};
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = target.ubo_set[i];
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            write.pBufferInfo = &buffer;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }
    }
    const VkDescriptorImageInfo info{sampler_, target.color.view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = target.picture;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    target.width = width;
    target.height = height;
    return true;
}

void CartographicRenderer::begin_frame(u32 frame_index) {
    frame_ = frame_index;
    views_.clear();
}

u32 CartographicRenderer::add_view(const VkRect2D& pixels,
                                   const std::array<f32, 16>& view_proj,
                                   const void* ubo, size_t ubo_size) {
    const u32 index = static_cast<u32>(views_.size());
    if (!ready() || index >= MAX_VIEWS || pixels.extent.width == 0 ||
        pixels.extent.height == 0)
        return NO_VIEW;
    if (targets_.size() <= index) targets_.resize(index + 1);
    Target& target = targets_[index];
    if (target.width < pixels.extent.width ||
        target.height < pixels.extent.height) {
        // In steps, so that dragging a corner does not make one every frame.
        const auto up = [](u32 a, u32 b) { return (std::max(a, b) + 127) & ~127u; };
        if (!make_target(target, up(pixels.extent.width, target.width),
                         up(pixels.extent.height, target.height))) {
            spdlog::error("CartographicRenderer: no picture for a view of {}x{}",
                          pixels.extent.width, pixels.extent.height);
            return NO_VIEW;
        }
    }
    std::memcpy(target.ubo_mapped[frame_], ubo,
                std::min<size_t>(ubo_size, UBO_BYTES));
    views_.push_back({pixels, view_proj});
    return index;
}

VkDescriptorSet CartographicRenderer::scene_ubo(u32 view) const {
    return targets_[view].ubo_set[frame_];
}

void CartographicRenderer::render_frames(
    VkCommandBuffer cmd, const std::function<void(u32 view)>& ranges,
    const VisionRenderer* vision) const {
    for (size_t i = 0; i < views_.size(); ++i) {
        const View& view = views_[i];
        const Target& target = targets_[i];
        std::array<VkClearValue, 2> clear{};
        clear[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}}; // 0xFF000000, 0x1039bfa4
        clear[1].depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = frame_pass_;
        begin.framebuffer = target.framebuffer;
        begin.renderArea.extent = view.pixels.extent;
        begin.clearValueCount = static_cast<u32>(clear.size());
        begin.pClearValues = clear.data();
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        const VkViewport viewport{
            0, 0, static_cast<f32>(view.pixels.extent.width),
            static_cast<f32>(view.pixels.extent.height), 0, 1};
        const VkRect2D scissor{{0, 0}, view.pixels.extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        MapPush push{};
        std::copy(view.view_proj.begin(), view.view_proj.end(), push.view_proj);
        std::copy(map_.begin(), map_.end(), push.map);
        push.map[3] = faf_cartographic_effect_file() ? 1.0f : 0.0f;
        const std::array<VkDescriptorSet, 2> sets{elevation_, lookup_};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, map_pipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                map_layout_, 0, static_cast<u32>(sets.size()),
                                sets.data(), 0, nullptr);
        vkCmdPushConstants(cmd, map_layout_, BOTH, 0, sizeof(push), &push);
        cmd_draw(cmd, 6, 1, 0, 0);

        ranges(static_cast<u32>(i));
        if (vision) vision->render(cmd, target.ubo_set[frame_], frame_);
        vkCmdEndRenderPass(cmd);
        make_color_attachment_sampleable(cmd, target.color.image);
    }
}

void CartographicRenderer::draw(VkCommandBuffer cmd, u32 index) const {
    const View& view = views_[index];
    const VkViewport viewport{static_cast<f32>(view.pixels.offset.x),
                              static_cast<f32>(view.pixels.offset.y),
                              static_cast<f32>(view.pixels.extent.width),
                              static_cast<f32>(view.pixels.extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    const VkRect2D scissor =
        UIViewport{view.pixels.extent.width, view.pixels.extent.height, 1.0f,
                   view.pixels.offset.x, view.pixels.offset.y}
            .full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    const EdgePush push{{view.pixels.offset.x, view.pixels.offset.y,
                         static_cast<i32>(view.pixels.extent.width),
                         static_cast<i32>(view.pixels.extent.height)}};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, edge_pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, edge_layout_,
                            0, 1, &targets_[index].picture, 0, nullptr);
    vkCmdPushConstants(cmd, edge_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    cmd_draw(cmd, 3, 1, 0, 0);
}

void CartographicRenderer::draw_line(VkCommandBuffer cmd, u32 index,
                                     std::array<f32, 2> from,
                                     std::array<f32, 2> to,
                                     std::array<f32, 4> rgba,
                                     f32 width_px) const {
    const auto& extent = views_[index].pixels.extent;
    const LinePush push{{from[0], from[1], to[0], to[1]},
                        {rgba[0], rgba[1], rgba[2], rgba[3]},
                        {static_cast<f32>(extent.width),
                         static_cast<f32>(extent.height), width_px, 0}};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, line_pipeline_);
    vkCmdPushConstants(cmd, line_layout_, BOTH, 0, sizeof(push), &push);
    cmd_draw(cmd, 6, 1, 0, 0);
}

} // namespace osc::renderer
