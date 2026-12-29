#include "renderer/water_renderer.hpp"
#include "renderer/vk_types.hpp"
#include "map/terrain.hpp"
#include "map/heightmap.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace osc::renderer {

namespace {

AllocatedImage upload_water_image(VkDevice device, VmaAllocator allocator,
                                  VkCommandPool cmd_pool, VkQueue queue,
                                  const void* pixels, VkDeviceSize byte_size,
                                  u32 width, u32 height, VkFormat format) {
    AllocatedImage result{};
    if (!pixels || byte_size == 0 || width == 0 || height == 0) return result;

    VkBufferCreateInfo buffer_ci{};
    buffer_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer_ci.size = byte_size;
    buffer_ci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VmaAllocationCreateInfo buffer_alloc{};
    buffer_alloc.usage = VMA_MEMORY_USAGE_CPU_ONLY;
    AllocatedBuffer staging{};
    if (vmaCreateBuffer(allocator, &buffer_ci, &buffer_alloc,
                        &staging.buffer, &staging.allocation, nullptr) != VK_SUCCESS)
        return result;

    void* mapped = nullptr;
    vmaMapMemory(allocator, staging.allocation, &mapped);
    std::memcpy(mapped, pixels, static_cast<size_t>(byte_size));
    vmaUnmapMemory(allocator, staging.allocation);

    VkImageCreateInfo image_ci{};
    image_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_ci.imageType = VK_IMAGE_TYPE_2D;
    image_ci.format = format;
    image_ci.extent = {width, height, 1};
    image_ci.mipLevels = 1;
    image_ci.arrayLayers = 1;
    image_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    image_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    image_ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VmaAllocationCreateInfo image_alloc{};
    image_alloc.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    if (vmaCreateImage(allocator, &image_ci, &image_alloc,
                       &result.image, &result.allocation, nullptr) != VK_SUCCESS) {
        vmaDestroyBuffer(allocator, staging.buffer, staging.allocation);
        return {};
    }

    VkCommandBufferAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc_info.commandPool = cmd_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &alloc_info, &cmd);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = result.image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, result.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, 1, &barrier);
    vkEndCommandBuffer(cmd);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue);
    vkFreeCommandBuffers(device, cmd_pool, 1, &cmd);
    vmaDestroyBuffer(allocator, staging.buffer, staging.allocation);

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = result.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = format;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device, &view_ci, nullptr, &result.view) != VK_SUCCESS) {
        vmaDestroyImage(allocator, result.image, result.allocation);
        return {};
    }
    return result;
}

} // namespace

f32 WaterRenderer::animation_time(u32 sim_tick, f32 blend_fraction) {
    return static_cast<f32>(sim_tick) +
           std::clamp(blend_fraction, 0.0f, 1.0f);
}

std::vector<f32> WaterRenderer::build_fresnel_lut(f32 bias, f32 power,
                                                   f32 sun_shininess,
                                                   f32 sun_reflection) {
    constexpr u32 kExtent = 128;
    std::vector<f32> pixels(kExtent * kExtent * 2);
    for (u32 y = 0; y < kExtent; ++y) {
        const f32 ndotl = static_cast<f32>(y) / static_cast<f32>(kExtent - 1);
        const f32 edge = std::pow(1.0f - ndotl, power);
        const f32 glow = std::pow(ndotl, sun_shininess) * sun_reflection;
        for (u32 x = 0; x < kExtent; ++x) {
            const f32 depth_bias =
                static_cast<f32>(x) / static_cast<f32>(kExtent - 1) * bias;
            const f32 fresnel = std::clamp(
                edge * (1.0f - depth_bias) + depth_bias, 0.0f, 1.0f);
            const size_t i = (static_cast<size_t>(y) * kExtent + x) * 2;
            pixels[i] = fresnel;
            pixels[i + 1] = fresnel * glow;
        }
    }
    return pixels;
}

