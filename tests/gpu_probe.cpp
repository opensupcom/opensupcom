#include "gpu_probe.hpp"

#include "renderer/bloom.hpp"
#include "renderer/pipeline_validation.hpp"
#include "renderer/shader_utils.hpp"

#include <VkBootstrap.h>
#include <spdlog/spdlog.h>

#include <cstring>
#include <stdexcept>

namespace osc::test {

namespace {

// pixel() reads what a shader computed, before any target could clamp it.
constexpr VkFormat kShaderValue = VK_FORMAT_R16G16B16A16_SFLOAT;
// Texels are written as 32-bit floats: a test's 0.5 must arrive as 0.5.
constexpr VkFormat kTexel = VK_FORMAT_R32G32B32A32_SFLOAT;

std::string g_reason;

/// A pipeline per pixel is one info line per pixel. Keep warnings.
struct Quiet {
    spdlog::level::level_enum before = spdlog::get_level();
    Quiet() { spdlog::set_level(spdlog::level::warn); }
    ~Quiet() { spdlog::set_level(before); }
};

void must(VkResult result, const char* what) {
    if (result != VK_SUCCESS)
        throw std::runtime_error(std::string("GpuProbe: ") + what + " failed (" +
                                 std::to_string(result) + ")");
}

f32 half_to_float(u16 h) {
    const u32 sign = static_cast<u32>(h & 0x8000u) << 16;
    const u32 exponent = (h >> 10) & 0x1fu;
    const u32 mantissa = h & 0x3ffu;
    if (exponent == 0) {
        const f32 value = static_cast<f32>(mantissa) / 16777216.0f; // 2^-24
        return sign ? -value : value;
    }
    const u32 bits = exponent == 31
        ? sign | 0x7f800000u | (mantissa << 13)
        : sign | ((exponent + 112u) << 23) | (mantissa << 13);
    f32 out = 0;
    std::memcpy(&out, &bits, sizeof(out));
    return out;
}

} // namespace

GpuProbe* GpuProbe::instance() {
    static std::unique_ptr<GpuProbe> probe = [] {
        std::unique_ptr<GpuProbe> candidate(new GpuProbe());
        if (!candidate->init(g_reason)) candidate.reset();
        return candidate;
    }();
    return probe.get();
}

const std::string& GpuProbe::reason() { return g_reason; }

bool GpuProbe::init(std::string& why) {
    vkb::InstanceBuilder builder;
    builder.set_app_name("osc_tests").require_api_version(1, 0, 0)
        .set_headless(true);
    // vk-bootstrap looks its functions up once in a process, for the first
    // instance. RealWindow makes another one here and needs those of surfaces.
    if (const auto system = vkb::SystemInfo::get_system_info();
        system && system->is_extension_available(VK_KHR_SURFACE_EXTENSION_NAME))
        builder.enable_extension(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef __APPLE__
    builder.enable_extension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#else
    // And that of the messages, which the renderer asks for on every system but macOS.
    if (const auto system = vkb::SystemInfo::get_system_info();
        system && system->is_extension_available(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
        builder.enable_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
#endif
    auto made = builder.build();
    if (!made) {
        why = "no Vulkan instance: " + made.error().message() +
              " (is VK_ICD_FILENAMES exported?)";
        return false;
    }
    instance_ = made.value().instance;

    auto selected = vkb::PhysicalDeviceSelector(made.value())
                        .set_minimum_version(1, 0)
                        .select();
    if (!selected) {
        why = "no Vulkan device: " + selected.error().message();
        return false;
    }
    physical_ = selected.value().physical_device;
    auto device = vkb::DeviceBuilder(selected.value()).build();
    if (!device) {
        why = "no Vulkan logical device: " + device.error().message();
        return false;
    }
    device_ = device.value().device;
    queue_ = device.value().get_queue(vkb::QueueType::graphics).value();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_, &properties);
    renderer::begin_pipeline_validation(device_, properties.limits);

    VmaAllocatorCreateInfo allocator_info{};
    allocator_info.physicalDevice = physical_;
    allocator_info.device = device_;
    allocator_info.instance = instance_;
    must(vmaCreateAllocator(&allocator_info, &allocator_), "allocator");

    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex =
        device.value().get_queue_index(vkb::QueueType::graphics).value();
    must(vkCreateCommandPool(device_, &pool_info, nullptr, &pool_), "pool");

    VkSamplerCreateInfo sampler_info{};
    sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler_info.magFilter = sampler_info.minFilter = VK_FILTER_NEAREST;
    sampler_info.addressModeU = sampler_info.addressModeV =
        sampler_info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    must(vkCreateSampler(device_, &sampler_info, nullptr, &sampler_),
         "sampler");

    VkAttachmentDescription attachment{};
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;
    VkSubpassDependency copy_after{};
    copy_after.srcSubpass = 0;
    copy_after.dstSubpass = VK_SUBPASS_EXTERNAL;
    copy_after.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    copy_after.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    copy_after.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    copy_after.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo pass_info{};
    pass_info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    pass_info.attachmentCount = 1;
    pass_info.pAttachments = &attachment;
    pass_info.subpassCount = 1;
    pass_info.pSubpasses = &subpass;
    pass_info.dependencyCount = 1;
    pass_info.pDependencies = &copy_after;
    attachment.format = kShaderValue;
    must(vkCreateRenderPass(device_, &pass_info, nullptr, &value_pass_),
         "render pass");
    // pass() blends the way a frame does, so it has a frame's target.
    attachment.format = renderer::kSceneColorFormat;
    must(vkCreateRenderPass(device_, &pass_info, nullptr, &scene_pass_),
         "scene render pass");
    return true;
}

GpuProbe::~GpuProbe() {
    if (device_) {
        vkDeviceWaitIdle(device_);
        for (auto& [key, module] : modules_)
            vkDestroyShaderModule(device_, module, nullptr);
        if (value_pass_) vkDestroyRenderPass(device_, value_pass_, nullptr);
        if (scene_pass_) vkDestroyRenderPass(device_, scene_pass_, nullptr);
        if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
        if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
        if (allocator_) vmaDestroyAllocator(allocator_);
        renderer::end_pipeline_validation(device_);
        vkDestroyDevice(device_, nullptr);
    }
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

VkShaderModule GpuProbe::module_for(const char* source, bool vertex) {
    auto& slot = modules_[{source, vertex}];
    if (!slot) slot = renderer::compile_glsl(device_, source, "probe", vertex);
    if (!slot) throw std::runtime_error("GpuProbe: shader does not compile");
    return slot;
}

GpuProbe::Buffer GpuProbe::make_buffer(const void* data, VkDeviceSize size,
                                       VkBufferUsageFlags usage) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    allocation.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    allocation.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    Buffer out;
    VmaAllocationInfo mapped{};
    must(vmaCreateBuffer(allocator_, &info, &allocation, &out.buffer,
                         &out.allocation, &mapped), "buffer");
    out.mapped = mapped.pMappedData;
    if (data) std::memcpy(out.mapped, data, size);
    return out;
}

GpuProbe::Image GpuProbe::make_image(u32 width, u32 height, u32 layers,
                                     VkImageUsageFlags usage,
                                     VkFormat format) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = format;
    info.extent = {width, height, 1};
    info.mipLevels = 1;
    info.arrayLayers = layers;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = usage;
    if (layers == 6) info.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    VmaAllocationCreateInfo allocation{};
    allocation.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    Image out;
    must(vmaCreateImage(allocator_, &info, &allocation, &out.image,
                        &out.allocation, nullptr), "image");
    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = out.image;
    view.viewType = layers == 6 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
    view.format = info.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    must(vkCreateImageView(device_, &view, nullptr, &out.view), "view");
    return out;
}

Rgba GpuProbe::pixel(const Draw& draw) {
    using Kind = Resource::Kind;
    const Quiet quiet;
    std::vector<Buffer> buffers;
    std::vector<Image> images;

    VkCommandBuffer uploads = begin_commands();

    auto to_layout = [&](VkImage image, u32 layers, VkImageLayout from,
                         VkImageLayout to, VkAccessFlags source,
                         VkAccessFlags target, VkPipelineStageFlags before,
                         VkPipelineStageFlags after) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = from;
        barrier.newLayout = to;
        barrier.srcAccessMask = source;
        barrier.dstAccessMask = target;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex =
            VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
        vkCmdPipelineBarrier(uploads, before, after, 0, 0, nullptr, 0, nullptr,
                             1, &barrier);
    };

    // Descriptor sets, built from the resources each set lists.
    std::vector<VkDescriptorSetLayout> layouts;
    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 16},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 16}};
    VkDescriptorPoolCreateInfo descriptor_pool_info{};
    descriptor_pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    descriptor_pool_info.maxSets = 16;
    descriptor_pool_info.poolSizeCount = static_cast<u32>(std::size(sizes));
    descriptor_pool_info.pPoolSizes = sizes;
    VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
    must(vkCreateDescriptorPool(device_, &descriptor_pool_info, nullptr,
                                &descriptor_pool), "descriptor pool");
    std::vector<VkDescriptorSet> sets;
    for (const auto& set : draw.sets) {
        std::vector<VkDescriptorSetLayoutBinding> layout_bindings;
        for (const auto& resource : set) {
            VkDescriptorSetLayoutBinding binding{};
            binding.binding = resource.binding;
            binding.descriptorCount = 1;
            binding.stageFlags =
                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
            binding.descriptorType =
                resource.kind == Kind::Uniform
                    ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                : resource.kind == Kind::Storage
                    ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                : resource.kind == Kind::Image
                    ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                : resource.kind == Kind::Sampler
                    ? VK_DESCRIPTOR_TYPE_SAMPLER
                    : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            layout_bindings.push_back(binding);
        }
        VkDescriptorSetLayoutCreateInfo layout_info{};
        layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layout_info.bindingCount = static_cast<u32>(layout_bindings.size());
        layout_info.pBindings = layout_bindings.data();
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        must(renderer::checked_descriptor_set_layout(device_, &layout_info,
                                                     nullptr, &layout),
             "set layout");
        layouts.push_back(layout);
        VkDescriptorSetAllocateInfo set_info{};
        set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        set_info.descriptorPool = descriptor_pool;
        set_info.descriptorSetCount = 1;
        set_info.pSetLayouts = &layout;
        VkDescriptorSet handle = VK_NULL_HANDLE;
        must(vkAllocateDescriptorSets(device_, &set_info, &handle), "set");
        sets.push_back(handle);

        for (size_t i = 0; i < set.size(); ++i) {
            const auto& resource = set[i];
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = handle;
            write.dstBinding = resource.binding;
            write.descriptorCount = 1;
            write.descriptorType = layout_bindings[i].descriptorType;
            VkDescriptorBufferInfo buffer_info{};
            VkDescriptorImageInfo image_info{};
            if (resource.kind == Kind::Uniform ||
                resource.kind == Kind::Storage) {
                buffers.push_back(make_buffer(
                    resource.bytes.data(), resource.bytes.size(),
                    resource.kind == Kind::Uniform
                        ? VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                        : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT));
                buffer_info = {buffers.back().buffer, 0, VK_WHOLE_SIZE};
                write.pBufferInfo = &buffer_info;
            } else if (resource.kind == Kind::Sampler) {
                image_info.sampler = sampler_;
                write.pImageInfo = &image_info;
            } else {
                const bool cube = resource.kind == Kind::Cube;
                const u32 count = static_cast<u32>(resource.texels.size());
                if (count == 0 || (cube && count != 6))
                    throw std::runtime_error("GpuProbe: wrong texel count");
                const u32 layers = cube ? 6u : 1u;
                const u32 height = cube ? 1u : resource.rows;
                const u32 width = cube ? 1u : count / height;
                const Image image = make_image(
                    width, height, layers, VK_IMAGE_USAGE_SAMPLED_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT, kTexel);
                images.push_back(image);
                buffers.push_back(make_buffer(resource.texels.data(),
                                              sizeof(Rgba) * count,
                                              VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
                to_layout(image.image, layers, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                          VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT);
                VkBufferImageCopy copy{};
                copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, layers};
                copy.imageExtent = {width, height, 1};
                vkCmdCopyBufferToImage(uploads, buffers.back().buffer,
                                       image.image,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                       &copy);
                to_layout(image.image, layers,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_ACCESS_TRANSFER_WRITE_BIT,
                          VK_ACCESS_SHADER_READ_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT,
                          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                image_info = {sampler_, image.view,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                write.pImageInfo = &image_info;
            }
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }
    }

    renderer::PipelineBuilder builder = draw.state;
    builder
        .set_shaders(module_for(draw.vertex_glsl, true),
                     module_for(draw.fragment_glsl, false))
        .set_vertex_input(draw.bindings.data(),
                          static_cast<u32>(draw.bindings.size()),
                          draw.attributes.data(),
                          static_cast<u32>(draw.attributes.size()));
    constexpr VkShaderStageFlags kBoth =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    if (!draw.push.empty())
        builder.set_push_constant(static_cast<u32>(draw.push.size()), kBoth);
    for (const auto layout : layouts) builder.add_descriptor_set_layout(layout);
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    const VkPipeline pipeline =
        builder.build(device_, value_pass_, &pipeline_layout);
    if (!pipeline) throw std::runtime_error("GpuProbe: no pipeline");

    submit_and_wait(uploads);

    const Rgba out = run_pass(false, draw.destination, [&](VkCommandBuffer commands) {
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        if (!sets.empty())
            vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline_layout, 0,
                                    static_cast<u32>(sets.size()), sets.data(), 0,
                                    nullptr);
        if (!draw.push.empty())
            vkCmdPushConstants(commands, pipeline_layout, kBoth, 0,
                               static_cast<u32>(draw.push.size()), draw.push.data());
        for (size_t i = 0; i < draw.vertex_buffers.size(); ++i) {
            const auto& bytes = draw.vertex_buffers[i];
            buffers.push_back(make_buffer(bytes.data(), bytes.size(),
                                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT));
            const VkDeviceSize zero = 0;
            vkCmdBindVertexBuffers(commands, static_cast<u32>(i), 1,
                                   &buffers.back().buffer, &zero);
        }
        if (draw.indices.empty()) {
            vkCmdDraw(commands, draw.vertex_count, draw.instance_count, 0, 0);
            return;
        }
        buffers.push_back(make_buffer(draw.indices.data(),
                                      draw.indices.size() * sizeof(u16),
                                      VK_BUFFER_USAGE_INDEX_BUFFER_BIT));
        vkCmdBindIndexBuffer(commands, buffers.back().buffer, 0,
                             VK_INDEX_TYPE_UINT16);
        vkCmdDrawIndexed(commands, static_cast<u32>(draw.indices.size()),
                         draw.instance_count, 0, 0, 0);
    });

    vkDestroyPipeline(device_, pipeline, nullptr);
    vkDestroyPipelineLayout(device_, pipeline_layout, nullptr);
    vkDestroyDescriptorPool(device_, descriptor_pool, nullptr);
    for (const auto layout : layouts)
        vkDestroyDescriptorSetLayout(device_, layout, nullptr);
    for (const auto& buffer : buffers)
        vmaDestroyBuffer(allocator_, buffer.buffer, buffer.allocation);
    for (const auto& image : images) {
        vkDestroyImageView(device_, image.view, nullptr);
        vmaDestroyImage(allocator_, image.image, image.allocation);
    }
    return out;
}

VkCommandBuffer GpuProbe::begin_commands() {
    VkCommandBufferAllocateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    info.commandPool = pool_;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    must(vkAllocateCommandBuffers(device_, &info, &commands), "commands");
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    must(vkBeginCommandBuffer(commands, &begin), "begin");
    return commands;
}

void GpuProbe::submit_and_wait(VkCommandBuffer commands) {
    must(vkEndCommandBuffer(commands), "end");
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    must(vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE), "submit");
    must(vkQueueWaitIdle(queue_), "wait");
    vkFreeCommandBuffers(device_, pool_, 1, &commands);
}

