#include "renderer/font_cache.hpp"

#include <spdlog/spdlog.h>
#include <vk_mem_alloc.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>

namespace osc::renderer {

/// Characters of ordinary width side by side in a page.
static constexpr u32 GLYPHS_IN_ROW = 16;

/// An image of one byte a pixel for glyphs. Nothing is in it yet.
static AllocatedImage create_r8_image(VmaAllocator allocator, VkDevice device,
                                      u32 width, u32 height) {
    AllocatedImage result{};

    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = VK_FORMAT_R8_UNORM;
    img_ci.extent = {width, height, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo img_alloc{};
    img_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    if (vmaCreateImage(allocator, &img_ci, &img_alloc,
                       &result.image, &result.allocation,
                       nullptr) != VK_SUCCESS) {
        spdlog::error("FontCache: image creation failed");
        return {};
    }

    // Read as (1,1,1,R), so that the interface's own shader can draw it.
    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = result.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = VK_FORMAT_R8_UNORM;
    view_ci.components.r = VK_COMPONENT_SWIZZLE_ONE;
    view_ci.components.g = VK_COMPONENT_SWIZZLE_ONE;
    view_ci.components.b = VK_COMPONENT_SWIZZLE_ONE;
    view_ci.components.a = VK_COMPONENT_SWIZZLE_R;
    view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(device, &view_ci, nullptr, &result.view);

    return result;
}

void FontCache::upload_new_glyphs() {
    if (new_glyphs_.empty()) return;

    // One buffer with all of them, each at an offset that is a multiple of 4.
    const auto room = [](const NewGlyph& g) {
        return (VkDeviceSize{g.pixels.size()} + 3) & ~VkDeviceSize{3};
    };
    VkBufferCreateInfo staging_ci{};
    staging_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    staging_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    for (const NewGlyph& g : new_glyphs_) staging_ci.size += room(g);

    VmaAllocationCreateInfo staging_alloc{};
    staging_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;
    staging_alloc.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
    AllocatedBuffer staging{};
    VmaAllocationInfo mapped{};
    if (vmaCreateBuffer(allocator_, &staging_ci, &staging_alloc, &staging.buffer,
                        &staging.allocation, &mapped) != VK_SUCCESS) {
        // They stay in the list and the next frame tries again.
        if (!upload_refused_)
            spdlog::error("FontCache: staging buffer creation failed");
        upload_refused_ = true;
        return;
    }

    VkCommandBufferAllocateInfo cmd_ai{};
    cmd_ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_ai.commandPool = cmd_pool_;
    cmd_ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &cmd_ai, &cmd);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);

    // Each page once. An earlier frame may still be drawing from it; the first barrier waits
    // for that, because everything goes to one queue.
    std::vector<VkImageMemoryBarrier> barriers;
    for (const NewGlyph& g : new_glyphs_) {
        const auto same = [&](const VkImageMemoryBarrier& b) {
            return b.image == g.page;
        };
        if (std::any_of(barriers.begin(), barriers.end(), same)) continue;
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout = g.first_in_page
                                ? VK_IMAGE_LAYOUT_UNDEFINED
                                : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.image = g.page;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barriers.push_back(barrier);
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, static_cast<u32>(barriers.size()),
                         barriers.data());

    VkDeviceSize offset = 0;
    for (const NewGlyph& g : new_glyphs_) {
        std::memcpy(static_cast<u8*>(mapped.pMappedData) + offset,
                    g.pixels.data(), g.pixels.size());
        VkBufferImageCopy region{};
        region.bufferOffset = offset;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {static_cast<i32>(g.x), static_cast<i32>(g.y), 0};
        region.imageExtent = {g.width, g.height, 1};
        vkCmdCopyBufferToImage(cmd, staging.buffer, g.page,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        offset += room(g);
    }
    vmaFlushAllocation(allocator_, staging.allocation, 0, VK_WHOLE_SIZE);

    for (VkImageMemoryBarrier& barrier : barriers) {
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, static_cast<u32>(barriers.size()),
                         barriers.data());
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue_);

    vkFreeCommandBuffers(device_, cmd_pool_, 1, &cmd);
    vmaDestroyBuffer(allocator_, staging.buffer, staging.allocation);
    new_glyphs_.clear();
}

void FontCache::init(VkDevice device, VmaAllocator allocator,
                     VkCommandPool cmd_pool, VkQueue queue,
                     VkDescriptorSetLayout ds_layout, VkSampler sampler,
                     vfs::VirtualFileSystem* vfs) {
    device_ = device;
    allocator_ = allocator;
    cmd_pool_ = cmd_pool;
    queue_ = queue;
    ds_layout_ = ds_layout;
    sampler_ = sampler;
    VmaAllocatorInfo device_info{};
    vmaGetAllocatorInfo(allocator_, &device_info);
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device_info.physicalDevice, &properties);
    max_dimension_ = properties.limits.maxImageDimension2D;
    faces_.set_vfs(vfs);
}

