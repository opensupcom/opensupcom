#pragma once

#include "renderer/vk_types.hpp"
#include "core/types.hpp"

#include <vulkan/vulkan.h>

#include <future>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace osc::vfs {
class VirtualFileSystem;
}

namespace osc::renderer {

struct DDSTexture; // forward

/// A texture on the graphics card, with its set.
struct GPUTexture {
    AllocatedImage image{};
    VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
    // Its size, to notice when somebody comes with pixels of another one. The marks of shots
    // are drawn as large as their picture.
    u32 width = 0;
    u32 height = 0;
    // The sampler the descriptor was written with when it is not the cache's own, so recreating
    // the image at another extent keeps it.
    VkSampler sampler_override = VK_NULL_HANDLE;
    // The same image, clamped at its edges: see TextureCache::clamped_descriptor.
    mutable VkDescriptorSet clamped_set = VK_NULL_HANDLE;
    // Those of TextureCache::descriptor_with_sampler.
    mutable std::vector<std::pair<VkDescriptorSet, VkSampler>> other_sets;
    u32 levels = 1; ///< in its file
    u32 left_out = 0; ///< of them, the largest: see TextureCache::set_left_out
};

/// How long a key made from in-memory bytes keeps naming the same image. A VFS path names its
/// own content; a literal like "__terrain_blend0" does not.
enum class TextureLife {
    Process, ///< until destroy()
    Scene,   ///< until release_scene_textures(): the next map brings other bytes
};

/// Textures by their path, loaded when they are needed, each with a set of its own.
class TextureCache {
public:
    /// The game's files, once they are there: the setup screen begins without any. A file that
    /// was missing before is looked for again.
    void set_vfs(vfs::VirtualFileSystem* vfs) {
        vfs_ = vfs;
        failed_.clear();
    }

    /// get() returns the texture at once: a captured picture must not depend on how fast the
    /// disk was.
    void wait_for_files(bool wait) { waits_ = wait; }

    void init(VkDevice device, VmaAllocator allocator,
              VkCommandPool cmd_pool, VkQueue queue,
              VkDescriptorSetLayout ds_layout, VkSampler sampler,
              vfs::VirtualFileSystem* vfs,
              VkDescriptorSetLayout auxiliary_layout = VK_NULL_HANDLE,
              VkSampler clamp_sampler = VK_NULL_HANDLE);

    /// Two in one set (7), LookupName and SecondaryName, because MoltenVK allows eight sets.
    static std::array<VkDescriptorSetLayoutBinding, 2> auxiliary_bindings();

    /// A set of these two, kept. When one of them has arrived it is another set, because a
    /// frame may still be using the first.
    VkDescriptorSet auxiliary_descriptor(VkDescriptorSet lookup,
                                          VkDescriptorSet secondary);

    /// Null while it is still being read, or if it cannot be. The first call begins to read it,
    /// and flush_uploads() has to be called in every frame.
    const GPUTexture* get(const std::string& vfs_path);

    /// Whether get() has looked for this file and there is no picture in it. False for one that
    /// is still on its way.
    bool missing(const std::string& vfs_path) const {
        return failed_.contains(vfs_path);
    }

    /// Whether get() has asked for this file and it is still being read.
    bool on_its_way(const std::string& vfs_path) const {
        return !pending_.empty() && pending_.contains(vfs_path);
    }

    /// Waits until it is there. Only while a match is being built.
    const GPUTexture* get_blocking(const std::string& vfs_path);

    /// From the bytes of a DDS file, under a name of its own. Waits. Null if it did not work.
    const GPUTexture* get_raw(const std::string& key,
                              const std::vector<char>& raw_dds,
                              TextureLife life = TextureLife::Process);

    /// Once a frame: what has been read goes to the card, so many at most.
    void flush_uploads(u32 max_per_frame = 4);

    /// Wait for every picture that was asked for and is not here yet, or for these files alone,
    /// and hand them all to the queue. False when there was none.
    bool finish_loads(std::span<const std::string* const> only = {});