std::vector<u8> WaterRenderer::build_utility_texture(
    const std::vector<u8>& foam, const std::vector<u8>& flatness,
    const osc::map::Heightmap& heightmap, f32 surface_elevation,
    f32 abyss_elevation) {
    const u32 width = heightmap.map_width() / 2;
    const u32 height = heightmap.map_height() / 2;
    const size_t texel_count = static_cast<size_t>(width) * height;
    if (width == 0 || height == 0 || foam.size() != texel_count ||
        flatness.size() != texel_count)
        return {};

    // The table for the water (Moho 0x10466320): A foam and R flatness from the map, G the
    // depth and B where there is land, both worked out here from four heights, for every second
    // ogrid. Not the three masks of the map as they stand in the file.
    std::vector<u8> rgba(texel_count * 4);
    const f32 depth_range = surface_elevation - abyss_elevation;
    const u32 max_x = heightmap.map_width();
    const u32 max_z = heightmap.map_height();
    for (u32 z = 0; z < height; ++z) {
        for (u32 x = 0; x < width; ++x) {
            const u32 gx0 = std::min(x * 2, max_x);
            const u32 gz0 = std::min(z * 2, max_z);
            const u32 gx1 = std::min(gx0 + 2, max_x);
            const u32 gz1 = std::min(gz0 + 2, max_z);
            const f32 h00 = heightmap.get_height_at_grid(gx0, gz0);
            const f32 h10 = heightmap.get_height_at_grid(gx1, gz0);
            const f32 h01 = heightmap.get_height_at_grid(gx0, gz1);
            const f32 h11 = heightmap.get_height_at_grid(gx1, gz1);

            const bool any_below = surface_elevation > h00 ||
                                   surface_elevation > h10 ||
                                   surface_elevation > h01 ||
                                   surface_elevation > h11;
            u8 water_depth = 0;
            if (any_below && depth_range > 0.0f) {
                const f32 scaled = std::clamp(
                    (surface_elevation - h00) / depth_range * 255.0f,
                    0.0f, 255.0f);
                // Cut off and not rounded.
                water_depth = static_cast<u8>(scaled);
            }

            const bool any_above = surface_elevation < h00 ||
                                   surface_elevation < h10 ||
                                   surface_elevation < h01 ||
                                   surface_elevation < h11;
            const size_t i = static_cast<size_t>(z) * width + x;
            rgba[i * 4 + 0] = flatness[i];
            rgba[i * 4 + 1] = water_depth;
            rgba[i * 4 + 2] = any_above ? 255 : 0;
            rgba[i * 4 + 3] = foam[i];
        }
    }
    return rgba;
}

std::vector<WaterRenderer::ShorelineVertex>
WaterRenderer::build_shoreline_geometry(
    const osc::map::Heightmap& heightmap, f32 surface_elevation,
    ShorelineCensus* census_out) {
    struct Point {
        f32 x, z, height;
        bool original;
    };

    ShorelineCensus census{};
    std::vector<ShorelineVertex> vertices;
    const u32 max_x = heightmap.map_width();
    const u32 max_z = heightmap.map_height();
    // The shore, for every second ogrid (Moho 0x103dd1d0). Of the 16 cases all but four give
    // something: 0 and 15, which have no shore, and 6 and 9, where it is not clear.
    for (u32 z = 0; z < max_z; z += 2) {
        for (u32 x = 0; x < max_x; x += 2) {
            const u32 x1 = std::min(x + 2, max_x);
            const u32 z1 = std::min(z + 2, max_z);
            const Point corners[4] = {
                {static_cast<f32>(x),  static_cast<f32>(z),
                 heightmap.get_height_at_grid(x, z), true},
                {static_cast<f32>(x1), static_cast<f32>(z),
                 heightmap.get_height_at_grid(x1, z), true},
                {static_cast<f32>(x1), static_cast<f32>(z1),
                 heightmap.get_height_at_grid(x1, z1), true},
                {static_cast<f32>(x),  static_cast<f32>(z1),
                 heightmap.get_height_at_grid(x, z1), true},
            };
            // Round the cell it is A, B, D, C, and in the original's number A, B, C, D.
            const bool dry[4] = {
                corners[0].height >= surface_elevation,
                corners[1].height >= surface_elevation,
                corners[3].height >= surface_elevation,
                corners[2].height >= surface_elevation,
            };
            const u32 code = (dry[0] ? 1u : 0u) |
                             (dry[1] ? 2u : 0u) |
                             (dry[2] ? 4u : 0u) |
                             (dry[3] ? 8u : 0u);
            ++census.cells;
            if (code == 0) {
                ++census.fully_submerged;
                continue;
            }
            if (code == 15) {
                ++census.fully_dry;
                continue;
            }
            ++census.mixed;
            if (code == 6 || code == 9) {
                ++census.ambiguous_diagonal;
                continue;
            }

            std::vector<Point> polygon;
            polygon.reserve(6);
            for (u32 i = 0; i < 4; ++i) {
                const Point& here = corners[i];
                const Point& next = corners[(i + 1) % 4];
                const bool here_water = here.height < surface_elevation;
                const bool next_water = next.height < surface_elevation;
                if (here_water) polygon.push_back(here);
                if (here_water != next_water) {
                    const f32 t = (surface_elevation - here.height) /
                                  (next.height - here.height);
                    polygon.push_back({here.x + (next.x - here.x) * t,
                                       here.z + (next.z - here.z) * t,
                                       surface_elevation, false});
                }
            }
            if (polygon.size() < 3) continue;

            const f32 centre_x = (static_cast<f32>(x) +
                                   static_cast<f32>(x1)) * 0.5f;
            const f32 centre_z = (static_cast<f32>(z) +
                                   static_cast<f32>(z1)) * 0.5f;
            for (Point& p : polygon) {
                if (!p.original) continue;
                // Corners under water go 0.1 outwards (Moho 0x103dbbd0).
                if (p.x < centre_x) p.x -= 0.1f;
                else if (p.x > centre_x) p.x += 0.1f;
                if (p.z < centre_z) p.z -= 0.1f;
                else if (p.z > centre_z) p.z += 0.1f;
            }

            // Triangles from the first corner.
            for (size_t i = 1; i + 1 < polygon.size(); ++i) {
                const Point tri[3] = {polygon[0], polygon[i], polygon[i + 1]};
                for (const Point& p : tri) {
                    vertices.push_back(
                        {p.x, surface_elevation, p.z, 0.0f});
                }
                ++census.triangles;
            }
        }
    }
    if (census_out) *census_out = census;
    return vertices;
}