Rgba GpuProbe::pass(const Rgba& destination,
                    const std::function<void(VkCommandBuffer)>& record) {
    return run_pass(true, destination, record);
}

Rgba GpuProbe::run_pass(bool scene, const Rgba& destination,
                        const std::function<void(VkCommandBuffer)>& record) {
    const VkRenderPass render_pass = scene ? scene_pass_ : value_pass_;
    const Image target = make_image(1, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                    scene ? renderer::kSceneColorFormat
                                          : kShaderValue);
    VkFramebufferCreateInfo framebuffer_info{};
    framebuffer_info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebuffer_info.renderPass = render_pass;
    framebuffer_info.attachmentCount = 1;
    framebuffer_info.pAttachments = &target.view;
    framebuffer_info.width = framebuffer_info.height = framebuffer_info.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    must(vkCreateFramebuffer(device_, &framebuffer_info, nullptr, &framebuffer),
         "framebuffer");

    VkCommandBuffer commands = begin_commands();
    VkClearValue clear{};
    clear.color = {{destination.r, destination.g, destination.b, destination.a}};
    VkRenderPassBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    begin.renderPass = render_pass;
    begin.framebuffer = framebuffer;
    begin.renderArea = {{0, 0}, {1, 1}};
    begin.clearValueCount = 1;
    begin.pClearValues = &clear;
    vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, 0, 1, 1, 0, 1};
    const VkRect2D scissor{{0, 0}, {1, 1}};
    vkCmdSetViewport(commands, 0, 1, &viewport);
    vkCmdSetScissor(commands, 0, 1, &scissor);
    record(commands);
    vkCmdEndRenderPass(commands);

    const Buffer readback =
        make_buffer(nullptr, 8, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {1, 1, 1};
    vkCmdCopyImageToBuffer(commands, target.image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           readback.buffer, 1, &copy);
    submit_and_wait(commands);

    u16 half[4] = {};
    u8 bgra[4] = {};
    std::memcpy(half, readback.mapped, sizeof(half));
    std::memcpy(bgra, readback.mapped, sizeof(bgra));
    vmaDestroyBuffer(allocator_, readback.buffer, readback.allocation);
    vkDestroyFramebuffer(device_, framebuffer, nullptr);
    vkDestroyImageView(device_, target.view, nullptr);
    vmaDestroyImage(allocator_, target.image, target.allocation);
    static_assert(renderer::kSceneColorFormat == VK_FORMAT_B8G8R8A8_UNORM);
    if (scene)
        return {bgra[2] / 255.0f, bgra[1] / 255.0f, bgra[0] / 255.0f,
                bgra[3] / 255.0f};
    return {half_to_float(half[0]), half_to_float(half[1]),
            half_to_float(half[2]), half_to_float(half[3])};
}

} // namespace osc::test