    /// From pixels, width*height*4 bytes, under a name of its own. `sampler_override`: another
    /// sampler than the cache's own. The strategic icons need one that reads by points, because
    /// their shader goes by the exact colour.
    const GPUTexture* upload_rgba(const std::string& key,
                                   const u8* pixels, u32 width, u32 height,
                                   VkSampler sampler_override = VK_NULL_HANDLE,
                                   TextureLife life = TextureLife::Process);

    /// Destroy every TextureLife::Scene texture and forget its key. The device must be idle,
    /// and the caller must drop views and descriptors it copied.
    void release_scene_textures();

    /// Destroy one texture and forget its key. No frame that draws it may be on its way.
    void release(const std::string& key);

    /// `ren_MipSkipLevels`, the option Texture Detail: so many of the largest levels of a picture
    /// are left out when its file is read, but never the last one (exe 0x0091f4e7). What is here
    /// already is read again, and keeps its sets. The device must be idle.
    void set_left_out(u32 levels);
    u32 left_out() const { return left_out_; }

    /// A set of somebody else's into which the view of a picture was written, so that it gets the
    /// new view when the picture is read again.
    void remember(const VkWriteDescriptorSet& write);
    void forget(VkDescriptorSet set);

    /// For a test: the next batch of copies is lost on its way.
    void lose_next_upload() { lose_next_ = true; }

    /// What is held at this moment, for the memory census.
    size_t texture_count() const { return cache_.size(); }
    size_t descriptor_pool_count() const {
        return retired_descriptor_pools_.size() + (descriptor_pool_ ? 1 : 0);
    }

    /// A DDS file with six sides, for what is reflected. Waits. Null if it is missing or no
    /// cube.
    const GPUTexture* get_cube(const std::string& vfs_path);

    /// Other pixels for one from upload_rgba, for films.
    bool update_rgba(const GPUTexture* tex, const u8* pixels,
                     u32 width, u32 height);

    /// One white pixel.
    VkDescriptorSet fallback_descriptor() const { return fallback_.descriptor_set; }

    /// One clear pixel: no team colour.
    VkDescriptorSet specteam_fallback_descriptor() const { return specteam_fallback_.descriptor_set; }

    /// A flat normal.
    VkDescriptorSet normal_fallback_descriptor() const { return normal_fallback_.descriptor_set; }

    /// A black cube: nothing is reflected.
    VkDescriptorSet cube_fallback_descriptor() const { return cube_fallback_.descriptor_set; }

    /// For sets with several textures.
    VkImageView fallback_view() const { return fallback_.image.view; }
    VkImageView zero_fallback_view() const { return specteam_fallback_.image.view; }
    VkImageView normal_fallback_view() const { return normal_fallback_.image.view; }
    VkImageView cube_fallback_view() const { return cube_fallback_.image.view; }

    /// One more set for a texture that is there, with another sampler. It lasts until
    /// destroy().
    VkDescriptorSet descriptor_with_sampler(const GPUTexture* texture,
                                             VkSampler sampler);

    /// The texture as the interface draws it. Retail's primbatcher.fx samples through
    /// LinearSampler, which clamps; with the cache's repeating sampler a picture that is
    /// enlarged shows its opposite edge as a line. Made when the interface first draws the
    /// texture, and then as lasting as `descriptor_set`, through a new image of another size
    /// too.
    VkDescriptorSet clamped_descriptor(const GPUTexture& texture);

    void destroy(VkDevice device, VmaAllocator allocator);

private:
    AllocatedImage upload_dds(const DDSTexture& dds);
    /// How many levels of this picture are left out.
    u32 left_out_of(const std::string& path, u32 levels) const;
    void read_again(const std::string& path, const std::vector<char>& file);
    void copy_auxiliary(VkDescriptorSet lookup, VkDescriptorSet secondary, VkDescriptorSet to);
    u32 left_out_ = 0;
    struct OtherWrite {
        VkWriteDescriptorSet write{};
        VkSampler sampler = VK_NULL_HANDLE;
        const GPUTexture* texture = nullptr;
    };
    std::vector<OtherWrite> other_writes_;
    void create_fallback();
    void create_specteam_fallback();
    void create_normal_fallback();
    /// For matches in which nothing is reflected.
    void create_cube_fallback();
    VkDescriptorSet allocate_and_write_descriptor(
        VkImageView view, VkSampler sampler_override = VK_NULL_HANDLE);
    void write_descriptor(VkDescriptorSet set, VkImageView view, VkSampler sampler);
    VkDescriptorSet allocate_descriptor(VkDescriptorSetLayout layout);
    VkDescriptorSetLayout auxiliary_layout_ = VK_NULL_HANDLE; // renderer-owned
    std::map<std::pair<VkDescriptorSet, VkDescriptorSet>, VkDescriptorSet>
        auxiliary_descriptors_;

