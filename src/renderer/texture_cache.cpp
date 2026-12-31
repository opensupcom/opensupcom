#include "core/profiler.hpp"
#include "core/picture_file.hpp"
#include "renderer/texture_cache.hpp"
#include "renderer/dds_parser.hpp"
#include "vfs/virtual_file_system.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string_view>
#include <thread>
#include <utility>

namespace osc::renderer {

void TextureCache::init(VkDevice device, VmaAllocator allocator,
                        VkCommandPool cmd_pool, VkQueue queue,
                        VkDescriptorSetLayout ds_layout, VkSampler sampler,
                        vfs::VirtualFileSystem* vfs,
                        VkDescriptorSetLayout auxiliary_layout,
                        VkSampler clamp_sampler) {
    device_ = device;
    allocator_ = allocator;
    cmd_pool_ = cmd_pool;
    queue_ = queue;
    ds_layout_ = ds_layout;
    auxiliary_layout_ = auxiliary_layout;
    sampler_ = sampler;
    clamp_sampler_ = clamp_sampler ? clamp_sampler : sampler;
    vfs_ = vfs;

    VmaAllocatorInfo device_info{};
    vmaGetAllocatorInfo(allocator_, &device_info);
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device_info.physicalDevice, &properties);
    max_dimension_ = std::min(properties.limits.maxImageDimension2D,
                              properties.limits.maxImageDimensionCube);

    if (!create_descriptor_pool()) return;
    if (!create_upload_batches()) return;

    create_fallback();
    create_specteam_fallback();
    create_normal_fallback();
    create_cube_fallback();

    // These four stand in for every texture that is not there yet, so they have to be.
    flush_and_wait();
}

bool TextureCache::create_upload_batches() {
    VkCommandBufferAllocateInfo cmd_ai{};
    cmd_ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_ai.commandPool = cmd_pool_;
    cmd_ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_ai.commandBufferCount = 1;

    VkFenceCreateInfo fence_ci{};
    fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

    for (auto& b : batches_) {
        if (vkAllocateCommandBuffers(device_, &cmd_ai, &b.cmd) != VK_SUCCESS ||
            vkCreateFence(device_, &fence_ci, nullptr, &b.fence) != VK_SUCCESS) {
            spdlog::error("TextureCache: upload batch creation failed");
            return false;
        }
    }

    VkBufferCreateInfo buffer{};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = sizeof(u32) * kUploadBatches;
    buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo readable{};
    readable.usage = VMA_MEMORY_USAGE_AUTO;
    readable.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    readable.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(allocator_, &buffer, &readable, &arrived_.buffer, &arrived_.allocation,
                        &info) != VK_SUCCESS) {
        spdlog::error("TextureCache: upload batch creation failed");
        return false;
    }
    arrived_mapped_ = static_cast<volatile u32*>(info.pMappedData);
    for (u32 i = 0; i < kUploadBatches; ++i) arrived_mapped_[i] = 0;
    return true;
}

VkCommandBuffer TextureCache::upload_cmd() {
    if (device_ == VK_NULL_HANDLE) return VK_NULL_HANDLE;

    UploadBatch& b = batches_[record_batch_];
    if (b.recording) return b.cmd;
    if (b.cmd == VK_NULL_HANDLE) return VK_NULL_HANDLE;

    if (b.in_flight) {
        // Only if a frame has used all of them; the graphics card still reads this one.
        do vkWaitForFences(device_, 1, &b.fence, VK_TRUE, UINT64_MAX);
        while (!settle(b));
    }

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO; // not one time: settle()
    if (vkBeginCommandBuffer(b.cmd, &begin_info) != VK_SUCCESS) {
        spdlog::warn("TextureCache: could not begin upload batch");
        return VK_NULL_HANDLE;
    }
    b.recording = true;
    return b.cmd;
}

void TextureCache::retire_staging(AllocatedBuffer staging) {
    batches_[record_batch_].staging.push_back(staging);
}

void TextureCache::release_batch(UploadBatch& b) {
    for (auto& s : b.staging)
        vmaDestroyBuffer(allocator_, s.buffer, s.allocation);
    b.staging.clear();
    b.in_flight = false;
}

void TextureCache::submit_uploads() {
    if (device_ == VK_NULL_HANDLE) return;

    UploadBatch& b = batches_[record_batch_];
    if (!b.recording) return;

    // Behind the copies, and to be read here.
    b.number = ++batch_number_;
    const VkDeviceSize slot = sizeof(u32) * record_batch_;
    VkMemoryBarrier order{};
    order.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    order.srcAccessMask = order.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(b.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1,
                         &order, 0, nullptr, 0, nullptr);
    vkCmdFillBuffer(b.cmd, arrived_.buffer, slot, sizeof(u32), b.number);
    order.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(b.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                         &order, 0, nullptr, 0, nullptr);
    vkEndCommandBuffer(b.cmd);
    b.recording = false;
    b.sent = 0;
    if (send(b)) record_batch_ = (record_batch_ + 1) % kUploadBatches;
}