VkDescriptorSet FontCache::allocate_descriptor() {
    VkDescriptorSetAllocateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &ds_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    // Counted, because Vulkan 1.0 lets nobody ask a pool for more than it has.
    if (sets_left_ == 0) {
        constexpr u32 SETS = 64;
        const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SETS};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = SETS;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (vkCreateDescriptorPool(device_, &pool_ci, nullptr, &pool) == VK_SUCCESS) {
            descriptor_pools_.push_back(pool);
            sets_left_ = SETS;
        }
    }
    if (sets_left_ > 0) {
        --sets_left_;
        info.descriptorPool = descriptor_pools_.back();
        if (vkAllocateDescriptorSets(device_, &info, &set) == VK_SUCCESS)
            return set;
    }
    spdlog::error("FontCache: no descriptor for another font; its text is not drawn");
    return VK_NULL_HANDLE;
}

std::string FontCache::make_key(const std::string& family, i32 pointsize) const {
    return family + ":" + std::to_string(pointsize);
}

FontAtlas* FontCache::load_font(const std::string& family, i32 pointsize) {
    // Drawn at the size of the screen's pixels, and measured in points.
    const f32 rs = (render_scale_ > 0.0f) ? render_scale_ : 1.0f;
    // The size comes from Lua. 16 cells of it have to fit in one image, or the sums below no
    // longer fit in 32 bits either.
    const i64 wanted_pt = std::llround(static_cast<f32>(pointsize) * rs);
    if (wanted_pt > static_cast<i64>(max_dimension_ / GLYPHS_IN_ROW - 2)) {
        static std::set<std::string> warned;
        if (warned.insert(make_key(family, pointsize)).second)
            spdlog::warn("FontCache: {} at {} points is larger than an image can be",
                         family, pointsize);
        return nullptr;
    }
    const i32 device_pt = std::max(1, static_cast<i32>(wanted_pt));

    // Typefaces falls back to Arial for a family that is not there: without an atlas there are
    // no glyphs and no metrics, and a stand-in is far better.
    auto face = faces_.get(family);
    if (!face) return nullptr;

    // Widths and heights come from the size in points, by which layout measures
    // (FontMetricsProvider), and not from the rounded one in pixels.
    auto atlas = std::make_unique<FontAtlas>();
    atlas->face = std::move(face);
    atlas->size = pointsize;
    atlas->device_size = static_cast<f32>(device_pt);
    const auto metrics = atlas->face->metrics(atlas->size);
    atlas->metrics.ascent = metrics.ascent;
    atlas->metrics.descent = metrics.descent;
    atlas->metrics.internal_leading = metrics.internal_leading;
    atlas->metrics.line_gap = metrics.external_leading;
    atlas->metrics.line_height =
        metrics.ascent + metrics.descent + metrics.external_leading;

    // A page has room for ASCII: 6 rows of 16 glyphs, each with a pixel of nothing around it so
    // that a neighbour never shows.
    const auto next_pow2 = [](u32 v) {
        u32 power = 1;
        while (power < v) power *= 2;
        return power;
    };
    atlas->cache = this;
    atlas->cell = static_cast<u32>(device_pt) + 2;
    atlas->atlas_width = next_pow2(GLYPHS_IN_ROW * atlas->cell);
    atlas->atlas_height = next_pow2(6 * atlas->cell);

    // Nearly every font is used for ordinary text, so these come together and not one upload at
    // a time. Any other character is made when it is drawn.
    for (u32 codepoint = ' '; codepoint <= '~'; ++codepoint)
        atlas->glyph(codepoint);

    std::string key = make_key(family, pointsize);
    auto* ptr = atlas.get();
    cache_[key] = std::move(atlas);

    spdlog::debug("FontCache: loaded {} {}pt ({}x{} pages)", family, pointsize,
                  ptr->atlas_width, ptr->atlas_height);
    return ptr;
}

const GlyphInfo& FontCache::make_glyph(FontAtlas& atlas, u32 codepoint) {
    // A line break or a tab in a line of text has a width and no picture.
    const bool control = codepoint == 0x7F || (codepoint > 0 && codepoint < ' ');

    GlyphInfo gi{};
    // Every character no font has is the one picture of code point 0.
    if (codepoint != 0 && !control && atlas.face->lacks(codepoint))
        gi = atlas.glyph(0);
    else if (!control)
        draw_glyph(atlas, codepoint, gi);
    // One without a picture still has a width, such as the blank.
    gi.x_advance = atlas.advance(codepoint);
    return atlas.glyphs.emplace(codepoint, gi).first->second;
}

