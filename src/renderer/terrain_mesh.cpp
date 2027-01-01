#include "renderer/terrain_mesh.hpp"
#include "renderer/draw_counter.hpp"

#include "renderer/pipeline_validation.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace osc::renderer {

namespace {

constexpr u32 INDICES = GroundDetail::TRIANGLES * 3;
constexpr u32 QUARTER = GroundDetail::HALF * GroundDetail::HALF * 6;

/// What stands before the heights in their buffer.
struct Header {
    u32 across, down; ///< heights
    f32 unit;
    u32 unused = 0;
};

/// Slopes are kept at every second height.
u32 slopes_along(u32 heights) { return (heights - 1) / 2 + 1; }

} // namespace

const VkVertexInputBindingDescription& TerrainMesh::binding() {
    static const VkVertexInputBindingDescription out{
        0, sizeof(Entry), VK_VERTEX_INPUT_RATE_INSTANCE};
    return out;
}

const VkVertexInputAttributeDescription& TerrainMesh::attribute() {
    static const VkVertexInputAttributeDescription out{
        0, 0, VK_FORMAT_R32G32_UINT, 0};
    return out;
}

u32 TerrainMesh::slope(const map::Heightmap& hm, u32 x, u32 z) {
    // Central differences over the heights beside it.
    const f32 h = hm.get_height_at_grid(x, z);
    const f32 left = x > 0 ? hm.get_height_at_grid(x - 1, z) : h;
    const f32 right =
        x + 1 < hm.grid_width() ? hm.get_height_at_grid(x + 1, z) : h;
    const f32 above = z > 0 ? hm.get_height_at_grid(x, z - 1) : h;
    const f32 below =
        z + 1 < hm.grid_height() ? hm.get_height_at_grid(x, z + 1) : h;
    const f32 nx = left - right, nz = above - below;
    const f32 length = std::sqrt(nx * nx + 4.0f + nz * nz);
    const auto packed = [&](f32 v) {
        return static_cast<u32>(static_cast<u16>(
            static_cast<i16>(std::lround(v / length * 32767.0f))));
    };
    return packed(nx) | packed(nz) << 16;
}

void TerrainMesh::init(VkDevice device, VmaAllocator allocator) {
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    for (u32 i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags =
            i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.bindingCount = static_cast<u32>(bindings.size());
    layout.pBindings = bindings.data();
    if (checked_descriptor_set_layout(device, &layout, nullptr, &set_layout_) !=
        VK_SUCCESS)
        throw std::runtime_error("no descriptor set layout for the ground");

    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                    static_cast<u32>(bindings.size())};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &size;
    if (vkCreateDescriptorPool(device, &pool, nullptr, &pool_) != VK_SUCCESS)
        throw std::runtime_error("no descriptor pool for the ground");
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = pool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &set_layout_;
    if (vkAllocateDescriptorSets(device, &allocate, &set_) != VK_SUCCESS)
        throw std::runtime_error("no descriptor set for the ground");

    entries_.init(allocator, "Ground", sizeof(Entry), 4096);
}