bool TextureCache::send(UploadBatch& b) {
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = std::exchange(lose_next_, false) ? 0 : 1;
    submit.pCommandBuffers = &b.cmd;

    ++b.sent;
    vkResetFences(device_, 1, &b.fence);
    b.in_flight = vkQueueSubmit(queue_, 1, &submit, b.fence) == VK_SUCCESS;
    if (!b.in_flight) {
        // Nothing will ever signal that fence, so reclaim the staging now.
        spdlog::warn("TextureCache: upload batch submit failed");
        release_batch(b);
    }
    return b.in_flight;
}

bool TextureCache::settle(UploadBatch& b) {
    constexpr u32 TIMES = 3;
    if (arrived_mapped_[&b - batches_] != b.number) {
        if (b.sent < TIMES) {
            spdlog::warn("TextureCache: a batch of textures was lost on its way to the graphics "
                         "chip and is sent again");
            return !send(b);
        }
        spdlog::error("TextureCache: a batch of textures did not arrive");
    }
    release_batch(b);
    return true;
}

void TextureCache::flush_and_wait() {
    if (device_ == VK_NULL_HANDLE) return;

    // All of them: who asks may be about to destroy a picture that is sent again.
    submit_uploads();
    for (auto& b : batches_)
        while (b.in_flight) {
            vkWaitForFences(device_, 1, &b.fence, VK_TRUE, UINT64_MAX);
            settle(b);
        }
}

void TextureCache::reclaim_batches() {
    if (device_ == VK_NULL_HANDLE) return;
    for (auto& b : batches_) {
        if (!b.in_flight) continue;
        if (vkGetFenceStatus(device_, b.fence) == VK_SUCCESS) settle(b);
    }
}

void TextureCache::create_fallback() {
    // One white pixel
    u8 white[] = {255, 255, 255, 255};

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = 4;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                    &staging.buffer, &staging.allocation, nullptr);

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, white, 4);
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {1, 1, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    vmaCreateImage(allocator_, &img_ci, &img_alloc,
                   &fallback_.image.image, &fallback_.image.allocation, nullptr);

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = fallback_.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, fallback_.image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = fallback_.image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    vkCreateImageView(device_, &view_ci, nullptr, &fallback_.image.view);

    fallback_.descriptor_set = allocate_and_write_descriptor(fallback_.image.view);

    spdlog::debug("TextureCache: fallback 1x1 white created");
}

void TextureCache::create_specteam_fallback() {
    // One clear pixel: no team colour here
    u8 black[] = {0, 0, 0, 0};

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = 4;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation, nullptr) != VK_SUCCESS) {
        spdlog::error("TextureCache: specteam fallback staging alloc failed");
        return;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, black, 4);
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {1, 1, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &specteam_fallback_.image.image,
                       &specteam_fallback_.image.allocation, nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        spdlog::error("TextureCache: specteam fallback image alloc failed");
        return;
    }

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = specteam_fallback_.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, specteam_fallback_.image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = specteam_fallback_.image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    vkCreateImageView(device_, &view_ci, nullptr,
                      &specteam_fallback_.image.view);

    specteam_fallback_.descriptor_set =
        allocate_and_write_descriptor(specteam_fallback_.image.view);

    spdlog::debug("TextureCache: specteam fallback 1x1 transparent created");
}

void TextureCache::create_cube_fallback() {
    // A cube of six black pixels: nothing is reflected.
    u8 black[24] = {}; // 6 faces x RGBA(0,0,0,0)

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = sizeof(black);
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation,
                        nullptr) != VK_SUCCESS) {
        spdlog::error("TextureCache: cube fallback staging alloc failed");
        return;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, black, sizeof(black));
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {1, 1, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 6;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &cube_fallback_.image.image,
                       &cube_fallback_.image.allocation,
                       nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        spdlog::error("TextureCache: cube fallback image alloc failed");
        return;
    }

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = cube_fallback_.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 6;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 6;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, cube_fallback_.image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = cube_fallback_.image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 6;
    if (vkCreateImageView(device_, &view_ci, nullptr,
                          &cube_fallback_.image.view) != VK_SUCCESS) {
        spdlog::error("TextureCache: cube fallback view creation failed");
        return;
    }

    cube_fallback_.descriptor_set =
        allocate_and_write_descriptor(cube_fallback_.image.view);
    spdlog::debug("TextureCache: cube fallback 1x1x6 black created");
}

void TextureCache::create_normal_fallback() {
    // A flat normal, with x in green and y in alpha, as the game's files have it.
    u8 flat_normal[] = {0, 128, 0, 128};  // RGBA: R=unused, G=128, B=unused, A=128

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = 4;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation, nullptr) != VK_SUCCESS) {
        spdlog::error("TextureCache: normal fallback staging alloc failed");
        return;
    }

    void* mapped = nullptr;
    if (vmaMapMemory(allocator_, staging.allocation, &mapped) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        spdlog::error("TextureCache: normal fallback memory map failed");
        return;
    }
    std::memcpy(mapped, flat_normal, 4);
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {1, 1, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &normal_fallback_.image.image,
                       &normal_fallback_.image.allocation, nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        spdlog::error("TextureCache: normal fallback image alloc failed");
        return;
    }

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = normal_fallback_.image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {1, 1, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, normal_fallback_.image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = normal_fallback_.image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    vkCreateImageView(device_, &view_ci, nullptr,
                      &normal_fallback_.image.view);

    normal_fallback_.descriptor_set =
        allocate_and_write_descriptor(normal_fallback_.image.view);

    spdlog::debug("TextureCache: normal fallback 1x1 flat-normal created");
}