void FontCache::draw_glyph(FontAtlas& atlas, u32 codepoint, GlyphInfo& out) {
    const auto picture = atlas.face->draw(codepoint, atlas.device_size);
    if (picture.pixels.empty()) return;

    // With a pixel of padding all round. No glyph is as large as a page, but the numbers are
    // the font file's.
    const u32 row_width = GLYPHS_IN_ROW * atlas.cell;
    const u32 copy_w = std::min(picture.width, row_width - 2);
    const u32 copy_h = std::min(picture.height, atlas.atlas_height - 2);
    const u32 room_w = std::max(atlas.cell, copy_w + 2);
    const u32 room_h = std::max(atlas.cell, copy_h + 2);

    if (atlas.pen_x + room_w > row_width) {
        atlas.pen_y += atlas.row_height;
        atlas.pen_x = atlas.row_height = 0;
    }
    const bool first =
        atlas.pages.empty() || atlas.pen_y + room_h > atlas.atlas_height;
    if (first) add_page(atlas);
    const u32 x = atlas.pen_x, y = atlas.pen_y;
    atlas.pen_x += room_w;
    atlas.row_height = std::max(atlas.row_height, room_h);

    if (atlas.page) {
        NewGlyph glyph{atlas.pages.back().image, first, x, y, copy_w + 2,
                       copy_h + 2, {}};
        glyph.pixels.resize(size_t{glyph.width} * glyph.height, 0);
        for (u32 row = 0; row < copy_h; ++row)
            std::memcpy(&glyph.pixels[size_t{row + 1} * glyph.width + 1],
                        &picture.pixels[size_t{row} * picture.width], copy_w);
        new_glyphs_.push_back(std::move(glyph));
    }

    // In points.
    const f32 inv_rs = 1.0f / render_scale_;
    out.u0 = static_cast<f32>(x + 1) / atlas.atlas_width;
    out.v0 = static_cast<f32>(y + 1) / atlas.atlas_height;
    out.u1 = static_cast<f32>(x + 1 + copy_w) / atlas.atlas_width;
    out.v1 = static_cast<f32>(y + 1 + copy_h) / atlas.atlas_height;
    out.x_offset = static_cast<f32>(picture.x) * inv_rs;
    out.y_offset = static_cast<f32>(picture.y) * inv_rs;
    out.width = static_cast<f32>(copy_w) * inv_rs;
    out.height = static_cast<f32>(copy_h) * inv_rs;
    out.page = atlas.page;
}

/// The next image for this atlas's glyphs. Without a device, as in a test that only measures,
/// or when the device refuses, it is one that nothing draws.
void FontCache::add_page(FontAtlas& atlas) {
    atlas.pen_x = atlas.pen_y = atlas.row_height = 0;
    atlas.page = VK_NULL_HANDLE;
    AllocatedImage& image = atlas.pages.emplace_back();
    if (!device_ || !allocator_) return;
    image = create_r8_image(allocator_, device_, atlas.atlas_width,
                            atlas.atlas_height);
    if (!image.view) return;
    atlas.page = allocate_descriptor();
    if (!atlas.page) return;
    if (atlas.pages.size() == 1) atlas.descriptor_set = atlas.page;

    VkDescriptorImageInfo img_info{};
    img_info.sampler = sampler_;
    img_info.imageView = image.view;
    img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = atlas.page;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &img_info;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

void FontCache::set_render_scale(f32 scale) {
    if (scale <= 0.0f) scale = 1.0f;
    if (std::abs(scale - render_scale_) < 0.01f) return;
    // What this frame has collected so far still draws with the old glyphs.
    upload_new_glyphs();
    render_scale_ = scale;
    // The old ones have the wrong size now. Their images are kept until nobody can be drawing
    // with them any more.
    for (auto& [key, atlas] : cache_) {
        retired_images_.insert(retired_images_.end(), atlas->pages.begin(),
                               atlas->pages.end());
    }
    cache_.clear();
    spdlog::info("FontCache: render scale {:.2f} — atlases will reload", scale);
}

void FontCache::free_retired_atlases() {
    for (auto& img : retired_images_) {
        if (img.view) vkDestroyImageView(device_, img.view, nullptr);
        if (img.image) vmaDestroyImage(allocator_, img.image, img.allocation);
    }
    retired_images_.clear();
}

FontAtlas* FontCache::get(const std::string& family, i32 pointsize) {
    std::string key = make_key(family, pointsize);
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second.get();
    return load_font(family, pointsize);
}

const FontMetrics* FontCache::get_metrics(const std::string& family, i32 pointsize) {
    const FontAtlas* atlas = get(family, pointsize);
    if (!atlas) return nullptr;
    return &atlas->metrics;
}

const GlyphInfo& FontAtlas::glyph(u32 codepoint) {
    const auto it = glyphs.find(codepoint);
    return it != glyphs.end() ? it->second : cache->make_glyph(*this, codepoint);
}

void FontCache::destroy(VkDevice device, VmaAllocator allocator) {
    new_glyphs_.clear();
    for (auto& [key, atlas] : cache_) {
        for (const AllocatedImage& page : atlas->pages) {
            if (page.view) vkDestroyImageView(device, page.view, nullptr);
            if (page.image) vmaDestroyImage(allocator, page.image, page.allocation);
        }
    }
    cache_.clear();
    free_retired_atlases();
    faces_.set_vfs(nullptr);

    for (VkDescriptorPool pool : descriptor_pools_)
        vkDestroyDescriptorPool(device, pool, nullptr);
    descriptor_pools_.clear();
    sets_left_ = 0;
}

} // namespace osc::renderer