void TerrainMesh::build(const map::Heightmap& hm, VkDevice device,
                        VmaAllocator allocator, VkCommandPool cmd_pool,
                        VkQueue queue) {
    detail_.build(hm);

    const Header header{hm.grid_width(), hm.grid_height(), hm.scale()};
    // Two heights to a word.
    std::vector<u32> heights(sizeof(Header) / 4 + (hm.samples().size() + 1) / 2);
    std::memcpy(heights.data(), &header, sizeof(header));
    std::memcpy(heights.data() + sizeof(Header) / 4, hm.samples().data(),
                hm.samples().size() * sizeof(u16));
    std::vector<u32> slopes;
    const u32 across = slopes_along(hm.grid_width());
    const u32 down = slopes_along(hm.grid_height());
    slopes.reserve(size_t{across} * down);
    for (u32 z = 0; z < down; ++z)
        for (u32 x = 0; x < across; ++x)
            slopes.push_back(slope(hm, x * 2, z * 2));
    auto indices = GroundDetail::triangles();
    const auto quarter = GroundDetail::triangles(GroundDetail::HALF);
    indices.insert(indices.end(), quarter.begin(), quarter.end());

    constexpr VkBufferUsageFlags KEPT = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    heights_ = upload_buffer(device, allocator, cmd_pool, queue, heights.data(),
                             heights.size() * sizeof(u32), KEPT);
    slopes_ = upload_buffer(device, allocator, cmd_pool, queue, slopes.data(),
                            slopes.size() * sizeof(u32), KEPT);
    indices_ = upload_buffer(device, allocator, cmd_pool, queue, indices.data(),
                             indices.size() * sizeof(u16),
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT);

    const std::array<VkDescriptorBufferInfo, 2> infos{{
        {heights_.buffer, 0, VK_WHOLE_SIZE}, {slopes_.buffer, 0, VK_WHOLE_SIZE}}};
    // Two writes: one may only go on from a binding to the next if the same stages read both.
    std::array<VkWriteDescriptorSet, 2> writes{};
    for (u32 i = 0; i < writes.size(); ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set_;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[i].pBufferInfo = &infos[i];
    }
    vkUpdateDescriptorSets(device, static_cast<u32>(writes.size()), writes.data(), 0, nullptr);

    spdlog::info("Ground: {}x{} heights and {}x{} slopes, {} bytes on the "
                 "card; drawn from every one to every {}th",
                 hm.grid_width(), hm.grid_height(), across, down,
                 (heights.size() + slopes.size()) * sizeof(u32),
                 1u << (detail_.levels() - 1));
}

u32 TerrainMesh::refresh(const map::Heightmap& hm,
                         std::span<const map::GridRect> changed) {
    if (!ready()) return 0;
    const auto heights_in = [](const map::GridRect& r) {
        return (r.x1 - r.x0 + 1) * (r.z1 - r.z0 + 1);
    };
    // FAF levels a skirt height by height, a row after a row: put together again it is one
    // block.
    std::vector<map::GridRect> blocks;
    for (const auto& r : changed) {
        blocks.push_back(r);
        while (blocks.size() > 1) {
            const auto a = blocks[blocks.size() - 2], b = blocks.back();
            const map::GridRect both{std::min(a.x0, b.x0), std::min(a.z0, b.z0),
                                     std::max(a.x1, b.x1), std::max(a.z1, b.z1)};
            if (heights_in(both) != heights_in(a) + heights_in(b)) break;
            blocks.pop_back();
            blocks.back() = both;
        }
    }
    u32 count = 0;
    for (const auto& r : blocks) {
        detail_.update(hm, r);
        written_.push_back(r);
        count += heights_in(r);
    }
    return count;
}

void TerrainMesh::upload(VkCommandBuffer cmd, VmaAllocator allocator, u32 frame,
                         const map::Heightmap& hm) {
    if (written_.empty() || !ready()) return;
    const auto& samples = hm.samples();
    for (const auto& r : written_) {
        for (u32 z = r.z0; z <= r.z1; ++z) {
            // Whole words: a height more on either side where one is shared.
            const size_t row = size_t{z} * hm.grid_width();
            const size_t first = (row + r.x0) & ~size_t{1};
            const size_t end =
                std::min((row + r.x1 + 2) & ~size_t{1}, samples.size());
            const size_t whole = (end - first) / 2;
            patch_.add(heights_.buffer, sizeof(Header) + first * sizeof(u16),
                       &samples[first], whole * sizeof(u32));
            if ((end - first) % 2) { // the last of an odd number of heights
                const u32 last = samples[end - 1];
                patch_.add(heights_.buffer,
                           sizeof(Header) + (end - 1) * sizeof(u16), &last,
                           sizeof(u32));
            }
        }
    }
    const u32 across = slopes_along(hm.grid_width());
    const u32 down = slopes_along(hm.grid_height());
    std::vector<u32> row;
    for (const auto& r : written_) {
        // A slope is made from the heights beside it.
        const u32 x0 = r.x0 / 2, x1 = std::min((r.x1 + 1) / 2, across - 1);
        const u32 z0 = r.z0 / 2, z1 = std::min((r.z1 + 1) / 2, down - 1);
        for (u32 z = z0; z <= z1; ++z) {
            row.clear();
            for (u32 x = x0; x <= x1; ++x) row.push_back(slope(hm, x * 2, z * 2));
            patch_.add(slopes_.buffer, (size_t{z} * across + x0) * sizeof(u32),
                       row.data(), row.size() * sizeof(u32));
        }
    }
    // Otherwise it is tried again with the next frame.
    if (patch_.record(cmd, allocator, frame)) written_.clear();
}