AllocatedImage TextureCache::upload_dds(const DDSTexture& dds) {
    AllocatedImage result{};

    // All levels together
    VkDeviceSize total_size = 0;
    for (auto& mip : dds.mips)
        total_size += mip.size;

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = total_size;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation,
                        nullptr) != VK_SUCCESS) {
        spdlog::warn("TextureCache: staging buffer creation failed");
        return {};
    }

    // One after the other
    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    size_t offset = 0;
    for (auto& mip : dds.mips) {
        std::memcpy(static_cast<char*>(mapped) + offset, mip.data, mip.size);
        offset += mip.size;
    }
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = dds.format;
    img_ci.extent = {dds.width, dds.height, 1};
    img_ci.mipLevels = dds.mip_count;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &result.image, &result.allocation,
                       nullptr) != VK_SUCCESS) {
        spdlog::warn("TextureCache: image creation failed");
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return {};
    }

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, result.image, result.allocation);
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return {};
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = result.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = dds.mip_count;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    // Each level
    VkDeviceSize buf_offset = 0;
    for (u32 i = 0; i < dds.mip_count; i++) {
        VkBufferImageCopy region{};
        region.bufferOffset = buf_offset;
        region.bufferRowLength = 0;   // tightly packed
        region.bufferImageHeight = 0; // tightly packed
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = i;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageOffset = {0, 0, 0};
        region.imageExtent = {dds.mips[i].width, dds.mips[i].height, 1};

        vkCmdCopyBufferToImage(cmd, staging.buffer, result.image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               1, &region);

        buf_offset += dds.mips[i].size;
    }

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = result.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = dds.format;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.baseMipLevel = 0;
    view_ci.subresourceRange.levelCount = dds.mip_count;
    view_ci.subresourceRange.layerCount = 1;

    if (vkCreateImageView(device_, &view_ci, nullptr, &result.view) !=
        VK_SUCCESS) {
        spdlog::warn("TextureCache: image view creation failed");
        // The copy is recorded already, so it has to run before the picture goes.
        flush_and_wait();
        vmaDestroyImage(allocator_, result.image, result.allocation);
        result = {};
    }

    return result;
}

// Textures in a pool. When it is full another one follows, because nobody can say how many a
// match needs. It is counted here: Vulkan 1.0 lets nobody ask a pool for more than it has.
static constexpr osc::u32 kDescriptorsPerPool = 512;

bool TextureCache::create_descriptor_pool() {
    VkDescriptorPoolSize pool_size{};
    pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_size.descriptorCount = kDescriptorsPerPool;

    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = kDescriptorsPerPool;
    pool_ci.poolSizeCount = 1;
    pool_ci.pPoolSizes = &pool_size;

    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &pool) != VK_SUCCESS) {
        spdlog::error("TextureCache: failed to create descriptor pool");
        return false;
    }
    // The old one stays until destroy(), because its sets are in use.
    if (descriptor_pool_) retired_descriptor_pools_.push_back(descriptor_pool_);
    descriptor_pool_ = pool;
    descriptors_left_ = kDescriptorsPerPool;
    return true;
}

VkDescriptorSet TextureCache::allocate_descriptor(VkDescriptorSetLayout layout) {
    const u32 textures =
        layout == auxiliary_layout_ ? static_cast<u32>(auxiliary_bindings().size()) : 1;
    if (descriptors_left_ < textures) {
        if (!create_descriptor_pool()) return VK_NULL_HANDLE;
        spdlog::debug("TextureCache: descriptor pool full, chained a new one ({} retired)",
                      retired_descriptor_pools_.size());
    }
    descriptors_left_ -= textures;
    VkDescriptorSetAllocateInfo alloc_ci{};
    alloc_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_ci.descriptorPool = descriptor_pool_;
    alloc_ci.descriptorSetCount = 1;
    alloc_ci.pSetLayouts = &layout;

    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device_, &alloc_ci, &ds) != VK_SUCCESS) {
        spdlog::warn("TextureCache: descriptor set allocation failed");
        return VK_NULL_HANDLE;
    }
    return ds;
}