void WaterRenderer::build(const osc::map::Terrain& terrain,
                          VkDevice device, VmaAllocator allocator,
                          VkCommandPool cmd_pool, VkQueue queue) {
    if (!terrain.has_water()) return;

    has_water_ = true;
    water_elevation_ = terrain.water_elevation();

    // The map's water
    {
        const auto& wp = terrain.water_props();
        if (wp.present) {
            std::memcpy(surface_color_, wp.surface_color,
                        sizeof(surface_color_));
            fresnel_bias_ = wp.fresnel_bias;
            fresnel_power_ = wp.fresnel_power;
            color_lerp_min_ = wp.color_lerp_min;
            color_lerp_max_ = wp.color_lerp_max;
            refraction_scale_ = wp.refraction;
            unit_reflection_ = wp.reflection_unit;
            sky_reflection_ = wp.reflection_sky;
            std::memcpy(sun_direction_, wp.sun_direction,
                        sizeof(sun_direction_));
            std::memcpy(sun_color_, wp.sun_color, sizeof(sun_color_));
            sun_shininess_ = wp.sun_shininess;
            sun_reflection_ = wp.reflection_sun;
            cubemap_path_ = wp.cubemap_path;
            for (int i = 0; i < 4; i++) {
                normal_repeat_[i] = wp.wave_frequencies[i];
                normal_movement_[i][0] = wp.wave_textures[i].scale_x;
                normal_movement_[i][1] = wp.wave_textures[i].scale_y;
                wave_texture_paths_[i] = wp.wave_textures[i].path;
            }
            spdlog::info(
                "Water props: surfaceColor=({:.2f},{:.2f},{:.2f}) "
                "fresnel=({:.2f},{:.2f}) lerp=({:.3f},{:.3f}) refraction={:.4f} "
                "reflection(unit={:.2f},sky={:.2f},sun={:.2f}) cube='{}'",
                surface_color_[0], surface_color_[1], surface_color_[2],
                fresnel_bias_, fresnel_power_, color_lerp_min_,
                color_lerp_max_, refraction_scale_, unit_reflection_,
                sky_reflection_, sun_reflection_, cubemap_path_);
        }
    }

    const auto& hm = terrain.heightmap();
    f32 map_w = static_cast<f32>(hm.map_width());
    f32 map_h = static_cast<f32>(hm.map_height());
    map_width_ = map_w;
    map_height_ = map_h;

    // From two of the map's masks and the heights. The third mask, DepthBias, is only for the
    // map editor.
    auto utility = build_utility_texture(
        terrain.water_foam(), terrain.water_flatness(), hm,
        water_elevation_, terrain.water_props().abyss_elevation);
    u32 utility_w = std::max(hm.map_width() / 2, 1u);
    u32 utility_h = std::max(hm.map_height() / 2, 1u);
    if (utility.size() != static_cast<size_t>(utility_w) * utility_h * 4) {
        spdlog::warn("Water utility inputs missing/misaligned (foam={}, flatness={}, "
                     "expected={}); using named 1x1 fallback",
                     terrain.water_foam().size(), terrain.water_flatness().size(),
                     static_cast<size_t>(utility_w) * utility_h);
        utility = {255, 255, 0, 0};
        utility_w = utility_h = 1;
    }
    utility_image_ = upload_water_image(
        device, allocator, cmd_pool, queue, utility.data(), utility.size(),
        utility_w, utility_h, VK_FORMAT_R8G8B8A8_UNORM);

    // 128x128, by the map's numbers (Moho 0x103db680).
    auto fresnel = build_fresnel_lut(fresnel_bias_, fresnel_power_,
                                     sun_shininess_, sun_reflection_);
    fresnel_image_ = upload_water_image(
        device, allocator, cmd_pool, queue, fresnel.data(),
        fresnel.size() * sizeof(f32), 128, 128, VK_FORMAT_R32G32_SFLOAT);
    spdlog::info("Water inputs: utility={}x{} RGBA8, Fresnel=128x128 RG32F",
                 utility_w, utility_h);

    // The grid
    u32 cols = static_cast<u32>(map_w) / GRID_STEP + 1;
    u32 rows = static_cast<u32>(map_h) / GRID_STEP + 1;

    // Each with its depth
    std::vector<WaterVertex> vertices(cols * rows);
    for (u32 rz = 0; rz < rows; rz++) {
        for (u32 cx = 0; cx < cols; cx++) {
            f32 wx = std::min(static_cast<f32>(cx * GRID_STEP), map_w);
            f32 wz = std::min(static_cast<f32>(rz * GRID_STEP), map_h);
            f32 terrain_h = hm.get_height(wx, wz);
            f32 depth = water_elevation_ - terrain_h;
            if (depth < 0.0f) depth = 0.0f;

            auto& v = vertices[rz * cols + cx];
            v.x = wx;
            v.y = water_elevation_;
            v.z = wz;
            v.depth = depth;
        }
    }

    u32 quads_x = cols - 1;
    u32 quads_z = rows - 1;
    std::vector<u32> indices;
    indices.reserve(quads_x * quads_z * 6);

    for (u32 z = 0; z < quads_z; z++) {
        for (u32 x = 0; x < quads_x; x++) {
            u32 tl = z * cols + x;
            u32 tr = tl + 1;
            u32 bl = (z + 1) * cols + x;
            u32 br = bl + 1;

            indices.push_back(tl);
            indices.push_back(bl);
            indices.push_back(tr);

            indices.push_back(tr);
            indices.push_back(bl);
            indices.push_back(br);
        }
    }

    index_count_ = static_cast<u32>(indices.size());

    ShorelineCensus shoreline_census{};
    auto shoreline_vertices = build_shoreline_geometry(
        hm, water_elevation_, &shoreline_census);
    shoreline_vertex_count_ = static_cast<u32>(shoreline_vertices.size());

    // It ends exactly at the edge of the map.
    spdlog::info("Water mesh: {}x{} grid ({} step), {} verts, {} indices, "
                 "elevation={:.1f}; world extent x[0,{:.0f}] z[0,{:.0f}] "
                 "(map bounds {:.0f}x{:.0f})",
                 cols, rows, GRID_STEP, vertices.size(), index_count_,
                 water_elevation_, map_w, map_h, map_w, map_h);
    spdlog::info(
        "Retail shoreline: {} 2x2 cells (submerged={}, mixed={}, dry={}, "
        "ambiguous={}), {} triangles / {} vertices",
        shoreline_census.cells, shoreline_census.fully_submerged,
        shoreline_census.mixed, shoreline_census.fully_dry,
        shoreline_census.ambiguous_diagonal, shoreline_census.triangles,
        shoreline_vertex_count_);

    vertex_buf_ = upload_buffer(device, allocator, cmd_pool, queue,
                                vertices.data(),
                                vertices.size() * sizeof(WaterVertex),
                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    index_buf_ = upload_buffer(device, allocator, cmd_pool, queue,
                               indices.data(),
                               indices.size() * sizeof(u32),
                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    if (!shoreline_vertices.empty()) {
        shoreline_vertex_buf_ = upload_buffer(
            device, allocator, cmd_pool, queue, shoreline_vertices.data(),
            shoreline_vertices.size() * sizeof(ShorelineVertex),
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
}

void WaterRenderer::destroy(VkDevice device, VmaAllocator allocator) {
    if (vertex_buf_.buffer)
        vmaDestroyBuffer(allocator, vertex_buf_.buffer, vertex_buf_.allocation);
    if (index_buf_.buffer)
        vmaDestroyBuffer(allocator, index_buf_.buffer, index_buf_.allocation);
    if (shoreline_vertex_buf_.buffer)
        vmaDestroyBuffer(allocator, shoreline_vertex_buf_.buffer,
                         shoreline_vertex_buf_.allocation);
    auto destroy_image = [&](AllocatedImage& image) {
        if (image.view) vkDestroyImageView(device, image.view, nullptr);
        if (image.image)
            vmaDestroyImage(allocator, image.image, image.allocation);
        image = {};
    };
    destroy_image(utility_image_);
    destroy_image(fresnel_image_);
    vertex_buf_ = {};
    index_buf_ = {};
    shoreline_vertex_buf_ = {};
    index_count_ = 0;
    shoreline_vertex_count_ = 0;
    has_water_ = false;
}

} // namespace osc::renderer