TerrainMesh::Entry TerrainMesh::entry(const GroundDetail::Piece& p) {
    return {p.x | p.z << 16, p.level | p.beside[0] << 4 | p.beside[1] << 8 |
                                 p.beside[2] << 12 | p.beside[3] << 16};
}

TerrainMesh::Pieces TerrainMesh::append(
    const std::vector<GroundDetail::Piece>& pieces) {
    const Pieces out{static_cast<u32>(list_.size()),
                     static_cast<u32>(pieces.size())};
    for (const auto& p : pieces) list_.push_back(entry(p));
    return out;
}

void TerrainMesh::choose(const GroundDetail::Look& look, const Frustum& camera,
                         const Frustum* light) {
    detail_.choose(look, camera, light);
    list_.clear();
    seen_ = append(detail_.seen());
    lit_ = append(detail_.lit());
}

TerrainMesh::Pieces TerrainMesh::under(const map::DecalBounds& block) {
    found_.clear();
    detail_.under(block, found_);
    const Pieces out{static_cast<u32>(list_.size()),
                     static_cast<u32>(found_.size())};
    for (const auto& q : found_) {
        Entry e = entry(q.piece);
        e.levels |= q.column / GroundDetail::HALF << 20 |
                    q.row / GroundDetail::HALF << 21;
        list_.push_back(e);
    }
    return out;
}

void TerrainMesh::write(u32 frame) {
    entries_.write(frame, std::span<const Entry>(list_));
}

void TerrainMesh::bind(VkCommandBuffer cmd, VkPipelineLayout layout, u32 set,
                       u32 frame) const {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, set, 1,
                            &set_, 0, nullptr);
    const VkBuffer buffer = entries_.buffer(frame);
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
    vkCmdBindIndexBuffer(cmd, indices_.buffer, 0, VK_INDEX_TYPE_UINT16);
}

void TerrainMesh::draw(VkCommandBuffer cmd, const Pieces& pieces) const {
    if (pieces.count)
        cmd_draw_indexed(cmd, INDICES, pieces.count, 0, 0, pieces.first);
}

void TerrainMesh::draw_mark(VkCommandBuffer cmd, const Pieces& quarters) const {
    if (quarters.count)
        cmd_draw_indexed(cmd, QUARTER, quarters.count, INDICES, 0, quarters.first);
}

void TerrainMesh::clear(VmaAllocator allocator) {
    for (auto* buffer : {&heights_, &slopes_, &indices_}) {
        if (buffer->buffer)
            vmaDestroyBuffer(allocator, buffer->buffer, buffer->allocation);
        *buffer = {};
    }
    patch_.destroy(allocator);
    written_.clear();
    detail_.clear();
    list_.clear();
    seen_ = lit_ = {};
}

void TerrainMesh::destroy(VkDevice device, VmaAllocator allocator) {
    clear(allocator);
    entries_.destroy();
    if (pool_) vkDestroyDescriptorPool(device, pool_, nullptr);
    if (set_layout_) vkDestroyDescriptorSetLayout(device, set_layout_, nullptr);
    pool_ = VK_NULL_HANDLE;
    set_layout_ = VK_NULL_HANDLE;
    set_ = VK_NULL_HANDLE;
}

} // namespace osc::renderer