std::array<VkDescriptorSetLayoutBinding, 2> TextureCache::auxiliary_bindings() {
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    for (u32 i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    return bindings;
}

VkDescriptorSet TextureCache::auxiliary_descriptor(VkDescriptorSet lookup,
                                                    VkDescriptorSet secondary) {
    if (!device_ || !auxiliary_layout_ || !lookup || !secondary)
        return VK_NULL_HANDLE;
    const auto key = std::make_pair(lookup, secondary);
    if (const auto found = auxiliary_descriptors_.find(key);
        found != auxiliary_descriptors_.end()) return found->second;
    const VkDescriptorSet ds = allocate_descriptor(auxiliary_layout_);
    if (!ds) return VK_NULL_HANDLE;
    copy_auxiliary(lookup, secondary, ds);
    auxiliary_descriptors_.emplace(key, ds);
    return ds;
}

void TextureCache::copy_auxiliary(VkDescriptorSet lookup, VkDescriptorSet secondary,
                                  VkDescriptorSet ds) {
    const std::array<VkDescriptorSet, 2> sources{lookup, secondary};
    std::array<VkCopyDescriptorSet, 2> copies{};
    for (u32 i = 0; i < copies.size(); ++i) {
        copies[i].sType = VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET;
        copies[i].srcSet = sources[i];
        copies[i].srcBinding = 0;
        copies[i].dstSet = ds;
        copies[i].dstBinding = i;
        copies[i].descriptorCount = 1;
    }
    vkUpdateDescriptorSets(device_, 0, nullptr,
                            static_cast<u32>(copies.size()), copies.data());
}

VkDescriptorSet TextureCache::allocate_and_write_descriptor(
    VkImageView view, VkSampler sampler_override) {
    const VkDescriptorSet ds = allocate_descriptor(ds_layout_);
    if (ds) write_descriptor(ds, view, sampler_override ? sampler_override : sampler_);
    return ds;
}

void TextureCache::write_descriptor(VkDescriptorSet set, VkImageView view,
                                    VkSampler sampler) {
    VkDescriptorImageInfo img_info{};
    img_info.sampler = sampler;
    img_info.imageView = view;
    img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &img_info;

    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

VkDescriptorSet TextureCache::clamped_descriptor(const GPUTexture& texture) {
    if (!texture.clamped_set && texture.image.view)
        texture.clamped_set =
            allocate_and_write_descriptor(texture.image.view, clamp_sampler_);
    // No room for one more: with its lines rather than not at all.
    return texture.clamped_set ? texture.clamped_set : texture.descriptor_set;
}

VkDescriptorSet TextureCache::descriptor_with_sampler(const GPUTexture* texture,
                                                       VkSampler sampler) {
    if (!texture || !texture->image.view || !sampler) return VK_NULL_HANDLE;
    const VkDescriptorSet set = allocate_and_write_descriptor(texture->image.view, sampler);
    if (set) texture->other_sets.emplace_back(set, sampler);
    return set;
}

/// Without its largest levels.
static void leave_out(DDSTexture& dds, u32 levels) {
    if (levels == 0) return;
    dds.mips.erase(dds.mips.begin(), dds.mips.begin() + levels);
    dds.mip_count -= levels;
    dds.width = dds.mips.front().width;
    dds.height = dds.mips.front().height;
}

u32 TextureCache::left_out_of(const std::string& path, u32 levels) const {
    // The original lays the pictures of the interface out on larger sheets and reads them whole
    // (exe 0x00447dd0).
    constexpr std::string_view kInterface = "/textures/ui/";
    const bool interface = std::search(path.begin(), path.end(), kInterface.begin(), kInterface.end(),
                                       [](unsigned char a, char b) { return std::tolower(a) == b; }) !=
                           path.end();
    return interface || levels == 0 ? 0 : std::min(left_out_, levels - 1);
}

void TextureCache::set_left_out(u32 levels) {
    if (levels == left_out_) return;
    left_out_ = levels;
    if (device_ == VK_NULL_HANDLE) return;
    // A copy into a picture that goes now has to run first.
    flush_and_wait();
    std::vector<std::string> changed;
    for (const auto& [path, texture] : cache_)
        if (left_out_of(path, texture->levels) != texture->left_out) changed.push_back(path);
    std::sort(changed.begin(), changed.end());

    // Reading is what takes the time, so several files at once.
    const size_t together = std::max(2u, std::thread::hardware_concurrency());
    for (size_t first = 0; first < changed.size(); first += together) {
        std::vector<std::future<std::optional<std::vector<char>>>> files;
        const size_t end = std::min(changed.size(), first + together);
        for (size_t i = first; i < end; ++i)
            files.push_back(std::async(std::launch::async,
                                       [this, &path = changed[i]] { return vfs_->read_file(path); }));
        for (size_t i = first; i < end; ++i)
            if (const auto file = files[i - first].get()) read_again(changed[i], *file);
        flush_and_wait();
    }

    // The second sets of meshes are copies of others.
    for (const auto& [sources, set] : auxiliary_descriptors_)
        copy_auxiliary(sources.first, sources.second, set);
    for (OtherWrite& other : other_writes_) {
        const VkDescriptorImageInfo info{other.sampler, other.texture->image.view,
                                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        other.write.pImageInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &other.write, 0, nullptr);
    }
    spdlog::info("Texture detail: {} levels left out, {} pictures read again", left_out_,
                 changed.size());
}

void TextureCache::read_again(const std::string& path, const std::vector<char>& file) {
    GPUTexture& texture = *cache_.at(path);
    auto dds = parse_dds(file, path, max_dimension_);
    if (!dds) return;
    const u32 left_out = left_out_of(path, dds->mip_count);
    leave_out(*dds, left_out);
    const AllocatedImage image = upload_dds(*dds);
    if (!image.image) return;
    vkDestroyImageView(device_, texture.image.view, nullptr);
    vmaDestroyImage(allocator_, texture.image.image, texture.image.allocation);
    texture.image = image;
    texture.left_out = left_out;
    write_descriptor(texture.descriptor_set, image.view, sampler_);
    if (texture.clamped_set) write_descriptor(texture.clamped_set, image.view, clamp_sampler_);
    for (const auto& [set, sampler] : texture.other_sets) write_descriptor(set, image.view, sampler);
}

void TextureCache::remember(const VkWriteDescriptorSet& write) {
    if (!write.pImageInfo || !write.pImageInfo->imageView) return;
    for (const auto& [path, texture] : cache_)
        if (texture->image.view == write.pImageInfo->imageView && texture->levels > 1) {
            other_writes_.push_back({write, write.pImageInfo->sampler, texture.get()});
            return;
        }
}

void TextureCache::forget(VkDescriptorSet set) {
    std::erase_if(other_writes_, [set](const OtherWrite& other) { return other.write.dstSet == set; });
}

void TextureCache::release_scene_textures() {
    for (const auto& key : scene_keys_) release(key);
    scene_keys_.clear();
}

void TextureCache::release(const std::string& key) {
    failed_.erase(key);
    const auto it = cache_.find(key);
    if (it == cache_.end()) return;
    // A copy still recorded for this image has to run first.
    flush_and_wait();
    const AllocatedImage& image = it->second->image;
    std::erase_if(other_writes_, [&](const OtherWrite& other) { return other.texture == it->second.get(); });
    if (image.view) vkDestroyImageView(device_, image.view, nullptr);
    if (image.image) vmaDestroyImage(allocator_, image.image, image.allocation);
    // The set goes with its pool in destroy(), because a single one cannot be given back.
    cache_.erase(it);
}

const GPUTexture* TextureCache::get_raw(const std::string& key,
                                        const std::vector<char>& raw_dds,
                                        TextureLife life) {
    if (device_ == VK_NULL_HANDLE) return nullptr;
    if (life == TextureLife::Scene) scene_keys_.insert(key);

    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second.get();

    if (failed_.count(key)) return nullptr;

    auto dds = parse_dds(raw_dds, key, max_dimension_);
    if (!dds) {
        spdlog::debug("TextureCache: DDS parse failed for raw key '{}'", key);
        failed_.insert(key);
        return nullptr;
    }

    auto image = upload_dds(*dds);
    if (!image.image) {
        spdlog::debug("TextureCache: upload failed for raw key '{}'", key);
        failed_.insert(key);
        return nullptr;
    }

    // Whoever asks draws with it in the same frame, so it waits.
    flush_and_wait();

    auto ds = allocate_and_write_descriptor(image.view);
    if (ds == VK_NULL_HANDLE) {
        vkDestroyImageView(device_, image.view, nullptr);
        vmaDestroyImage(allocator_, image.image, image.allocation);
        failed_.insert(key);
        return nullptr;
    }

    auto gpu = std::make_unique<GPUTexture>();
    gpu->image = image;
    gpu->descriptor_set = ds;

    gpu->width = dds->width;
    gpu->height = dds->height;

    spdlog::debug("TextureCache: loaded raw '{}' ({}x{}, {} mips)",
                   key, dds->width, dds->height, dds->mip_count);

    auto* raw = gpu.get();
    cache_[key] = std::move(gpu);
    return raw;
}

const GPUTexture* TextureCache::upload_rgba(const std::string& key,
                                              const u8* pixels,
                                              u32 width, u32 height,
                                              VkSampler sampler_override,
                                              TextureLife life) {
    if (device_ == VK_NULL_HANDLE) return nullptr;
    if (life == TextureLife::Scene) scene_keys_.insert(key);

    auto it = cache_.find(key);
    if (it != cache_.end()) {
        GPUTexture* existing = it->second.get();
        // The same size: the caller writes the pixels with update_rgba. Another size: made
        // anew, or the copy would go beyond the picture.
        if (existing->width == width && existing->height == height)
            return existing;
        if (!recreate_rgba_image(existing, pixels, width, height))
            return nullptr;
        return existing;
    }

    u32 tex_size = width * height * 4;

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = tex_size;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation, nullptr) != VK_SUCCESS) {
        return nullptr;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, pixels, tex_size);
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {width, height, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    AllocatedImage image{};
    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &image.image, &image.allocation, nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return nullptr;
    }

    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return nullptr;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);

    // The caller wants to draw it at once, so it waits. Once for each texture.
    flush_and_wait();

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &view_ci, nullptr, &image.view) != VK_SUCCESS) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        return nullptr;
    }

    auto ds = allocate_and_write_descriptor(image.view, sampler_override);
    if (ds == VK_NULL_HANDLE) {
        vkDestroyImageView(device_, image.view, nullptr);
        vmaDestroyImage(allocator_, image.image, image.allocation);
        return nullptr;
    }

    auto gpu = std::make_unique<GPUTexture>();
    gpu->image = image;
    gpu->descriptor_set = ds;
    gpu->width = width;
    gpu->height = height;
    gpu->sampler_override = sampler_override;

    auto* result = gpu.get();
    cache_[key] = std::move(gpu);
    return result;
}