    const GPUTexture* finalize_load(const std::string& path,
                                    const std::vector<char>& file_data);

    /// The same texture in another size, with the same set. False if it did not work, and \p
    /// tex is as before.
    bool recreate_rgba_image(GPUTexture* tex, const u8* pixels,
                             u32 width, u32 height);

    std::unordered_map<std::string, std::unique_ptr<GPUTexture>> cache_;
    std::unordered_set<std::string> failed_;
    std::set<std::string> scene_keys_;

    struct AsyncLoad {
        std::string path;
        std::future<std::optional<std::vector<char>>> future;
    };
    std::vector<AsyncLoad> async_loads_;
    std::unordered_set<std::string> pending_;

    // The copies of a frame, sent together. One by one the card would have to wait for each.
    struct UploadBatch {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        // The card reads these until the fence says that it is done.
        std::vector<AllocatedBuffer> staging;
        bool recording = false;
        bool in_flight = false;
        u32 number = 0; ///< what its last command writes to arrived_
        u32 sent = 0;   ///< how often
    };
    // One more than frames in flight, so that the card never reads the one that is being
    // written.
    static constexpr u32 kUploadBatches = 3;
    UploadBatch batches_[kUploadBatches];
    u32 record_batch_ = 0;
    u32 batch_number_ = 0;
    bool lose_next_ = false;
    /// One number for each batch, written by the graphics chip after its copies. A batch that
    /// another program's fault swept away (MVK_CONFIG_RESUME_LOST_DEVICE) signals its fence
    /// like any other, but the number is not there.
    AllocatedBuffer arrived_{};
    volatile u32* arrived_mapped_ = nullptr;

    bool create_upload_batches();
    /// Where to record copies; begins a batch if there is none. VK_NULL_HANDLE: nothing may be
    /// recorded.
    VkCommandBuffer upload_cmd();
    /// It belongs to the batch from here on.
    void retire_staging(AllocatedBuffer staging);
    /// Sends the batch without waiting. It is before the frame's draws in the same queue, and
    /// the barriers do the rest.
    void submit_uploads();
    /// Sends it and waits, for those who draw with the texture in this frame, or destroy a
    /// picture that a copy still names.
    void flush_and_wait();
    /// Memory of copies that are done.
    void reclaim_batches();
    void release_batch(UploadBatch& batch);
    bool send(UploadBatch& batch);
    /// The fence of this batch has signalled: free what it held, or send it again when it did
    /// not arrive. False when it is on its way once more.
    bool settle(UploadBatch& batch);

    GPUTexture fallback_{};
    GPUTexture specteam_fallback_{};
    GPUTexture normal_fallback_{};
    GPUTexture cube_fallback_{};

    // The pool in use; there are more when it is full.
    VkDescriptorPool descriptor_pool_ = VK_NULL_HANDLE;   // current
    u32 descriptors_left_ = 0;                            // in it
    std::vector<VkDescriptorPool> retired_descriptor_pools_; // full, still live
    bool create_descriptor_pool();
    VkDescriptorSetLayout ds_layout_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkSampler clamp_sampler_ = VK_NULL_HANDLE;

    VkDevice device_ = VK_NULL_HANDLE;
    bool waits_ = false;
    VmaAllocator allocator_ = VK_NULL_HANDLE;
    u32 max_dimension_ = 0; // largest image side this device takes
    VkCommandPool cmd_pool_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    vfs::VirtualFileSystem* vfs_ = nullptr;
};

} // namespace osc::renderer
