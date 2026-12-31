#pragma once

#include "renderer/vk_types.hpp"
#include "core/types.hpp"
#include "ui/typeface.hpp"

#include <vulkan/vulkan.h>

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::renderer {

class FontCache;

/// Where a character is in its picture, and how wide it is.
struct GlyphInfo {
    f32 u0, v0, u1, v1;  // UV coords in atlas
    f32 x_offset;         // left bearing in pixels
    f32 y_offset;         // top bearing in pixels (from baseline)
    f32 width;            // glyph bitmap width in pixels
    f32 height;           // glyph bitmap height in pixels
    f32 x_advance;        // horizontal advance in pixels
    VkDescriptorSet page; // the image the UV coords are in
};

/// The heights of a font at one size.
struct FontMetrics {
    f32 ascent;           // pixels above baseline
    f32 descent;          // pixels below baseline (positive value)
    f32 internal_leading; // the part of the two above that is not the point size
    f32 line_gap;         // extra leading between lines
    f32 line_height;      // ascent + descent + line_gap
};

/// One font at one size, with a picture of every character drawn in it so far. Retail makes
/// them the same way, each when it is first needed (exe 0x00425940). A full image is followed
/// by another, so what a glyph was given stays true for as long as the atlas lives.
struct FontAtlas {
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE; // of the first page
    FontMetrics metrics{};
    std::unordered_map<u32, GlyphInfo> glyphs; // codepoint → glyph
    u32 atlas_width = 0;  // of each page
    u32 atlas_height = 0;

    /// The glyph to draw for a character, made now if this is its first use.
    const GlyphInfo& glyph(u32 codepoint);

    /// Width in logical pixels: from the font itself, so it needs no picture.
    f32 advance(u32 codepoint) const { return face->advance(codepoint, size); }
    f32 advance(std::string_view text) const { return face->advance(text, size); }

    std::shared_ptr<const ui::Typeface> face;
    i32 size = 0;           // in logical pixels, what layout measures with
    f32 device_size = 0.0f; // in the screen's own, what the pictures are made at

    FontCache* cache = nullptr; // makes the glyphs
    std::vector<AllocatedImage> pages;
    /// Where the next glyph goes in the last page, which is filled in rows.
    VkDescriptorSet page = VK_NULL_HANDLE;
    u32 cell = 0; // least room for a glyph, both ways
    u32 pen_x = 0, pen_y = 0, row_height = 0;
};

/// One atlas for each font and size.
class FontCache {
public:
    /// The game's files, once they are there: the setup screen begins without any.
    void set_vfs(vfs::VirtualFileSystem* vfs) { faces_.set_vfs(vfs); }

    void init(VkDevice device, VmaAllocator allocator,
              VkCommandPool cmd_pool, VkQueue queue,
              VkDescriptorSetLayout ds_layout, VkSampler sampler,
              vfs::VirtualFileSystem* vfs);

    /// Loads it if it is not there yet. Null if there is no such font.
    FontAtlas* get(const std::string& family, i32 pointsize);

    /// The heights, loaded if need be.
    const FontMetrics* get_metrics(const std::string& family, i32 pointsize);

    /// Bring the glyphs made since the last call to the GPU. Once a frame, before what draws
    /// them is submitted.
    void upload_new_glyphs();

    void destroy(VkDevice device, VmaAllocator allocator);

    /// How many pixels a point has. The letters are drawn that much larger, and all measures
    /// stay in points. A new value empties the cache.
    void set_render_scale(f32 scale);
    /// Free the atlases an earlier change of scale left. The device must be idle.
    void free_retired_atlases();
    f32 render_scale() const { return render_scale_; }

private:
    friend struct FontAtlas;
    std::string make_key(const std::string& family, i32 pointsize) const;
    FontAtlas* load_font(const std::string& family, i32 pointsize);
    const GlyphInfo& make_glyph(FontAtlas& atlas, u32 codepoint);
    void draw_glyph(FontAtlas& atlas, u32 codepoint, GlyphInfo& out);
    void add_page(FontAtlas& atlas);

    std::unordered_map<std::string, std::unique_ptr<FontAtlas>> cache_;
    ui::Typefaces faces_;
    /// Images of the old scale, which a frame may still be drawing with.
    std::vector<AllocatedImage> retired_images_;
    /// Glyphs that are not on the GPU yet.
    struct NewGlyph {
        VkImage page = VK_NULL_HANDLE;
        bool first_in_page = false;
        u32 x = 0, y = 0, width = 0, height = 0;
        std::vector<u8> pixels;
    };
    std::vector<NewGlyph> new_glyphs_;
    bool upload_refused_ = false; // said once
    f32 render_scale_ = 1.0f;
    u32 max_dimension_ = 16384; // of an image; the device says so in init()

    /// A set for an atlas; a full pool is followed by another one.
    VkDescriptorSet allocate_descriptor();
    std::vector<VkDescriptorPool> descriptor_pools_;
    u32 sets_left_ = 0; ///< in the last of them
    VkDescriptorSetLayout ds_layout_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
};

} // namespace osc::renderer