bool TextureCache::recreate_rgba_image(GPUTexture* tex, const u8* pixels,
                                       u32 width, u32 height) {
    if (device_ == VK_NULL_HANDLE || !tex) return false;

    u32 tex_size = width * height * 4;

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = tex_size;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation, nullptr) != VK_SUCCESS) {
        return false;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, pixels, tex_size);
    vmaUnmapMemory(allocator_, staging.allocation);

    // In the new size
    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    img_ci.extent = {width, height, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    AllocatedImage image{};
    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &image.image, &image.allocation, nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return false;
    }

    // As in upload_rgba.
    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return false;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);
    // First the copy, because the old picture is destroyed below.
    flush_and_wait();

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &view_ci, nullptr, &image.view) != VK_SUCCESS) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        return false;
    }

    // A frame may still be drawing with the old one. It is rare, so it may wait.
    vkDeviceWaitIdle(device_);

    // Now nobody uses it.
    if (tex->image.view != VK_NULL_HANDLE)
        vkDestroyImageView(device_, tex->image.view, nullptr);
    if (tex->image.image != VK_NULL_HANDLE)
        vmaDestroyImage(allocator_, tex->image.image, tex->image.allocation);

    tex->image = image;
    tex->width = width;
    tex->height = height;

    // The same sets, because a single one cannot be given back.
    if (tex->clamped_set) write_descriptor(tex->clamped_set, image.view, clamp_sampler_);
    if (tex->descriptor_set == VK_NULL_HANDLE) {
        tex->descriptor_set =
            allocate_and_write_descriptor(image.view, tex->sampler_override);
        return tex->descriptor_set != VK_NULL_HANDLE;
    }
    write_descriptor(tex->descriptor_set, image.view,
                     tex->sampler_override ? tex->sampler_override : sampler_);
    return true;
}

const GPUTexture* TextureCache::get_cube(const std::string& vfs_path) {
    if (device_ == VK_NULL_HANDLE || !vfs_) return nullptr;

    std::string key = "__cube_" + vfs_path;
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second.get();
    if (failed_.count(key)) return nullptr;

    auto file_data = vfs_->read_file(vfs_path);
    if (!file_data) {
        spdlog::debug("TextureCache: VFS read failed for cube '{}'", vfs_path);
        failed_.insert(key);
        return nullptr;
    }

    auto dds = parse_dds(*file_data, vfs_path, max_dimension_);
    if (!dds || !dds->is_cubemap || dds->faces.size() != 6 * dds->mip_count) {
        spdlog::debug("TextureCache: not a cubemap '{}'", vfs_path);
        failed_.insert(key);
        return nullptr;
    }

    // All six sides
    VkDeviceSize total_size = 0;
    for (auto& face : dds->faces) total_size += face.size;

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = total_size;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation,
                        nullptr) != VK_SUCCESS) {
        return nullptr;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    size_t off = 0;
    for (auto& face : dds->faces) {
        std::memcpy(static_cast<char*>(mapped) + off, face.data, face.size);
        off += face.size;
    }
    vmaUnmapMemory(allocator_, staging.allocation);

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = dds->format;
    img_ci.extent = {dds->width, dds->height, 1};
    img_ci.mipLevels = dds->mip_count;
    img_ci.arrayLayers = 6;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    AllocatedImage image{};
    if (vmaCreateImage(allocator_, &img_ci, &img_alloc,
                       &image.image, &image.allocation,
                       nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return nullptr;
    }

    // As above, for six.
    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return nullptr;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = dds->mip_count;
    barrier.subresourceRange.layerCount = 6;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkDeviceSize buf_off = 0;
    std::vector<VkBufferImageCopy> regions(dds->faces.size());
    for (u32 i = 0; i < regions.size(); i++) {
        regions[i].bufferOffset = buf_off;
        regions[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        regions[i].imageSubresource.mipLevel = i % dds->mip_count;
        regions[i].imageSubresource.baseArrayLayer = i / dds->mip_count;
        regions[i].imageSubresource.layerCount = 1;
        regions[i].imageExtent = {dds->faces[i].width, dds->faces[i].height, 1};
        buf_off += dds->faces[i].size;
    }
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<u32>(regions.size()), regions.data());

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    retire_staging(staging);
    // Only while a match is being built, so it may wait.
    flush_and_wait();

    // As a cube
    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = image.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    view_ci.format = dds->format;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = dds->mip_count;
    view_ci.subresourceRange.layerCount = 6;
    if (vkCreateImageView(device_, &view_ci, nullptr, &image.view) != VK_SUCCESS) {
        vmaDestroyImage(allocator_, image.image, image.allocation);
        return nullptr;
    }

    auto ds = allocate_and_write_descriptor(image.view);
    if (ds == VK_NULL_HANDLE) {
        vkDestroyImageView(device_, image.view, nullptr);
        vmaDestroyImage(allocator_, image.image, image.allocation);
        return nullptr;
    }

    auto gpu = std::make_unique<GPUTexture>();
    gpu->image = image;
    gpu->descriptor_set = ds;
    auto* result = gpu.get();
    cache_[key] = std::move(gpu);

    spdlog::info("TextureCache: cubemap '{}' ({}x{} x6, {} levels)", vfs_path,
                 dds->width, dds->height, dds->mip_count);
    return result;
}

bool TextureCache::update_rgba(const GPUTexture* tex, const u8* pixels,
                               u32 width, u32 height) {
    if (!tex || !tex->image.image || !pixels) return false;

    // A film of another size: made anew, or the copy would go beyond the picture.
    if (tex->width != width || tex->height != height) {
        return recreate_rgba_image(const_cast<GPUTexture*>(tex),
                                   pixels, width, height);
    }

    u32 tex_size = width * height * 4;

    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.size = tex_size;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;

    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc,
                        &staging.buffer, &staging.allocation,
                        nullptr) != VK_SUCCESS) {
        return false;
    }

    void* mapped = nullptr;
    vmaMapMemory(allocator_, staging.allocation, &mapped);
    std::memcpy(mapped, pixels, tex_size);
    vmaUnmapMemory(allocator_, staging.allocation);

    // To be written, the copy, to be read.
    VkCommandBuffer cmd = upload_cmd();
    if (cmd == VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
        return false;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = tex->image.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, tex->image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    // A picture of a film. It goes with the next batch and is seen a frame later.
    retire_staging(staging);
    return true;
}

/// A picture file of any kind the games ship, ready to upload. A file that is no picture goes
/// to the DDS reader, which says what is wrong with it.
static std::optional<DDSTexture> read_texture(const std::vector<char>& file,
                                              const std::string& path,
                                              u32 max_dimension) {
    const PictureKind kind = picture_kind(file);
    if (kind == PictureKind::Dds || kind == PictureKind::Unknown)
        return parse_dds(file, path, max_dimension);
    auto picture = decode_picture(file, path, max_dimension);
    if (!picture) return std::nullopt;
    DDSTexture out;
    out.format = VK_FORMAT_R8G8B8A8_UNORM;
    out.width = picture->width;
    out.height = picture->height;
    out.mip_count = 1;
    out.expanded = std::move(picture->rgba);
    out.mips.push_back({reinterpret_cast<const char*>(out.expanded.data()), out.width, out.height,
                        out.expanded.size()});
    return out;
}

const GPUTexture* TextureCache::finalize_load(const std::string& path,
                                              const std::vector<char>& file_data) {
    auto dds = read_texture(file_data, path, max_dimension_);
    if (!dds) {
        spdlog::debug("TextureCache: no picture in '{}'", path);
        failed_.insert(path);
        return nullptr;
    }
    const u32 width = dds->width, height = dds->height, levels = dds->mip_count;
    const u32 left_out = left_out_of(path, levels);
    leave_out(*dds, left_out);

    auto image = upload_dds(*dds);
    if (!image.image) {
        spdlog::debug("TextureCache: upload failed for '{}'", path);
        failed_.insert(path);
        return nullptr;
    }

    auto ds = allocate_and_write_descriptor(image.view);
    if (ds == VK_NULL_HANDLE) {
        // The copy is recorded already, so it has to run before the picture goes.
        flush_and_wait();
        vkDestroyImageView(device_, image.view, nullptr);
        vmaDestroyImage(allocator_, image.image, image.allocation);
        failed_.insert(path);
        return nullptr;
    }

    auto gpu = std::make_unique<GPUTexture>();
    gpu->image = image;
    gpu->descriptor_set = ds;

    gpu->width = width;
    gpu->height = height;
    gpu->levels = levels;
    gpu->left_out = left_out;

    // Counted, because many at once make a frame slow.
    ::osc::Profiler::instance().count("textures uploaded");
    spdlog::debug("TextureCache: loaded '{}' ({}x{}, {} mips)",
                   path, dds->width, dds->height, dds->mip_count);

    auto* raw = gpu.get();
    cache_[path] = std::move(gpu);
    return raw;
}

const GPUTexture* TextureCache::get(const std::string& vfs_path) {
    if (device_ == VK_NULL_HANDLE) return nullptr;

    auto it = cache_.find(vfs_path);
    if (it != cache_.end()) return it->second.get();

    if (waits_) return get_blocking(vfs_path);

    if (failed_.count(vfs_path) || pending_.count(vfs_path)) return nullptr;

    if (!vfs_) {
        failed_.insert(vfs_path);
        return nullptr;
    }

    // Read on another thread.
    pending_.insert(vfs_path);
    auto* vfs = vfs_;
    async_loads_.push_back({vfs_path,
        std::async(std::launch::async, [vfs, vfs_path]()
            -> std::optional<std::vector<char>> {
            return vfs->read_file(vfs_path);
        })
    });
    return nullptr;
}

/// Waits until it is there. Only while a match is being built, because what is made there keeps
/// the picture's view for good.
const GPUTexture* TextureCache::get_blocking(const std::string& vfs_path) {
    if (device_ == VK_NULL_HANDLE) return nullptr;

    auto it = cache_.find(vfs_path);
    if (it != cache_.end()) return it->second.get();

    if (failed_.count(vfs_path)) return nullptr;

    // It is on its way already: waits for that one.
    if (pending_.count(vfs_path)) {
        for (auto it2 = async_loads_.begin(); it2 != async_loads_.end(); ++it2) {
            if (it2->path == vfs_path) {
                auto file_data = it2->future.get(); // truly blocks
                auto path = std::move(it2->path);
                async_loads_.erase(it2);
                pending_.erase(path);
                if (file_data) {
                    auto* tex = finalize_load(path, *file_data);
                    flush_and_wait();
                    return tex;
                }
                failed_.insert(path);
                return nullptr;
            }
        }
        return nullptr;
    }

    if (!vfs_) {
        failed_.insert(vfs_path);
        return nullptr;
    }

    auto file_data = vfs_->read_file(vfs_path);
    if (!file_data) {
        spdlog::debug("TextureCache: VFS read failed for '{}'", vfs_path);
        failed_.insert(vfs_path);
        return nullptr;
    }

    auto* tex = finalize_load(vfs_path, *file_data);
    flush_and_wait();
    return tex;
}

void TextureCache::flush_uploads(u32 max_per_frame) {
    // Memory of copies that are done.
    reclaim_batches();

    u32 processed = 0;

    for (auto it = async_loads_.begin();
         it != async_loads_.end() && processed < max_per_frame; ) {
        // Is it there? Without waiting.
        auto status = it->future.wait_for(std::chrono::seconds(0));
        if (status != std::future_status::ready) {
            ++it;
            continue;
        }

        auto file_data = it->future.get();
        auto path = std::move(it->path);
        it = async_loads_.erase(it);
        pending_.erase(path);

        if (!file_data) {
            spdlog::debug("TextureCache: async VFS read failed for '{}'", path);
            failed_.insert(path);
        } else {
            finalize_load(path, *file_data);
        }
        processed++;
    }

    // All copies since the last frame together, before the frame itself, so that its draws find
    // them. Without waiting: the barriers do that on the card.
    submit_uploads();
}

bool TextureCache::finish_loads(std::span<const std::string* const> only) {
    const auto asked_for = [&](const AsyncLoad& load) {
        return only.empty() || std::any_of(only.begin(), only.end(), [&](const std::string* path) {
                   return *path == load.path;
               });
    };
    std::vector<AsyncLoad> loads, others;
    for (auto& load : async_loads_)
        (asked_for(load) ? loads : others).push_back(std::move(load));
    async_loads_ = std::move(others);
    if (loads.empty()) return false;
    for (auto& load : loads) {
        const auto file_data = load.future.get();
        pending_.erase(load.path);
        if (file_data) finalize_load(load.path, *file_data);
        else failed_.insert(load.path);
    }
    submit_uploads();
    return true;
}

void TextureCache::destroy(VkDevice device, VmaAllocator allocator) {
    // First those that are still being read.
    for (auto& al : async_loads_)
        al.future.wait();
    async_loads_.clear();
    pending_.clear();

    // Copies that were never sent still name the pictures below.
    flush_and_wait();
    if (device_ != VK_NULL_HANDLE) {
        if (arrived_.buffer) vmaDestroyBuffer(allocator_, arrived_.buffer, arrived_.allocation);
        arrived_ = {};
        arrived_mapped_ = nullptr;
        for (auto& b : batches_) {
            release_batch(b);
            if (b.fence) vkDestroyFence(device_, b.fence, nullptr);
            if (b.cmd) vkFreeCommandBuffers(device_, cmd_pool_, 1, &b.cmd);
            b = {};
        }
    }

    for (auto& [path, gpu] : cache_) {
        if (gpu->image.view)
            vkDestroyImageView(device, gpu->image.view, nullptr);
        if (gpu->image.image)
            vmaDestroyImage(allocator, gpu->image.image, gpu->image.allocation);
    }
    cache_.clear();
    other_writes_.clear();
    failed_.clear();
    scene_keys_.clear();

    if (fallback_.image.view)
        vkDestroyImageView(device, fallback_.image.view, nullptr);
    if (fallback_.image.image)
        vmaDestroyImage(allocator, fallback_.image.image, fallback_.image.allocation);
    fallback_ = {};

    if (specteam_fallback_.image.view)
        vkDestroyImageView(device, specteam_fallback_.image.view, nullptr);
    if (specteam_fallback_.image.image)
        vmaDestroyImage(allocator, specteam_fallback_.image.image,
                        specteam_fallback_.image.allocation);
    specteam_fallback_ = {};

    if (normal_fallback_.image.view)
        vkDestroyImageView(device, normal_fallback_.image.view, nullptr);
    if (normal_fallback_.image.image)
        vmaDestroyImage(allocator, normal_fallback_.image.image,
                        normal_fallback_.image.allocation);
    normal_fallback_ = {};

    if (cube_fallback_.image.view)
        vkDestroyImageView(device, cube_fallback_.image.view, nullptr);
    if (cube_fallback_.image.image)
        vmaDestroyImage(allocator, cube_fallback_.image.image,
                        cube_fallback_.image.allocation);
    cube_fallback_ = {};

    // With all of its sets
    if (descriptor_pool_)
        vkDestroyDescriptorPool(device, descriptor_pool_, nullptr);
    descriptor_pool_ = VK_NULL_HANDLE;
    descriptors_left_ = 0;
    for (auto pool : retired_descriptor_pools_)
        vkDestroyDescriptorPool(device, pool, nullptr);
    retired_descriptor_pools_.clear();
    auxiliary_descriptors_.clear();
    auxiliary_layout_ = VK_NULL_HANDLE;
}

} // namespace osc::renderer
