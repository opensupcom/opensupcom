#define VMA_IMPLEMENTATION
#include "core/app_clock.hpp"
#include "core/frame_meter.hpp"
#include "renderer/renderer.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/pipeline_validation.hpp"
#include "renderer/terrain_texture_layout.hpp"
#include "renderer/frame_capture.hpp"
#include "renderer/full_screen.hpp"
#include "renderer/world_border.hpp"
#include "core/game_profile.hpp"
#include "core/preferences.hpp"
#include "core/profiler.hpp"
#include "renderer/pipeline_builder.hpp"
#include "renderer/presentation_switches.hpp"
#include "renderer/shader_utils.hpp"
#include "renderer/shadow_projection.hpp"
#include "renderer/sampled_attachment.hpp"
#include "renderer/terrain_mesh.hpp"
#include "sim/scm_parser.hpp"
#include "sim/sim_state.hpp"
#include "sim/entity.hpp"
#include "sim/unit.hpp"
#include "map/terrain.hpp"
#include "map/decal_geometry.hpp"
#include "renderer/frustum.hpp"
#include "map/pathfinding_grid.hpp"
#include "map/visibility_grid.hpp"
#include "ui/build_in_hand.hpp"
#include "ui/world_view.hpp"
#include "ui/lua_call.hpp"

#include <VkBootstrap.h>
#include <GLFW/glfw3.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <sstream>
#include <unordered_map>

extern "C" {
#include <lua.h>
}

/// An error of Vulkan, with its place.
#define VK_CHECK(call) do { \
    VkResult vk_check_res_ = (call); \
    if (vk_check_res_ != VK_SUCCESS) \
        spdlog::error("Vulkan error {} at {}:{}: {}", \
                      static_cast<int>(vk_check_res_), __FILE__, __LINE__, #call); \
} while(0)

namespace osc::renderer {

// The shaders have these numbers written in them.
static_assert(static_cast<u32>(blueprints::MeshMaterial::Unit) == 1);
static_assert(static_cast<u32>(blueprints::MeshMaterial::VertexNormal) == 2);
static_assert(static_cast<u32>(blueprints::MeshMaterial::NormalMappedAlpha) == 3);
static_assert(static_cast<u32>(
                  blueprints::MeshMaterial::UndulatingNormalMappedAlpha) == 4);
static_assert(static_cast<u32>(blueprints::MeshMaterial::NormalMappedTerrain) == 5);
static_assert(static_cast<u32>(blueprints::MeshMaterial::Aeon) == 6);
static_assert(static_cast<u32>(blueprints::MeshMaterial::Insect) == 7);
static_assert(static_cast<u32>(blueprints::MeshMaterial::Seraphim) == 8);
static_assert(static_cast<u32>(blueprints::MeshMaterial::MapImager) == 26);

GhostTint build_ghost_tint(bool valid) {
    // 0xD800D800 and 0xD8D80000 (exe 0x0085a4d3). UnitPlacePS does not look at their alpha, it
    // has its own.
    constexpr f32 ON = 216.0f / 255.0f;
    return valid ? GhostTint{0.0f, ON, 0.0f, 0.2f} : GhostTint{ON, 0.0f, 0.0f, 0.2f};
}

// The same as the block SceneUBO in shader_utils.cpp, byte for byte: only vec4 and mat4, so
// that std140 has no gaps. Written once a frame, and read by all that draws the scene.
struct SceneUBO {
    f32 view_proj[16];   // 0
    f32 eye[4];          // 64  xyz eye position, w = time
    f32 sun[4];          // 80  sunDir.xyz, lightingMultiplier in .w
    f32 sun_color[4];    // 96  rgb
    f32 sun_ambience[4]; // 112 rgb
    f32 shadow_fill[4];  // 128 rgb
    f32 fog_color[4];    // 144 rgb of the map's distance fog
    f32 water_params[4]; // 160 x=surfaceElev y=abyssElev z=rampFlag w=envFlag
    f32 cam_right[4];    // 176 xyz=billboard right, w=mirrored reflection pass
    f32 cam_up[4];       // 192 xyz
    f32 specular_color[4];// 208 SCMAP SpecularColor (terrain.fx)
    f32 cam_back[4];     // 224 xyz third view axis, w = vanilla mesh.fx
    f32 fog_range[4];    // 240 view depth of the fog's start and end, on/off
};                       // 256 bytes
static_assert(sizeof(SceneUBO) == 256, "SceneUBO must match std140 GLSL block");

/// terrain_frag / terrain_normal_frag push block: map size, technique, strata tile scales.
/// Every device allows 128 bytes.
constexpr u32 TERRAIN_PUSH_SIZE = 96;

/// The push constants of decal.vert and the four programs behind it.
struct DecalPush {
    u32 type;
    f32 alpha;
    std::array<f32, 2> map_size, corner, across, along;
};
static_assert(sizeof(DecalPush) == sizeof(f32) * 10);

/// mesh_vert / mesh_frag push block: bone offsets, material family and pass, shell offset.
constexpr u32 MESH_PUSH_SIZE = 24;

/// The families that fill a battle: units, trees, rocks and wrecks. Each has a program of
/// mesh_frag that can do nothing else. Most of them then never discard, and the GPU need not
/// draw what they cover.
constexpr std::array FAMILIES_WITH_A_PROGRAM{
    blueprints::MeshMaterial::Unit, blueprints::MeshMaterial::Aeon,
    blueprints::MeshMaterial::Insect, blueprints::MeshMaterial::Seraphim,
    blueprints::MeshMaterial::VertexNormal,
    blueprints::MeshMaterial::NormalMappedAlpha,
    blueprints::MeshMaterial::UndulatingNormalMappedAlpha,
    blueprints::MeshMaterial::NormalMappedTerrain,
    blueprints::MeshMaterial::Wreckage};

// The wheel, from GLFW.
static void glfw_scroll_callback(GLFWwindow* window, double /*xoffset*/,
                                 double yoffset) {
    auto* renderer =
        static_cast<Renderer*>(glfwGetWindowUserPointer(window));
    if (renderer) renderer->on_scroll(yoffset);
}

void Renderer::on_scroll(f64 y_offset) {
    // Only through the controls, once: the view zooms, a list scrolls, and gamemain.lua hands
    // it on where a panel is. If it zoomed here as well it would count twice.
    ui_dispatch_.on_scroll(y_offset);
}

namespace {
bool g_headless = false;
}

void set_headless(bool headless) { g_headless = headless; }

namespace {
bool g_hidden_window = true; // only main() shows one: a test that makes its own Renderer must not
}
void set_hidden_window(bool hidden) { g_hidden_window = hidden; }
bool hidden_window() { return g_hidden_window; }
bool is_headless() { return g_headless; }

void Renderer::submit_frame(const VkSubmitInfo& submit, VkFence fence) {
    // For a test: the so many-th picture of the program is the one that is lost.
    static const char* const lose = std::getenv("OSC_STAGE_LOSE_DEVICE");
    static long left = lose ? std::strtol(lose, nullptr, 10) : 0;
    VkResult sent = vkQueueSubmit(graphics_queue_, 1, &submit, fence);
    if (lose && --left == 0) sent = VK_ERROR_DEVICE_LOST;
    VK_CHECK(sent);
    device_lost_ |= sent == VK_ERROR_DEVICE_LOST;
}

void Renderer::log_effect_capture_stats() const {
    spdlog::info("[capture] camera x={:.9g} z={:.9g} zoom={:.9g} yaw={:.9g}", camera_.target_x(),
                 camera_.target_z(), camera_.distance(), camera_.yaw());
    const auto& waits = unit_renderer_.texture_waits();
    spdlog::info("[capture] mesh_textures stand_ins={} units_missing={} props_missing={} "
                 "held_back={} waited={} waits={} waited_ms={:.1f}",
                 waits.stand_ins, waits.units, waits.props, waits.held_back, waits.waited, waits.waits,
                 waits.waited_ms);
    spdlog::info("[capture] particle_emitters={} active={} particles={} lights={}",
        particle_emitter_count(), particle_active_emitter_count(),
        particle_count(), light_particle_count());
    const auto& beams = beam_stats();
    spdlog::info("[capture] beams matched={} hidden={} orphaned={} "
        "unimplemented={} invalid={} submitted={} waiting={} overflow={} "
        "culled={} weapon={}",
        beams.matched, beams.hidden, beams.orphaned, beams.unimplemented,
        beams.invalid, beams.submitted, beams.waiting, beams.overflow,
        beams.culled, beams.weapon);
    spdlog::info("[capture] bloom drawn={} add={:.4f} scale={:.2f} blur={}x{:.2f}",
                 bloom_drawn_, bloom_.glow_copy_add, bloom_.glow_copy_scale,
                 bloom_.blur_count, bloom_.blur_scale);
    spdlog::info("[capture] decal_sight records={} unseen={}",
                 runtime_decal_census_.records, runtime_decal_census_.unseen);
    spdlog::info("[capture] runtime_normal_decals records={} stored={} "
                 "submitted={}",
                 runtime_decal_census_.normal_only,
                 runtime_decal_census_.normal_stored,
                 runtime_decal_census_.normal_submitted);
    const auto& textures = particle_texture_stats();
    spdlog::info("[capture] particle_textures billboard_groups={} ready={} "
        "waiting={} waiting_instances={} trail_groups={} "
        "trail_ready={} trail_waiting={}",
        textures.billboard_groups, textures.billboard_ready,
        textures.billboard_waiting, textures.billboard_waiting_instances,
        textures.trail_groups, textures.trail_ready, textures.trail_waiting);
}

bool Renderer::init(u32 width, u32 height, const std::string& title) {
    // Before glfwInit(): on macOS that alone makes the program an app of the desktop and can
    // switch the screen to another space.
    if (is_headless()) {
        spdlog::info("Renderer::init refused: headless run "
                     "(no window, no GLFW init)");
        return false;
    }

    // OSC_NO_SCREEN=<pixels a point>: a hidden window of a machine nobody is logged in at.
    // Cocoa waits for ever there. GLFW's platform without a screen gives the same surface to
    // draw to, and no window; pictures come out as on a display with that many pixels a point
    // (2: Retina).
    const char* no_screen = hidden_window() ? std::getenv("OSC_NO_SCREEN") : nullptr;
    const int screenless = no_screen ? std::clamp(std::atoi(no_screen), 1, 4) : 0;
    if (screenless) glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_NULL);

    // From OpenSupcom.app GLFW would make the app's Resources the working folder, and a
    // relative path on the command line, read after this, would lead nowhere.
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
    // The Vulkan loader that the program is linked with, for GLFW here and for vk-bootstrap
    // below. By themselves they look for one by a name that the one in OpenSupcom.app has not.
    glfwInitVulkanLoader(vkGetInstanceProcAddr);
    if (!glfwInit()) {
        spdlog::error("Failed to initialize GLFW");
        return false;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    if (hidden_window()) {
        // A real window that is never shown. Everything can be drawn and read back.
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    const int pixels = std::max(1, screenless);
    window_ = glfwCreateWindow(static_cast<int>(width) * pixels,
                               static_cast<int>(height) * pixels,
                               title.c_str(), nullptr, nullptr);
    if (!window_) {
        spdlog::error("Failed to create GLFW window");
        glfwTerminate();
        return false;
    }
    window_width_ = width;
    window_height_ = height;

    // The game draws its own pointer.
    glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);

    screenless_scale_ = screenless;
    measure_content_scale();

    glfwSetWindowUserPointer(window_, this);
    glfwSetScrollCallback(window_, glfw_scroll_callback);
    ui_dispatch_.install_callbacks(window_);

    // The window is not shown yet: it would be empty for more than a second, until there is
    // something to draw with. It appears with the first picture, and not at all if Vulkan
    // fails.

    vkb::InstanceBuilder inst_builder(vkGetInstanceProcAddr);
    inst_builder
        .set_app_name("OpenSupcom")
        .require_api_version(1, 0, 0);
#ifdef __APPLE__
    // MoltenVK has to be asked for in this way. It comes without validation layers.
    inst_builder.enable_extension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
#else
    inst_builder
        .request_validation_layers(true)
        .use_default_debug_messenger();
#endif
    if (screenless) inst_builder.enable_extension(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME);
    auto inst_ret = inst_builder.build();

    if (!inst_ret) {
        spdlog::error("Failed to create Vulkan instance: {}",
                      inst_ret.error().message());

        // What is really missing, because vk-bootstrap's message fits several causes: no
        // loader, no driver, or a GLFW without Vulkan.
        spdlog::error("  glfwVulkanSupported() = {}",
                      glfwVulkanSupported() ? "true" : "false");
        u32 glfw_ext_count = 0;
        const char** glfw_exts =
            glfwGetRequiredInstanceExtensions(&glfw_ext_count);
        spdlog::error("  GLFW requires {} instance extension(s){}",
                      glfw_ext_count, glfw_exts ? "" : " (returned NULL)");
        for (u32 i = 0; i < glfw_ext_count && glfw_exts; ++i)
            spdlog::error("    needs: {}", glfw_exts[i]);

        u32 avail = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &avail, nullptr);
        spdlog::error("  loader reports {} instance extension(s) available",
                      avail);
        bool has_surface = false;
        if (avail > 0) {
            std::vector<VkExtensionProperties> props(avail);
            vkEnumerateInstanceExtensionProperties(nullptr, &avail,
                                                   props.data());
            for (const auto& p : props) {
                spdlog::error("    has: {}", p.extensionName);
                if (std::strcmp(p.extensionName,
                                VK_KHR_SURFACE_EXTENSION_NAME) == 0)
                    has_surface = true;
            }
        }

        // Without VK_KHR_surface there is no driver. The loader has some extensions of its own,
        // so their number says nothing.
        if (!has_surface) {
            spdlog::error("  NO VK_KHR_surface -> the loader located no ICD. "
                          "MoltenVK is not being found; this is an environment "
                          "difference, not a code fault, and the engine cannot "
                          "fix it from in here.");
#ifdef __APPLE__
            spdlog::error("  Point the loader at MoltenVK and run again:");
            spdlog::error("    export VK_ICD_FILENAMES=<vulkan-sdk>/MoltenVK/"
                          "MoltenVK/dynamic/dylib/macOS/MoltenVK_icd.json");
            spdlog::error("  (needed when the SDK is hand-installed outside "
                          "/usr/local/share/vulkan/icd.d)");
#endif
        }

        glfwDestroyWindow(window_);
        glfwTerminate();
        return false;
    }

    auto vkb_inst = inst_ret.value();
    instance_ = vkb_inst.instance;
    debug_messenger_ = vkb_inst.debug_messenger;

    // GLFW 3.4 makes none on its platform without a screen.
    const auto make_surface = [&]() -> VkResult {
        if (!screenless)
            return glfwCreateWindowSurface(instance_, window_, nullptr, &surface_);
        const auto create = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateHeadlessSurfaceEXT"));
        VkHeadlessSurfaceCreateInfoEXT info{};
        info.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
        return create ? create(instance_, &info, nullptr, &surface_)
                      : VK_ERROR_EXTENSION_NOT_PRESENT;
    };
    if (make_surface() != VK_SUCCESS) {
        spdlog::error("Failed to create window surface");
        return false;
    }

    // With BC textures and anisotropic filtering.
    VkPhysicalDeviceFeatures required_features{};
    required_features.textureCompressionBC = VK_TRUE;
    required_features.samplerAnisotropy = VK_TRUE;
    required_features.shaderClipDistance = VK_TRUE; // the sides of a mark

    vkb::PhysicalDeviceSelector selector(vkb_inst);
    auto phys_ret = selector
        .set_surface(surface_)
        .set_minimum_version(1, 0)
        .set_required_features(required_features)
        .select();

    if (!phys_ret) {
        spdlog::error("No suitable Vulkan GPU found: {}",
                      phys_ret.error().message());
        return false;
    }

    auto vkb_phys = phys_ret.value();
    physical_device_ = vkb_phys.physical_device;
    spdlog::info("Vulkan GPU: {}", vkb_phys.name);
    VkPhysicalDeviceProperties device_properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &device_properties);

    vkb::DeviceBuilder dev_builder(vkb_phys);
    auto dev_ret = dev_builder.build();
    if (!dev_ret) {
        spdlog::error("Failed to create Vulkan device: {}",
                      dev_ret.error().message());
        return false;
    }

    auto vkb_dev = dev_ret.value();
    device_ = vkb_dev.device;
    begin_pipeline_validation(device_, device_properties.limits);

    auto gq = vkb_dev.get_queue(vkb::QueueType::graphics);
    auto gqi = vkb_dev.get_queue_index(vkb::QueueType::graphics);
    if (!gq || !gqi) {
        spdlog::error("Failed to get graphics queue");
        return false;
    }
    graphics_queue_ = gq.value();
    graphics_queue_family_ = gqi.value();

    VmaAllocatorCreateInfo alloc_ci{};
    alloc_ci.physicalDevice = physical_device_;
    alloc_ci.device = device_;
    alloc_ci.instance = instance_;
    if (vmaCreateAllocator(&alloc_ci, &allocator_) != VK_SUCCESS) {
        spdlog::error("Failed to create VMA allocator");
        return false;
    }

    // A surface without a screen has no size of its own and takes this one; a window's surface
    // already has the window's.
    int surface_w = 0, surface_h = 0;
    glfwGetFramebufferSize(window_, &surface_w, &surface_h);
    if (!create_swapchain(static_cast<u32>(std::max(surface_w, 1)),
                          static_cast<u32>(std::max(surface_h, 1))))
        return false;

    // First of all that needs it.
    select_depth_format();

    create_depth_image();

    create_render_pass();
    create_framebuffers();

    VkCommandPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_ci.queueFamilyIndex = graphics_queue_family_;
    pool_ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VK_CHECK(vkCreateCommandPool(device_, &pool_ci, nullptr, &cmd_pool_));

    VkCommandBufferAllocateInfo cmd_ai{};
    cmd_ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_ai.commandPool = cmd_pool_;
    cmd_ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_ai.commandBufferCount = FRAMES_IN_FLIGHT;
    vkAllocateCommandBuffers(device_, &cmd_ai, cmd_buf_);

    VkFenceCreateInfo fence_ci{};
    fence_ci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_ci.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    VkSemaphoreCreateInfo sem_ci{};
    sem_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VK_CHECK(vkCreateFence(device_, &fence_ci, nullptr, &render_fence_[i]));
        VK_CHECK(vkCreateSemaphore(device_, &sem_ci, nullptr, &present_semaphore_[i]));
        VK_CHECK(vkCreateSemaphore(device_, &sem_ci, nullptr, &render_semaphore_[i]));
    }

    // Set 0: a texture.
    {
        VkDescriptorSetLayoutBinding sampler_binding{};
        sampler_binding.binding = 0;
        sampler_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        sampler_binding.descriptorCount = 1;
        sampler_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = 1;
        ds_ci.pBindings = &sampler_binding;
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr, &texture_ds_layout_));
    }

    // Two more textures in one set, because Apple's chips allow eight sets only.
    {
        const auto bindings = TextureCache::auxiliary_bindings();
        VkDescriptorSetLayoutCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.bindingCount = static_cast<u32>(bindings.size());
        ci.pBindings = bindings.data();
        if (checked_descriptor_set_layout(device_, &ci, nullptr,
                                         &mesh_auxiliary_ds_layout_) != VK_SUCCESS) {
            spdlog::error("Could not create the mesh auxiliary texture layout");
            return false;
        }
    }

    {
        VkDescriptorSetLayoutBinding ssbo_binding{};
        ssbo_binding.binding = 0;
        ssbo_binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        ssbo_binding.descriptorCount = 1;
        ssbo_binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = 1;
        ds_ci.pBindings = &ssbo_binding;
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr, &bone_ds_layout_));
    }

// 26 textures and three samplers.
    {
        const auto terrain_bindings = terrain_texture_bindings();

        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = static_cast<u32>(terrain_bindings.size());
        ds_ci.pBindings = terrain_bindings.data();
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr,
                                    &terrain_tex_ds_layout_));
    }

    // water2.fx, HighFidelity: four wave normals, UtilityTextureC, the Fresnel table, the
    // picture behind the surface, the reflection, and the sky.
    {
        std::array<VkDescriptorSetLayoutBinding, 9> wave_bindings{};
        for (u32 i = 0; i < wave_bindings.size(); i++) {
            wave_bindings[i].binding = i;
            wave_bindings[i].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wave_bindings[i].descriptorCount = 1;
            wave_bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = static_cast<u32>(wave_bindings.size());
        ds_ci.pBindings = wave_bindings.data();
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr,
                                    &water_tex_ds_layout_));
    }

    // Repeats, and is sharp at an angle.
    {
        VkSamplerCreateInfo sampler_ci{};
        sampler_ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler_ci.magFilter = VK_FILTER_LINEAR;
        sampler_ci.minFilter = VK_FILTER_LINEAR;
        sampler_ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sampler_ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler_ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler_ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sampler_ci.anisotropyEnable = VK_TRUE;
        sampler_ci.maxAnisotropy = 8.0f;
        sampler_ci.maxLod = 16.0f;
        VK_CHECK(vkCreateSampler(device_, &sampler_ci, nullptr, &texture_sampler_));
    }

    // Pictures of the screen end at their edge, and so do the pictures and letters of the
    // interface (primbatcher.fx, LinearSampler). TWaterLayAlphaMask reads by points. Waves and
    // sky repeat.
    {
        VkSamplerCreateInfo sampler_ci{};
        sampler_ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler_ci.magFilter = VK_FILTER_LINEAR;
        sampler_ci.minFilter = VK_FILTER_LINEAR;
        sampler_ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sampler_ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.maxLod = 16.0f;
        VK_CHECK(vkCreateSampler(device_, &sampler_ci, nullptr,
                                 &water_clamp_sampler_));
        sampler_ci.magFilter = VK_FILTER_NEAREST;
        sampler_ci.minFilter = VK_FILTER_NEAREST;
        sampler_ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_ci.maxLod = 0.0f;
        VK_CHECK(vkCreateSampler(device_, &sampler_ci, nullptr,
                                 &water_point_sampler_));
    }

    // primbatcher.fx, PointSampler, for the strategic icons.
    {
        VkSamplerCreateInfo sampler_ci{};
        sampler_ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler_ci.magFilter = VK_FILTER_NEAREST;
        sampler_ci.minFilter = VK_FILTER_NEAREST;
        sampler_ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler_ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler_ci.maxLod = 0.0f;
        VK_CHECK(vkCreateSampler(device_, &sampler_ci, nullptr,
                                 &icon_point_sampler_));
    }

    // First, because the pipelines and the particles refer to it.
    {
        VkDescriptorSetLayoutBinding ubo_binding{};
        ubo_binding.binding = 0;
        ubo_binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        ubo_binding.descriptorCount = 1;
        ubo_binding.stageFlags =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = 1;
        ds_ci.pBindings = &ubo_binding;
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr,
                                             &scene_ubo_ds_layout_));

        for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
            VkBufferCreateInfo buf_ci{};
            buf_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            buf_ci.size = sizeof(SceneUBO);
            buf_ci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

            VmaAllocationCreateInfo alloc_ci{};
            alloc_ci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
            alloc_ci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

            auto create_ubo = [&](AllocatedBuffer& buffer, void*& mapped) {
                VmaAllocationInfo info{};
                VK_CHECK(vmaCreateBuffer(allocator_, &buf_ci, &alloc_ci,
                                         &buffer.buffer, &buffer.allocation,
                                         &info));
                mapped = info.pMappedData;
            };
            create_ubo(scene_ubo_buf_[i], scene_ubo_mapped_[i]);
            create_ubo(reflection_scene_ubo_buf_[i],
                       reflection_scene_ubo_mapped_[i]);
        }

        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                       FRAMES_IN_FLIGHT * 2};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = FRAMES_IN_FLIGHT * 2;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr,
                                        &scene_ubo_ds_pool_));

        for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
            VkDescriptorSetAllocateInfo alloc_info{};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = scene_ubo_ds_pool_;
            VkDescriptorSetLayout layouts[2] = {scene_ubo_ds_layout_,
                                                scene_ubo_ds_layout_};
            VkDescriptorSet sets[2]{};
            alloc_info.descriptorSetCount = 2;
            alloc_info.pSetLayouts = layouts;
            VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info, sets));
            scene_ubo_ds_[i] = sets[0];
            reflection_scene_ubo_ds_[i] = sets[1];

            VkDescriptorBufferInfo infos[2]{};
            infos[0] = {scene_ubo_buf_[i].buffer, 0, sizeof(SceneUBO)};
            infos[1] = {reflection_scene_ubo_buf_[i].buffer, 0,
                        sizeof(SceneUBO)};
            VkWriteDescriptorSet writes[2]{};
            for (u32 j = 0; j < 2; ++j) {
                writes[j].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[j].dstSet = sets[j];
                writes[j].dstBinding = 0;
                writes[j].descriptorCount = 1;
                writes[j].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                writes[j].pBufferInfo = &infos[j];
            }
            vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
        }
    }

    create_shadow_resources();

    // The scene is drawn into a picture of its own, so its pass is needed for the pipelines.
    create_bloom_resources();

    // The normals of the ground come before the shadows and the ground itself.
    create_terrain_normal_resources();

    // For the scene's pass.
    terrain_mesh_.init(device_, allocator_);
    create_pipelines();

    // These need the shadow's pass and the bones.
    create_shadow_pipelines();

    // Each draws one triangle over the whole picture.
    create_bloom_pipelines();

    // The fog: bodies counted into the stencil, and the darkening after it (vision.fx,
    // frame.fx). In the scene's pass.
    vision_renderer_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                          scene_render_pass_, scene_ubo_ds_layout_);
    range_renderer_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                         scene_render_pass_, scene_ubo_ds_layout_);
    boundary_renderer_.init(device_, scene_render_pass_, scene_ubo_ds_layout_);
    sky_renderer_.init(device_, scene_render_pass_, scene_ubo_ds_layout_, texture_ds_layout_);
    square_renderer_.init(device_, allocator_, scene_render_pass_, scene_ubo_ds_layout_);
    init_cartographic();

    ui_renderer_.init(device_, allocator_);

    overlay_renderer_.init(device_, allocator_);
    command_renderer_.init(device_, allocator_, scene_render_pass_, texture_ds_layout_);

    beam_renderer_.init(device_, allocator_, scene_render_pass_,
                         texture_ds_layout_, scene_ubo_ds_layout_);
    selection_renderer_.init(device_, allocator_, scene_render_pass_,
                             texture_ds_layout_, scene_ubo_ds_layout_,
                             water_clamp_sampler_);
    for (auto& brackets : cartographic_selection_)
        brackets.init(device_, allocator_, render_pass_, texture_ds_layout_,
                      scene_ubo_ds_layout_, water_clamp_sampler_);
    particle_renderer_.init(device_, allocator_, scene_render_pass_,
                            texture_ds_layout_, scene_ubo_ds_layout_,
                            texture_sampler_);

    // The icons.
    strategic_icon_renderer_.init(device_, allocator_);

    profile_overlay_.init(device_, allocator_);
    performance_overlay_.init(allocator_);

    if (!pipeline_validation_succeeded(device_)) {
        spdlog::error("Renderer initialization rejected: invalid pipeline contract; see named errors above");
        return false;
    }
    initialized_ = true;
    spdlog::info("Renderer initialized ({}x{})", width, height);
    return true;
}

void Renderer::measure_content_scale() {
    // Pixels a point, 2.0 on Retina. The interface is laid out in points and enlarged when it
    // is drawn.
    int win_w = 0, fb_w = 0, fb_h = 0, win_h = 0;
    glfwGetWindowSize(window_, &win_w, &win_h);
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    if (win_w <= 0 || win_h <= 0 || fb_w <= 0 || fb_h <= 0) return;
    const f32 sx = static_cast<f32>(fb_w) / static_cast<f32>(win_w);
    const f32 sy = static_cast<f32>(fb_h) / static_cast<f32>(win_h);
    const f32 scale = screenless_scale_
                          ? static_cast<f32>(screenless_scale_)
                          : std::clamp(std::max(sx, sy), 0.5f, 4.0f);
    if (scale == content_scale_) return;
    content_scale_ = scale;
    spdlog::info("UI scale: content scale {:.2f} (fb {}x{}, window {}x{})",
                 content_scale_, fb_w, fb_h, win_w, win_h);
}

bool Renderer::create_swapchain(u32 width, u32 height) {
    asked_width_ = width;
    asked_height_ = height;
    vkb::SwapchainBuilder builder(physical_device_, device_, surface_);
    auto sc_ret = builder
        .set_desired_format({VK_FORMAT_B8G8R8A8_UNORM,
                             VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        // FIFO waits for the screen. A window that nobody sees has none, and there it could
        // wait for ever, so nothing waits.
        .set_desired_present_mode(hidden_window() || !vertical_sync_
                                      ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                      : VK_PRESENT_MODE_FIFO_KHR)
        .set_desired_extent(width, height)
        .add_image_usage_flags(VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
        .set_old_swapchain(swapchain_)
        .build();

    if (!sc_ret) {
        spdlog::error("Failed to create swapchain: {}",
                      sc_ret.error().message());
        return false;
    }

    auto vkb_sc = sc_ret.value();
    swapchain_ = vkb_sc.swapchain;
    swapchain_format_ = vkb_sc.image_format;
    swapchain_images_ = vkb_sc.get_images().value();
    swapchain_image_views_ = vkb_sc.get_image_views().value();

    window_width_ = vkb_sc.extent.width;
    window_height_ = vkb_sc.extent.height;

    return true;
}

void Renderer::select_depth_format() {
    // The lines of FAF need a stencil. D24S8 for graphics cards that have no D32S8.
    const VkFormat candidates[] = {VK_FORMAT_D32_SFLOAT_S8_UINT,
                                   VK_FORMAT_D24_UNORM_S8_UINT};
    for (VkFormat fmt : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physical_device_, fmt, &props);
        if (props.optimalTilingFeatures &
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depth_format_ = fmt;
            const char* name = (fmt == VK_FORMAT_D32_SFLOAT_S8_UINT)
                                   ? "D32_SFLOAT_S8_UINT"
                                   : "D24_UNORM_S8_UINT";
            spdlog::info("Depth format resolved to {}", name);
            return;
        }
    }
    // Neither is there: what is made next will fail and say so.
    spdlog::error(
        "No supported depth+stencil format found; falling back to D32_SFLOAT_S8_UINT");
    depth_format_ = VK_FORMAT_D32_SFLOAT_S8_UINT;
}

void Renderer::create_depth_image() {
    VkImageCreateInfo img_ci{};
    img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_ci.imageType = VK_IMAGE_TYPE_2D;
    img_ci.format = depth_format_;
    img_ci.extent = {window_width_, window_height_, 1};
    img_ci.mipLevels = 1;
    img_ci.arrayLayers = 1;
    img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
    img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

    VmaAllocationCreateInfo alloc_ci{};
    alloc_ci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
    alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

    VK_CHECK(vmaCreateImage(allocator_, &img_ci, &alloc_ci,
                   &depth_image_.image, &depth_image_.allocation, nullptr));

    VkImageViewCreateInfo view_ci{};
    view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_ci.image = depth_image_.image;
    view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_ci.format = depth_format_;
    view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                                          VK_IMAGE_ASPECT_STENCIL_BIT;
    view_ci.subresourceRange.levelCount = 1;
    view_ci.subresourceRange.layerCount = 1;
    VK_CHECK(vkCreateImageView(device_, &view_ci, nullptr, &depth_image_.view));
}

void Renderer::create_render_pass() {
    VkAttachmentDescription color_att{};
    color_att.format = swapchain_format_;
    color_att.samples = VK_SAMPLE_COUNT_1_BIT;
    color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color_att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentDescription depth_att{};
    depth_att.format = depth_format_;
    depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
    depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // The lines begin with a stencil of 0, so that each pixel is painted once.
    depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_ref{};
    color_ref.attachment = 0;
    color_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depth_ref{};
    depth_ref.attachment = 1;
    depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color_ref;
    subpass.pDepthStencilAttachment = &depth_ref;

    std::array<VkAttachmentDescription, 2> attachments = {color_att, depth_att};

    std::array<VkSubpassDependency, 2> deps{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo rp_ci{};
    rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp_ci.attachmentCount = static_cast<u32>(attachments.size());
    rp_ci.pAttachments = attachments.data();
    rp_ci.subpassCount = 1;
    rp_ci.pSubpasses = &subpass;
    rp_ci.dependencyCount = static_cast<u32>(deps.size());
    rp_ci.pDependencies = deps.data();

    VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr, &render_pass_));
}

void Renderer::create_framebuffers() {
    framebuffers_.resize(swapchain_image_views_.size());
    for (size_t i = 0; i < swapchain_image_views_.size(); i++) {
        std::array<VkImageView, 2> views = {swapchain_image_views_[i],
                                             depth_image_.view};

        VkFramebufferCreateInfo fb_ci{};
        fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb_ci.renderPass = render_pass_;
        fb_ci.attachmentCount = static_cast<u32>(views.size());
        fb_ci.pAttachments = views.data();
        fb_ci.width = window_width_;
        fb_ci.height = window_height_;
        fb_ci.layers = 1;

        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr, &framebuffers_[i]));
    }
}

namespace {
constexpr VkFormat kMaskFormat = VK_FORMAT_R8_UNORM;
constexpr VkDeviceSize kLightUboBytes = sizeof(f32) * 20;
} // namespace

void Renderer::create_shadow_resources() {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &properties);
    most_shadow_map_size_ = properties.limits.maxImageDimension2D;
    shadow_map_size_ = std::min(shadow_map_size_, most_shadow_map_size_);

    // Two things for two shaders: the depth for mesh.fx, and for terrain.fx a mask that is dark
    // where the shadow is.
    {
        VkAttachmentDescription mask_att{};
        mask_att.format = kMaskFormat;
        mask_att.samples = VK_SAMPLE_COUNT_1_BIT;
        mask_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        mask_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        mask_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        mask_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentDescription depth_att{};
        depth_att.format = VK_FORMAT_D32_SFLOAT;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference mask_ref{};
        mask_ref.attachment = 0;
        mask_ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference depth_ref{};
        depth_ref.attachment = 1;
        depth_ref.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &mask_ref;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency dep{};
        dep.srcSubpass = 0;
        dep.dstSubpass = VK_SUBPASS_EXTERNAL;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        std::array<VkAttachmentDescription, 2> attachments{mask_att, depth_att};
        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(attachments.size());
        rp_ci.pAttachments = attachments.data();
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = 1;
        rp_ci.pDependencies = &dep;

        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr, &shadow_render_pass_));
    }

    // One pass for both directions. Its dependency lets the second read what the first has
    // written.
    {
        VkAttachmentDescription color{};
        color.format = kMaskFormat;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &ref;
        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        ci.attachmentCount = 1;
        ci.pAttachments = &color;
        ci.subpassCount = 1;
        ci.pSubpasses = &subpass;
        ci.dependencyCount = static_cast<u32>(deps.size());
        ci.pDependencies = deps.data();
        VK_CHECK(vkCreateRenderPass(device_, &ci, nullptr,
                                    &shadow_blur_render_pass_));
    }

    auto create_sampler = [&](VkFilter filter, VkSampler& sampler) {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ci.magFilter = filter;
        ci.minFilter = filter;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        ci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        ci.compareEnable = VK_FALSE;
        ci.maxLod = 1.0f;
        VK_CHECK(vkCreateSampler(device_, &ci, nullptr, &sampler));
    };
    create_sampler(VK_FILTER_NEAREST, shadow_sampler_);
    create_sampler(VK_FILTER_NEAREST, shadow_mask_point_sampler_);
    create_sampler(VK_FILTER_LINEAR, shadow_mask_linear_sampler_);

    // mat4 lightViewProj + vec4(size of a texel, bias, whether it is blurred).
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VkBufferCreateInfo ubo_ci{};
        ubo_ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        ubo_ci.size = kLightUboBytes;
        ubo_ci.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        alloc_ci.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VmaAllocationInfo info{};
        VK_CHECK(vmaCreateBuffer(allocator_, &ubo_ci, &alloc_ci,
                        &light_ubo_[i].buffer, &light_ubo_[i].allocation, &info));
        light_ubo_mapped_[i] = info.pMappedData;
    }

    // What the scene reads: depth, numbers, mask, blurred mask.
    {
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        bindings[0].binding = 0;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[0].descriptorCount = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[1].binding = 1;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[1].descriptorCount = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_VERTEX_BIT;
        for (u32 binding = 2; binding <= 3; ++binding) {
            bindings[binding].binding = binding;
            bindings[binding].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[binding].descriptorCount = 1;
            bindings[binding].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }

        VkDescriptorSetLayoutCreateInfo ds_ci{};
        ds_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ds_ci.bindingCount = static_cast<u32>(bindings.size());
        ds_ci.pBindings = bindings.data();
        VK_CHECK(checked_descriptor_set_layout(device_, &ds_ci, nullptr, &shadow_ds_layout_));
    }

    // One set for each frame.
    {
        std::array<VkDescriptorPoolSize, 2> pool_sizes{};
        pool_sizes[0] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                         FRAMES_IN_FLIGHT * 3};
        pool_sizes[1] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, FRAMES_IN_FLIGHT};

        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = FRAMES_IN_FLIGHT;
        pool_ci.poolSizeCount = static_cast<u32>(pool_sizes.size());
        pool_ci.pPoolSizes = pool_sizes.data();
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr, &shadow_ds_pool_));

        for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
            VkDescriptorSetAllocateInfo alloc_info{};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = shadow_ds_pool_;
            alloc_info.descriptorSetCount = 1;
            alloc_info.pSetLayouts = &shadow_ds_layout_;
            VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info, &shadow_ds_[i]));
        }
    }

    // What the blurring reads: the mask, and then the half-blurred one.
    {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo layout_ci{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layout_ci.bindingCount = 1;
        layout_ci.pBindings = &binding;
        VK_CHECK(checked_descriptor_set_layout(device_, &layout_ci, nullptr,
                                              &shadow_blur_ds_layout_));
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                       FRAMES_IN_FLIGHT * 2};
        VkDescriptorPoolCreateInfo pool_ci{
            VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool_ci.maxSets = FRAMES_IN_FLIGHT * 2;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr,
                                        &shadow_blur_ds_pool_));
        std::array<VkDescriptorSetLayout, FRAMES_IN_FLIGHT * 2> layouts{};
        layouts.fill(shadow_blur_ds_layout_);
        std::array<VkDescriptorSet, FRAMES_IN_FLIGHT * 2> sets{};
        VkDescriptorSetAllocateInfo alloc{
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = shadow_blur_ds_pool_;
        alloc.descriptorSetCount = static_cast<u32>(sets.size());
        alloc.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(device_, &alloc, sets.data()));
        for (u32 frame = 0; frame < FRAMES_IN_FLIGHT; ++frame) {
            shadow_blur_h_ds_[frame] = sets[frame * 2];
            shadow_blur_v_ds_[frame] = sets[frame * 2 + 1];
        }
    }

    create_shadow_maps();
}

void Renderer::create_shadow_maps() {
    auto create_image = [&](AllocatedImage& image, VkFormat format,
                            VkImageUsageFlags usage,
                            VkImageAspectFlags aspect) {
        VkImageCreateInfo img_ci{};
        img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        img_ci.imageType = VK_IMAGE_TYPE_2D;
        img_ci.format = format;
        img_ci.extent = {shadow_map_size_, shadow_map_size_, 1};
        img_ci.mipLevels = 1;
        img_ci.arrayLayers = 1;
        img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        img_ci.usage = usage;

        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VK_CHECK(vmaCreateImage(allocator_, &img_ci, &alloc_ci,
                                &image.image, &image.allocation, nullptr));

        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = image.image;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = format;
        view_ci.subresourceRange.aspectMask = aspect;
        view_ci.subresourceRange.levelCount = 1;
        view_ci.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(device_, &view_ci, nullptr, &image.view));
    };

    for (u32 frame = 0; frame < FRAMES_IN_FLIGHT; ++frame) {
        create_image(shadow_image_[frame], VK_FORMAT_D32_SFLOAT,
                     VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT,
                     VK_IMAGE_ASPECT_DEPTH_BIT);
        for (AllocatedImage* mask : {&shadow_mask_image_[frame],
                                     &shadow_mask_h_image_[frame],
                                     &shadow_mask_v_image_[frame]}) {
            create_image(*mask, kMaskFormat,
                         VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                             VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }

    auto create_framebuffer = [&](VkRenderPass pass,
                                  const VkImageView* attachments, u32 count,
                                  VkFramebuffer& framebuffer) {
        VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        ci.renderPass = pass;
        ci.attachmentCount = count;
        ci.pAttachments = attachments;
        ci.width = shadow_map_size_;
        ci.height = shadow_map_size_;
        ci.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &ci, nullptr, &framebuffer));
    };
    for (u32 frame = 0; frame < FRAMES_IN_FLIGHT; ++frame) {
        std::array<VkImageView, 2> views{shadow_mask_image_[frame].view,
                                         shadow_image_[frame].view};
        create_framebuffer(shadow_render_pass_, views.data(),
                           static_cast<u32>(views.size()),
                           shadow_framebuffer_[frame]);
        create_framebuffer(shadow_blur_render_pass_,
                           &shadow_mask_h_image_[frame].view, 1,
                           shadow_blur_h_framebuffer_[frame]);
        create_framebuffer(shadow_blur_render_pass_,
                           &shadow_mask_v_image_[frame].view, 1,
                           shadow_blur_v_framebuffer_[frame]);
    }

    // All of it into the sets.
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        VkDescriptorImageInfo img_info{};
        img_info.sampler = shadow_sampler_;
        img_info.imageView = shadow_image_[i].view;
        img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkDescriptorBufferInfo buf_info{};
        buf_info.buffer = light_ubo_[i].buffer;
        buf_info.offset = 0;
        buf_info.range = kLightUboBytes;

        VkDescriptorImageInfo raw_mask_info{
            shadow_mask_point_sampler_, shadow_mask_image_[i].view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo blur_mask_info{
            shadow_mask_linear_sampler_, shadow_mask_v_image_[i].view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

        std::array<VkWriteDescriptorSet, 4> writes{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = shadow_ds_[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &img_info;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = shadow_ds_[i];
        writes[1].dstBinding = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[1].pBufferInfo = &buf_info;
        writes[2] = writes[0];
        writes[2].dstBinding = 2;
        writes[2].pImageInfo = &raw_mask_info;
        writes[3] = writes[0];
        writes[3].dstBinding = 3;
        writes[3].pImageInfo = &blur_mask_info;

        vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()),
                               writes.data(), 0, nullptr);
    }
    {
        std::array<VkDescriptorSet, FRAMES_IN_FLIGHT * 2> sets{};
        std::array<VkDescriptorImageInfo, FRAMES_IN_FLIGHT * 2> infos{};
        std::array<VkWriteDescriptorSet, FRAMES_IN_FLIGHT * 2> writes{};
        for (u32 frame = 0; frame < FRAMES_IN_FLIGHT; ++frame) {
            sets[frame * 2] = shadow_blur_h_ds_[frame];
            sets[frame * 2 + 1] = shadow_blur_v_ds_[frame];
            infos[frame * 2] = {shadow_mask_point_sampler_,
                                shadow_mask_image_[frame].view,
                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            infos[frame * 2 + 1] = {shadow_mask_linear_sampler_,
                                    shadow_mask_h_image_[frame].view,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        for (u32 i = 0; i < writes.size(); ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = sets[i];
            writes[i].dstBinding = 0;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &infos[i];
        }
        vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()),
                               writes.data(), 0, nullptr);
    }

    spdlog::info("Shadow maps: {} by {}", shadow_map_size_, shadow_map_size_);
}

void Renderer::destroy_shadow_maps() {
    for (u32 frame = 0; frame < FRAMES_IN_FLIGHT; ++frame) {
        for (VkFramebuffer* target : {&shadow_framebuffer_[frame], &shadow_blur_h_framebuffer_[frame],
                                      &shadow_blur_v_framebuffer_[frame]}) {
            vkDestroyFramebuffer(device_, *target, nullptr);
            *target = VK_NULL_HANDLE;
        }
        for (AllocatedImage* image : {&shadow_image_[frame], &shadow_mask_image_[frame],
                                      &shadow_mask_h_image_[frame], &shadow_mask_v_image_[frame]}) {
            if (image->view) vkDestroyImageView(device_, image->view, nullptr);
            if (image->image) vmaDestroyImage(allocator_, image->image, image->allocation);
            *image = {};
        }
    }
}

std::array<f32, 16> Renderer::compute_light_vp(
    const map::Terrain& terrain) const {
    struct Point { f32 x, y, z; };
    const auto& hm = terrain.heightmap();
    if (shadow_heightfield_source_ == &terrain &&
        shadow_height_samples_.size() ==
            static_cast<size_t>(hm.grid_width()) * hm.grid_height()) {
        for (const auto& r : hm.changed_since(shadow_heightfield_revision_)) {
            for (u32 z = r.z0; z <= r.z1; ++z)
                for (u32 x = r.x0; x <= r.x1; ++x)
                    shadow_height_samples_[static_cast<size_t>(z) *
                                               hm.grid_width() + x] =
                        hm.get_height_at_grid(x, z);
            shadow_heightfield_.update(r);
        }
        shadow_heightfield_revision_ = hm.revision();
    } else {
        shadow_height_samples_.resize(
            static_cast<size_t>(hm.grid_width()) * hm.grid_height());
        for (u32 z = 0; z < hm.grid_height(); ++z) {
            for (u32 x = 0; x < hm.grid_width(); ++x) {
                shadow_height_samples_[static_cast<size_t>(z) *
                                           hm.grid_width() + x] =
                    hm.get_height_at_grid(x, z);
            }
        }
        shadow_heightfield_.build(shadow_height_samples_.data(),
                                  hm.grid_width(), hm.grid_height(), 1.0f);
        shadow_heightfield_source_ = &terrain;
        shadow_heightfield_revision_ = hm.revision();
    }

    // The part of the map that is lit for shadows: the boxes of all leaves of the heights that
    // the view meets, as in retail (CHeightField::ConvexIntersection). A few rays through the
    // picture would miss some, and what stands there would have no shadow.
    const f32 aspect = static_cast<f32>(window_width_) /
                       static_cast<f32>(window_height_);
    // As far as ren_ShadowCoeff (3.0) times the zoom, and not as far as the camera sees (Moho
    // 0x10370070).
    constexpr f32 kRetailShadowCoeff = 3.0f;
    const auto camera_vp = camera_.view_proj(
        aspect, kRetailShadowCoeff * camera_.distance());
    Frustum camera_solid(camera_vp);
    map::TerrainQuadtree::ConvexBounds accepted{};
    shadow_heightfield_.convex_intersection(camera_solid.plane_equations(),
                                             accepted);

    Point lo{}, hi{};
    if (accepted.accepted_cells != 0) {
        lo = {accepted.min_x, accepted.min_y, accepted.min_z};
        hi = {accepted.max_x, accepted.max_y + 8.0f, accepted.max_z};
    } else {
        // The view meets no ground: no shadows. The matrix has to be a real one all the same.
        const f32 x = camera_.target_x();
        const f32 z = camera_.target_z();
        const f32 y = terrain.get_terrain_height(x, z);
        lo = {x - 0.5f, y, z - 0.5f};
        hi = {x + 0.5f, y + 8.0f, z + 0.5f};
    }
    // By the view that is drawn with, with its height above the ground and its shaking.
    const auto& lighting = terrain.lighting();
    const auto shadow_sun = shadow_light_direction(
        {lighting.sun_direction[0], lighting.sun_direction[1],
         lighting.sun_direction[2]}, lighting.present,
        {terrain_sun_[0], terrain_sun_[1], terrain_sun_[2]});
    const auto fit = fit_shadow_projection(
        {lo.x, lo.y, lo.z}, {hi.x, hi.y, hi.z}, shadow_sun,
        {camera_vp[3], camera_vp[7], camera_vp[11]});
    shadow_fit_stats_.zoom = camera_.distance();
    shadow_fit_stats_.world_lo = {lo.x, lo.y, lo.z};
    shadow_fit_stats_.world_hi = {hi.x, hi.y, hi.z};
    shadow_fit_stats_.light_lo = fit.light_lo;
    shadow_fit_stats_.light_hi = fit.light_hi;
    shadow_fit_stats_.accepted_cells = accepted.accepted_cells;
    return fit.matrix;
}

void Renderer::create_terrain_normal_resources() {
    constexpr VkFormat kNormalFormat = TERRAIN_NORMAL_FORMAT;
    const VkExtent2D extent = terrain_normal_extent(window_width_,
                                                     window_height_);
    const u32 w = extent.width;
    const u32 h = extent.height;

    auto create_image = [&](AllocatedImage& image, VkFormat format,
                            VkImageUsageFlags usage,
                            VkImageAspectFlags aspect) {
        VkImageCreateInfo image_ci{};
        image_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image_ci.imageType = VK_IMAGE_TYPE_2D;
        image_ci.format = format;
        image_ci.extent = {w, h, 1};
        image_ci.mipLevels = 1;
        image_ci.arrayLayers = 1;
        image_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        image_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_ci.usage = usage;
        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        alloc_ci.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VK_CHECK(vmaCreateImage(allocator_, &image_ci, &alloc_ci,
                                &image.image, &image.allocation, nullptr));

        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = image.image;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = format;
        view_ci.subresourceRange.aspectMask = aspect;
        view_ci.subresourceRange.levelCount = 1;
        view_ci.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(device_, &view_ci, nullptr, &image.view));
    };

    create_image(terrain_normal_source_image_, kNormalFormat,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    create_image(terrain_normal_final_image_, kNormalFormat,
                 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                     VK_IMAGE_USAGE_SAMPLED_BIT |
                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                 VK_IMAGE_ASPECT_COLOR_BIT);
    create_image(terrain_normal_depth_image_, depth_format_,
                 VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                 VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT);

    // Normals and the slope of the ground in one RGBA8 picture, into which the marks are drawn,
    // too. With a depth of its own, as in the original.
    {
        VkAttachmentDescription color{};
        color.format = kNormalFormat;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentDescription depth{};
        depth.format = depth_format_;
        depth.samples = VK_SAMPLE_COUNT_1_BIT;
        depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depth.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference color_ref{0,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1,
            VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;
        std::array<VkAttachmentDescription, 2> attachments{color, depth};
        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(attachments.size());
        rp_ci.pAttachments = attachments.data();
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();
        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr,
                                    &terrain_normal_render_pass_));
    }

    {
        VkAttachmentDescription color{};
        color.format = kNormalFormat;
        color.samples = VK_SAMPLE_COUNT_1_BIT;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference color_ref{0,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT |
                                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = 1;
        rp_ci.pAttachments = &color;
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();
        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr,
                                    &terrain_normal_basis_render_pass_));
    }

    {
        std::array<VkImageView, 2> views{
            terrain_normal_source_image_.view,
            terrain_normal_depth_image_.view};
        VkFramebufferCreateInfo fb_ci{};
        fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb_ci.renderPass = terrain_normal_render_pass_;
        fb_ci.attachmentCount = static_cast<u32>(views.size());
        fb_ci.pAttachments = views.data();
        fb_ci.width = w;
        fb_ci.height = h;
        fb_ci.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr,
                                     &terrain_normal_framebuffer_));

        fb_ci.renderPass = terrain_normal_basis_render_pass_;
        fb_ci.attachmentCount = 1;
        fb_ci.pAttachments = &terrain_normal_final_image_.view;
        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr,
                                     &terrain_normal_basis_framebuffer_));
    }

    VkDescriptorPoolSize pool_size{
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo pool_ci{};
    pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool_ci.maxSets = 1;
    pool_ci.poolSizeCount = 1;
    pool_ci.pPoolSizes = &pool_size;
    VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr,
                                    &terrain_normal_ds_pool_));
    VkDescriptorSetAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc_info.descriptorPool = terrain_normal_ds_pool_;
    alloc_info.descriptorSetCount = 1;
    alloc_info.pSetLayouts = &texture_ds_layout_;
    VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info,
                                      &terrain_normal_source_ds_));
    update_terrain_normal_descriptors();

    spdlog::info("Terrain normal targets: {}x{} RGBA8 source + final, "
                 "dedicated depth", w, h);
}

void Renderer::update_terrain_normal_descriptors() {
    if (terrain_normal_source_ds_ && terrain_normal_source_image_.view) {
        VkDescriptorImageInfo info{water_point_sampler_,
                                   terrain_normal_source_image_.view,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = terrain_normal_source_ds_;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
    if (terrain_tex_ds_ && terrain_normal_final_image_.view) {
        VkDescriptorImageInfo info{water_point_sampler_,
                                   terrain_normal_final_image_.view,
                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = terrain_tex_ds_;
        write.dstBinding = 25;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
}

void Renderer::destroy_terrain_normal_resources() {
    if (terrain_normal_ds_pool_)
        vkDestroyDescriptorPool(device_, terrain_normal_ds_pool_, nullptr);
    if (terrain_normal_framebuffer_)
        vkDestroyFramebuffer(device_, terrain_normal_framebuffer_, nullptr);
    if (terrain_normal_basis_framebuffer_)
        vkDestroyFramebuffer(device_, terrain_normal_basis_framebuffer_, nullptr);
    if (terrain_normal_render_pass_)
        vkDestroyRenderPass(device_, terrain_normal_render_pass_, nullptr);
    if (terrain_normal_basis_render_pass_)
        vkDestroyRenderPass(device_, terrain_normal_basis_render_pass_, nullptr);
    auto destroy_image = [&](AllocatedImage& image) {
        if (image.view) vkDestroyImageView(device_, image.view, nullptr);
        if (image.image)
            vmaDestroyImage(allocator_, image.image, image.allocation);
        image = {};
    };
    destroy_image(terrain_normal_source_image_);
    destroy_image(terrain_normal_final_image_);
    destroy_image(terrain_normal_depth_image_);
    terrain_normal_ds_pool_ = VK_NULL_HANDLE;
    terrain_normal_source_ds_ = VK_NULL_HANDLE;
    terrain_normal_framebuffer_ = VK_NULL_HANDLE;
    terrain_normal_basis_framebuffer_ = VK_NULL_HANDLE;
    terrain_normal_render_pass_ = VK_NULL_HANDLE;
    terrain_normal_basis_render_pass_ = VK_NULL_HANDLE;
}

void Renderer::create_pipelines() {
    auto tv = compile_glsl(device_, shaders::terrain_vert, "terrain.vert", true);
    auto tf = compile_glsl(device_, shaders::terrain_frag, "terrain.frag", false);
    auto uv = compile_glsl(device_, shaders::unit_vert, "unit.vert", true);
    auto uf = compile_glsl(device_, shaders::unit_frag, "unit.frag", false);
    auto wv = compile_glsl(device_, shaders::water_vert, "water.vert", true);
    auto wf = compile_glsl(device_, shaders::water_frag, "water.frag", false);
    auto wpf = compile_glsl(device_, shaders::plain_water_frag, "plain_water.frag", false);
    auto wmf = compile_glsl(device_, shaders::water_mask_frag,
                            "water_mask.frag", false);
    auto smf = compile_glsl(device_, shaders::shoreline_mask_frag,
                            "shoreline_mask.frag", false);
    auto mv = compile_glsl(device_, shaders::mesh_vert, "mesh.vert", true);
    auto mf = compile_glsl(device_, shaders::mesh_frag, "mesh.frag", false);
    auto dv = compile_glsl(device_, shaders::decal_vert, "decal.vert", true);
    auto df = compile_glsl(device_, shaders::decal_frag, "decal.frag", false);
    auto dwf = compile_glsl(device_, shaders::decal_water_albedo_frag,
                            "decal_water_albedo.frag", false);
    auto dgf = compile_glsl(device_, shaders::decal_glow_frag,
                            "decal_glow.frag", false);
    auto dgmf = compile_glsl(device_, shaders::decal_glow_mask_frag,
                             "decal_glow_mask.frag", false);
    auto tnv = compile_glsl(device_, shaders::terrain_normal_vert,
                            "terrain_normal.vert", true);
    auto tnf = compile_glsl(device_, shaders::terrain_normal_frag,
                             "terrain_normal.frag", false);
    auto tndv = compile_glsl(device_, shaders::terrain_normal_decal_vert,
                            "terrain_normal_decal.vert", true);
    auto tndf = compile_glsl(device_, shaders::terrain_normal_decal_frag,
                            "terrain_normal_decal.frag", false);
    auto tnbv = compile_glsl(device_, shaders::bloom_bright_vert,
                             "terrain_normal_basis.vert", true);
    auto tnbf = compile_glsl(device_, shaders::terrain_normal_basis_frag,
                             "terrain_normal_basis.frag", false);

    // One of them did not compile.
    if (!tv || !tf || !uv || !uf || !wv || !wf || !wpf || !wmf || !smf || !mv || !mf ||
        !dv || !df || !dwf || !dgf || !dgmf || !tnv || !tnf || !tndv ||
        !tndf || !tnbv || !tnbf) {
        spdlog::error("One or more shaders failed to compile");
        auto safe_destroy = [&](VkShaderModule m) {
            if (m) vkDestroyShaderModule(device_, m, nullptr);
        };
        safe_destroy(tv); safe_destroy(tf); safe_destroy(uv);
        safe_destroy(uf); safe_destroy(wv); safe_destroy(wf);
        safe_destroy(wmf); safe_destroy(smf);
        safe_destroy(mv); safe_destroy(mf);
        safe_destroy(dv); safe_destroy(df);
        safe_destroy(dwf); safe_destroy(dgf); safe_destroy(dgmf);
        safe_destroy(tnv); safe_destroy(tnf);
        safe_destroy(tndv); safe_destroy(tndf);
        safe_destroy(tnbv); safe_destroy(tnbf);
        return;
    }

    // -- The normals of the ground, and TCreateBasis --
    {
        terrain_normal_pipeline_ = PipelineBuilder()
            .set_shaders(tnv, tnf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, true)
            .set_cull_mode(VK_CULL_MODE_BACK_BIT,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(TERRAIN_PUSH_SIZE, VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(terrain_tex_ds_layout_)
            .add_descriptor_set_layout(scene_ubo_ds_layout_)
            .add_descriptor_set_layout(terrain_mesh_.set_layout())
            .build(device_, terrain_normal_render_pass_,
                   &terrain_normal_layout_);

        PipelineBuilder normal_decal_builder;
        normal_decal_builder
            .set_shaders(tndv, tndf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS_OR_EQUAL)
            .set_blend(true)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_depth_bias(-1.0f, -1.0f)
            .set_push_constant(sizeof(f32) * 10,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(texture_ds_layout_)
            .add_descriptor_set_layout(texture_ds_layout_)
            .add_descriptor_set_layout(scene_ubo_ds_layout_)
            .add_descriptor_set_layout(terrain_mesh_.set_layout());
        terrain_normal_decal_pipeline_ = normal_decal_builder.build(
            device_, terrain_normal_render_pass_,
            &terrain_normal_decal_layout_);
        // Both techniques do the same but are counted apart, because a map can name either.
        terrain_normal_decal_alpha_pipeline_ = normal_decal_builder.build_variant(
            device_, terrain_normal_render_pass_,
            terrain_normal_decal_layout_);

        terrain_normal_basis_pipeline_ = PipelineBuilder()
            .set_shaders(tnbv, tnbf)
            .set_depth_test(false, false)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_descriptor_set_layout(texture_ds_layout_)
            .build(device_, terrain_normal_basis_render_pass_,
                   &terrain_normal_basis_layout_);
    }

    // -- The ground --
    {
        // Only what belongs to the map; keep it in step with struct TerrainPC below. All else
        // is in the scene's block (set 2).
        terrain_pipeline_ = PipelineBuilder()
            .set_shaders(tv, tf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, true)
            .set_cull_mode(VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(TERRAIN_PUSH_SIZE, VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(terrain_tex_ds_layout_)   // set=0: terrain textures
            .add_descriptor_set_layout(shadow_ds_layout_)           // set=1: shadow
            .add_descriptor_set_layout(scene_ubo_ds_layout_)        // set=2: scene UBO
            .add_descriptor_set_layout(terrain_mesh_.set_layout())  // set=3: heights
            .build(device_, scene_render_pass_, &terrain_layout_);
    }

    {
        std::array<VkVertexInputBindingDescription, 2> bindings{};
        // For each corner
        bindings[0].binding = 0;
        bindings[0].stride = sizeof(f32) * 6; // pos + normal
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindings[1].binding = 1;
        bindings[1].stride = sizeof(CubeInstance);
        bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        std::array<VkVertexInputAttributeDescription, 5> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};                  // position
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(f32) * 3};    // normal
        attrs[2] = {2, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(CubeInstance, x)};   // instancePos
        attrs[3] = {3, 1, VK_FORMAT_R32_SFLOAT,       offsetof(CubeInstance, scale)};// scale
        attrs[4] = {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CubeInstance, r)}; // color

        unit_pipeline_ = PipelineBuilder()
            .set_shaders(uv, uf)
            .set_vertex_input(bindings.data(),
                              static_cast<u32>(bindings.size()),
                              attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(true, true)
            .set_blend(true)
            // The cube only stands in for a mesh and must not glow.
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_BACK_BIT, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            // The view is in the scene's block (set 1).
            .set_descriptor_set_layout(shadow_ds_layout_)   // set=0: shadow
            .add_descriptor_set_layout(scene_ubo_ds_layout_) // set=1: scene UBO
            .build(device_, scene_render_pass_, &unit_layout_);
    }

    // -- Meshes --
    {
        std::array<VkVertexInputBindingDescription, 2> bindings{};
        // For each corner, 84 bytes: place, normal, two pairs of UV, bones, old weights,
        // tangent, binormal.
        bindings[0].binding = 0;
        bindings[0].stride = static_cast<u32>(sizeof(sim::SCMMesh::Vertex));
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindings[1].binding = 1;
        bindings[1].stride = sizeof(MeshInstance);
        bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        // In this order: place (0), normal (1), UV (2), four columns of the matrix (3-6),
        // colour (7), bones (8), binormal (9), tangent (10), ghost (11), the two numbers for
        // UnitFalloff (12), time of birth and parameter (13-14), second UV (15).
        std::array<VkVertexInputAttributeDescription, 16> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};                              // position
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(f32) * 3};                // normal
        attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(f32) * 6};                   // UV
        attrs[3] = {3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + 0};
        attrs[4] = {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 4};
        attrs[5] = {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 8};
        attrs[6] = {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 12};
        attrs[7] = {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, r)};   // color
        attrs[8] = {8, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(sim::SCMMesh::Vertex, bone_indices)};    // bone_indices
        // In the place of the weights: retail goes by the first bone alone.
        attrs[9] = {9, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(sim::SCMMesh::Vertex, bx)};
        attrs[10] = {10, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(sim::SCMMesh::Vertex, tx)};  // tangent
        attrs[11] = {11, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(MeshInstance, ghost)};  // ghost flag, color_lookup
        static_assert(offsetof(MeshInstance, color_lookup) ==
                      offsetof(MeshInstance, ghost) + sizeof(f32));
        attrs[12] = {12, 1, VK_FORMAT_R32G32_SFLOAT, offsetof(MeshInstance, scroll)};
        attrs[13] = {13, 1, VK_FORMAT_R32_SFLOAT, offsetof(MeshInstance, material_birth)};
        attrs[14] = {14, 1, VK_FORMAT_R32_SFLOAT, offsetof(MeshInstance, material_parameter)};
        attrs[15] = {15, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(sim::SCMMesh::Vertex, u2)};

        // A pipeline for each state that a technique asks for, all with one layout. The view is
        // in set 6.
        const auto add_mesh_pipeline =
            [&](const blueprints::TechniquePass& pass,
                std::optional<blueprints::MeshMaterial> family = {}) {
                VkPipeline& slot = family
                    ? family_pipelines_[{mesh_pass_state(pass), *family}]
                    : mesh_pipelines_[mesh_pass_state(pass)];
                if (slot) return;
                PipelineBuilder builder = mesh_pass_pipeline(pass);
                if (family)
                    builder.set_fragment_constant(static_cast<u32>(*family));
                builder.set_shaders(mv, mf)
                    .set_vertex_input(bindings.data(),
                                      static_cast<u32>(bindings.size()),
                                      attrs.data(),
                                      static_cast<u32>(attrs.size()));
                if (mesh_layout_) {
                    slot = builder.build_variant(device_, scene_render_pass_,
                                                 mesh_layout_);
                    return;
                }
                slot = builder
                    // The bones' place, and which kind of surface it is.
                    .set_push_constant(MESH_PUSH_SIZE,
                                       VK_SHADER_STAGE_VERTEX_BIT |
                                           VK_SHADER_STAGE_FRAGMENT_BIT)
                    .set_descriptor_set_layout(texture_ds_layout_) // 0: albedo
                    .add_descriptor_set_layout(bone_ds_layout_)    // 1: bone SSBO
                    .add_descriptor_set_layout(texture_ds_layout_) // 2: specteam
                    .add_descriptor_set_layout(texture_ds_layout_) // 3: normal map
                    .add_descriptor_set_layout(shadow_ds_layout_)  // 4: shadow
                    .add_descriptor_set_layout(texture_ds_layout_) // 5: env cubemap
                    .add_descriptor_set_layout(scene_ubo_ds_layout_) // 6: scene UBO
                    .add_descriptor_set_layout(mesh_auxiliary_ds_layout_) // 7: LUT + SecondaryName
                    .build(device_, scene_render_pass_, &mesh_layout_);
            };
        for (const auto& pass : FALLBACK_PASSES) add_mesh_pipeline(pass);
        for (const bool faf : {false, true})
            for (const auto* row : blueprints::technique_rows(faf))
                for (u32 i = 0; i < row->pass_count; ++i) {
                    add_mesh_pipeline(row->passes[i]);
                    if (std::ranges::find(FAMILIES_WITH_A_PROGRAM, row->material) !=
                        FAMILIES_WITH_A_PROGRAM.end())
                        add_mesh_pipeline(row->passes[i], row->material);
                }
    }

    {
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(f32) * 4; // position(3) + depth(1)
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        std::array<VkVertexInputAttributeDescription, 2> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};                    // position
        attrs[1] = {1, 0, VK_FORMAT_R32_SFLOAT, sizeof(f32) * 3};            // depth

        water_pipeline_ = PipelineBuilder()
            .set_shaders(wv, wf)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(true, false) // test ON, write OFF
            .set_blend(false)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            // Only the map's own numbers. The view is in the scene's block (set 0).
            .set_push_constant(WaterRenderer::PUSH_CONSTANT_SIZE,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(scene_ubo_ds_layout_)  // set=0: scene UBO
            .add_descriptor_set_layout(water_tex_ds_layout_)  // set=1: wave normals
            .build(device_, scene_render_pass_, &water_layout_);

        plain_water_pipeline_ = PipelineBuilder()
            .set_shaders(wv, wpf)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(true, false)
            .set_blend_factors(VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(WaterRenderer::PUSH_CONSTANT_SIZE,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .build_variant(device_, scene_render_pass_, water_layout_);

        water_mask_pipeline_ = PipelineBuilder()
            .set_shaders(wv, wmf)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS)
            .set_blend(false)
            .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(WaterRenderer::PUSH_CONSTANT_SIZE,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .build_variant(device_, scene_render_pass_, water_layout_);

        shoreline_mask_pipeline_ = PipelineBuilder()
            .set_shaders(wv, smf)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS)
            .set_blend(false)
            .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(WaterRenderer::PUSH_CONSTANT_SIZE,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .build_variant(device_, scene_render_pass_, water_layout_);
    }

    {
        decal_pipeline_ = PipelineBuilder()
            .set_shaders(dv, df)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, false) // test ON, write OFF
            .set_depth_compare(VK_COMPARE_OP_LESS_OR_EQUAL)
            .set_blend(true)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_depth_bias(-1.0f, -1.0f)
            .set_push_constant(sizeof(DecalPush),
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(texture_ds_layout_) // set 0: authored albedo
            .add_descriptor_set_layout(texture_ds_layout_) // set 1: engine decal mask
            .add_descriptor_set_layout(texture_ds_layout_) // set 2: DecalSpecTexture
            .add_descriptor_set_layout(terrain_tex_ds_layout_) // set 3: normal/water
            .add_descriptor_set_layout(shadow_ds_layout_)  // set 4: shadow
            .add_descriptor_set_layout(scene_ubo_ds_layout_) // set 5: scene
            .add_descriptor_set_layout(terrain_mesh_.set_layout()) // set 6: heights
            .build(device_, scene_render_pass_, &decal_layout_);

        // Four techniques with programs of their own, over the same corners and sets.
        decal_water_albedo_pipeline_ = PipelineBuilder()
            .set_shaders(dv, dwf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS_OR_EQUAL)
            .set_blend(true)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_depth_bias(-1.0f, -1.0f)
            .build_variant(device_, scene_render_pass_, decal_layout_);
        decal_glow_pipeline_ = PipelineBuilder()
            .set_shaders(dv, dgf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS_OR_EQUAL)
            .set_blend_additive(true)
            .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_depth_bias(-1.0f, -1.0f)
            .build_variant(device_, scene_render_pass_, decal_layout_);
        decal_glow_mask_pipeline_ = PipelineBuilder()
            .set_shaders(dv, dgmf)
            .set_vertex_input(&TerrainMesh::binding(), 1,
                              &TerrainMesh::attribute(), 1)
            .set_depth_test(true, false)
            .set_depth_compare(VK_COMPARE_OP_LESS_OR_EQUAL)
            .set_blend(false)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT |
                                  VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT |
                                  VK_COLOR_COMPONENT_A_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_depth_bias(-1.0f, -1.0f)
            .build_variant(device_, scene_render_pass_, decal_layout_);
    }

    // -- The interface --
    auto uiv = compile_glsl(device_, shaders::ui_vert, "ui.vert", true);
    auto uif = compile_glsl(device_, shaders::ui_frag, "ui.frag", false);
    if (uiv && uif) {
        // Nothing for each corner: the four are made in the shader.
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(UIInstance);
        binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        std::array<VkVertexInputAttributeDescription, 3> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};                   // rect (x,y,w,h)
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 4};     // uvRect
        attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 8};     // color

        ui_pipeline_ = PipelineBuilder()
            .set_shaders(uiv, uif)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(false, false)
            .set_blend(true)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(f32) * 2,
                               VK_SHADER_STAGE_VERTEX_BIT)
            .set_descriptor_set_layout(texture_ds_layout_)
            .build(device_, render_pass_, &ui_layout_);

        // The marks of shots: TAlphaBlendLinearSampleNoDepth and TCommandGlow, over the
        // interface's own quads. One writes the colour and the other the alpha.
        projectile_icon_pipeline_ = PipelineBuilder()
            .set_shaders(uiv, uif)
            .set_vertex_input(&binding, 1, attrs.data(), static_cast<u32>(attrs.size()))
            .set_depth_test(false, false).set_blend(true)
            .set_color_write_mask(VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .build_variant(device_, scene_render_pass_, ui_layout_);
        auto cgf = compile_glsl(device_, shaders::command_glow_frag, "command_glow.frag", false);
        if (cgf) {
            projectile_glow_pipeline_ = PipelineBuilder()
                .set_shaders(uiv, cgf)
                .set_vertex_input(&binding, 1, attrs.data(), static_cast<u32>(attrs.size()))
                .set_depth_test(false, false).set_blend(false)
                .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
                .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .build_variant(device_, scene_render_pass_, ui_layout_);
            vkDestroyShaderModule(device_, cgf, nullptr);
        }

        // Only the fragment program differs from the interface's (primbatcher.fx,
        // StrategicIconPS): grey becomes the team's colour.
        auto sif = compile_glsl(device_, shaders::strategic_icon_frag,
                                "strategic_icon.frag", false);
        if (sif) {
            VkPipelineLayout discard_layout = VK_NULL_HANDLE;
            strategic_icon_pipeline_ = PipelineBuilder()
                .set_shaders(uiv, sif)
                .set_vertex_input(&binding, 1, attrs.data(),
                                  static_cast<u32>(attrs.size()))
                .set_depth_test(false, false)
                .set_blend(true)
                .set_cull_mode(VK_CULL_MODE_NONE,
                               VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_push_constant(sizeof(f32) * 2, VK_SHADER_STAGE_VERTEX_BIT)
                .set_descriptor_set_layout(texture_ds_layout_)
                .build(device_, render_pass_, &discard_layout);
            // The same layout as ui_layout_, which is used to draw. Kept to be destroyed.
            if (discard_layout) strategic_icon_layout_ = discard_layout;
        } else {
            spdlog::error("[StrategicIcon] colour-key fragment shader failed to "
                          "compile — icons would draw as flat plates");
        }
    }

    // The icons of deposits, in the scene and before the glow: first the colour, then the
    // alpha, by which it glows (TResourceIcon).
    auto riv = compile_glsl(device_, shaders::resource_icon_vert,
                            "resource_icon.vert", true);
    auto rif = compile_glsl(device_, shaders::resource_icon_frag,
                            "resource_icon.frag", false);
    auto rigf = compile_glsl(device_, shaders::resource_icon_glow_frag,
                             "resource_icon_glow.frag", false);
    if (riv && rif && rigf) {
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(UIInstance);
        binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        std::array<VkVertexInputAttributeDescription, 3> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 4};
        attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 8};
        constexpr VkColorComponentFlags RGB_WRITE =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT;
        constexpr VkShaderStageFlags RESOURCE_STAGES =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        resource_icon_pipeline_ = PipelineBuilder()
            .set_shaders(riv, rif)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(false, false)
            .set_blend(true)
            .set_color_write_mask(RGB_WRITE)
            .set_cull_mode(VK_CULL_MODE_NONE,
                           VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(f32) * 3, RESOURCE_STAGES)
            .set_descriptor_set_layout(texture_ds_layout_)
            .build(device_, scene_render_pass_, &resource_icon_layout_);
        // The same on top of a map, which is only drawn after the glow.
        if (resource_icon_layout_)
            resource_icon_screen_pipeline_ = PipelineBuilder()
                .set_shaders(riv, rif)
                .set_vertex_input(&binding, 1, attrs.data(),
                                  static_cast<u32>(attrs.size()))
                .set_depth_test(false, false)
                .set_blend(true)
                .set_color_write_mask(RGB_WRITE)
                .set_cull_mode(VK_CULL_MODE_NONE,
                               VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .build_variant(device_, render_pass_, resource_icon_layout_);

        if (resource_icon_pipeline_ && resource_icon_layout_) {
            resource_icon_glow_pipeline_ = PipelineBuilder()
                .set_shaders(riv, rigf)
                .set_vertex_input(&binding, 1, attrs.data(),
                                  static_cast<u32>(attrs.size()))
                .set_depth_test(false, false)
                .set_blend(true)
                .set_alpha_blend_factors(VK_BLEND_FACTOR_SRC_ALPHA,
                                         VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
                .set_color_write_mask(VK_COLOR_COMPONENT_A_BIT)
                .set_cull_mode(VK_CULL_MODE_NONE,
                               VK_FRONT_FACE_COUNTER_CLOCKWISE)
                .set_push_constant(sizeof(f32) * 3, RESOURCE_STAGES)
                .set_descriptor_set_layout(texture_ds_layout_)
                .build_variant(device_, scene_render_pass_,
                               resource_icon_layout_);
        }
    } else {
        spdlog::error("[ResourceIcon] one or more retail marker shaders failed "
                      "to compile");
    }
    if (riv) vkDestroyShaderModule(device_, riv, nullptr);
    if (rif) vkDestroyShaderModule(device_, rif, nullptr);
    if (rigf) vkDestroyShaderModule(device_, rigf, nullptr);

    // Lines on the screen. Where two of them meet each pixel is painted once, by the stencil
    // (Depth_TCommand).
    auto lv = compile_glsl(device_, shaders::line_vert, "line.vert", true);
    auto lf = compile_glsl(device_, shaders::line_frag, "line.frag", false);
    if (lv && lf) {
        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(LineInstance);
        binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        std::array<VkVertexInputAttributeDescription, 3> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0};                // x0,y0,x1,y1
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(f32) * 4};  // thickness,r,g,b
        attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(f32) * 8};        // alpha, u_scale

        line_pipeline_ = PipelineBuilder()
            .set_shaders(lv, lf)
            .set_vertex_input(&binding, 1, attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_depth_test(false, false)
            .set_blend(true)
            .set_stencil_test(VK_COMPARE_OP_NOT_EQUAL,
                              VK_STENCIL_OP_REPLACE, 1)
            .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
            .set_push_constant(sizeof(f32) * 3,  // vw, vh, dash scroll phase
                               VK_SHADER_STAGE_VERTEX_BIT)
            .set_descriptor_set_layout(texture_ds_layout_)   // set=0: line texture
            .build(device_, render_pass_, &line_layout_);
        vkDestroyShaderModule(device_, lv, nullptr);
        vkDestroyShaderModule(device_, lf, nullptr);
    }

    vkDestroyShaderModule(device_, tv, nullptr);
    vkDestroyShaderModule(device_, tf, nullptr);
    vkDestroyShaderModule(device_, uv, nullptr);
    vkDestroyShaderModule(device_, uf, nullptr);
    vkDestroyShaderModule(device_, wv, nullptr);
    vkDestroyShaderModule(device_, wf, nullptr);
    vkDestroyShaderModule(device_, wmf, nullptr);
    vkDestroyShaderModule(device_, smf, nullptr);
    vkDestroyShaderModule(device_, mv, nullptr);
    vkDestroyShaderModule(device_, mf, nullptr);
    vkDestroyShaderModule(device_, dv, nullptr);
    vkDestroyShaderModule(device_, df, nullptr);
    vkDestroyShaderModule(device_, dwf, nullptr);
    vkDestroyShaderModule(device_, dgf, nullptr);
    vkDestroyShaderModule(device_, dgmf, nullptr);
    vkDestroyShaderModule(device_, tnv, nullptr);
    vkDestroyShaderModule(device_, tnf, nullptr);
    vkDestroyShaderModule(device_, tndv, nullptr);
    vkDestroyShaderModule(device_, tndf, nullptr);
    vkDestroyShaderModule(device_, tnbv, nullptr);
    vkDestroyShaderModule(device_, tnbf, nullptr);
    if (uiv) vkDestroyShaderModule(device_, uiv, nullptr);
    if (uif) vkDestroyShaderModule(device_, uif, nullptr);
}

void Renderer::create_shadow_pipelines() {
    // The shadows'.
    auto sv = compile_glsl(device_, shaders::shadow_vert, "shadow.vert", true);
    auto smv = compile_glsl(device_, shaders::shadow_mesh_vert, "shadow_mesh.vert", true);
    auto smf = compile_glsl(device_, shaders::shadow_mesh_frag, "shadow_mesh.frag", false);
    auto suv = compile_glsl(device_, shaders::shadow_unit_vert, "shadow_unit.vert", true);
    auto sf = compile_glsl(device_, shaders::shadow_frag, "shadow.frag", false);
    auto sof = compile_glsl(device_, shaders::shadow_occluder_frag,
                            "shadow_occluder.frag", false);
    auto sbv = compile_glsl(device_, shaders::shadow_blur_vert,
                            "shadow_blur.vert", true);
    auto sbf = compile_glsl(device_, shaders::shadow_blur_frag,
                            "shadow_blur.frag", false);

    if (!sv || !smv || !smf || !suv || !sf || !sof || !sbv || !sbf) {
        spdlog::error("Shadow shader compilation failed");
        auto safe_destroy = [&](VkShaderModule m) {
            if (m) vkDestroyShaderModule(device_, m, nullptr);
        };
        safe_destroy(sv); safe_destroy(smv); safe_destroy(smf);
        safe_destroy(suv); safe_destroy(sf); safe_destroy(sof);
        safe_destroy(sbv); safe_destroy(sbf);
        return;
    }

    // The ground
    shadow_terrain_pipeline_ = shadow_caster_pipeline()
        .set_shaders(sv, sf)
        .set_vertex_input(&TerrainMesh::binding(), 1, &TerrainMesh::attribute(), 1)
        .set_push_constant(sizeof(f32) * 16, VK_SHADER_STAGE_VERTEX_BIT)
        .set_descriptor_set_layout(terrain_mesh_.set_layout())
        .build(device_, shadow_render_pass_, &shadow_terrain_layout_);

    // Meshes
    {
        std::array<VkVertexInputBindingDescription, 2> bindings{};
        bindings[0].binding = 0;
        bindings[0].stride = static_cast<u32>(sizeof(sim::SCMMesh::Vertex));
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindings[1].binding = 1;
        bindings[1].stride = sizeof(MeshInstance);
        bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        std::array<VkVertexInputAttributeDescription, 11> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(f32) * 3};
        attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT, sizeof(f32) * 6};
        attrs[3] = {3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + 0};
        attrs[4] = {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 4};
        attrs[5] = {5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 8};
        attrs[6] = {6, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(MeshInstance, model) + sizeof(f32) * 12};
        attrs[7] = {8, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(sim::SCMMesh::Vertex, bone_indices)};
        attrs[8] = {9, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(sim::SCMMesh::Vertex, bx)};
        attrs[9] = {10, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(sim::SCMMesh::Vertex, tx)};
        attrs[10] = {14, 1, VK_FORMAT_R32_SFLOAT, offsetof(MeshInstance, material_parameter)};

        // The light's matrix, bones, kind of surface, time, and whether the texture has holes.
        PipelineBuilder caster = shadow_caster_pipeline();
        caster
            .set_vertex_input(bindings.data(),
                              static_cast<u32>(bindings.size()),
                              attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_push_constant(sizeof(f32) * 16 + sizeof(u32) * 5,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            .set_descriptor_set_layout(bone_ds_layout_)   // set=0: bone SSBO
            .add_descriptor_set_layout(texture_ds_layout_); // set=1: alpha cutout
        shadow_mesh_pipeline_ = caster.set_shaders(smv, smf)
            .build(device_, shadow_render_pass_, &shadow_mesh_layout_);
        // A program that may discard keeps the GPU from dropping what lies behind. Most casters
        // have no holes.
        if (shadow_mesh_layout_)
            shadow_solid_mesh_pipeline_ = caster.set_shaders(smv, sof)
                .build_variant(device_, shadow_render_pass_, shadow_mesh_layout_);
    }

    // Cubes
    {
        std::array<VkVertexInputBindingDescription, 2> bindings{};
        bindings[0].binding = 0;
        bindings[0].stride = sizeof(f32) * 6;
        bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        bindings[1].binding = 1;
        bindings[1].stride = sizeof(CubeInstance);
        bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

        std::array<VkVertexInputAttributeDescription, 5> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
        attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(f32) * 3};
        attrs[2] = {2, 1, VK_FORMAT_R32G32B32_SFLOAT, offsetof(CubeInstance, x)};
        attrs[3] = {3, 1, VK_FORMAT_R32_SFLOAT,       offsetof(CubeInstance, scale)};
        attrs[4] = {4, 1, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CubeInstance, r)};

        shadow_unit_pipeline_ = shadow_caster_pipeline()
            .set_shaders(suv, sof)
            .set_vertex_input(bindings.data(),
                              static_cast<u32>(bindings.size()),
                              attrs.data(),
                              static_cast<u32>(attrs.size()))
            .set_push_constant(sizeof(f32) * 16, VK_SHADER_STAGE_VERTEX_BIT)
            .build(device_, shadow_render_pass_, &shadow_unit_layout_);
    }

    // The mask is blurred in two passes, across by points and down between them, by the
    // samplers of the two sets.
    shadow_blur_pipeline_ = PipelineBuilder()
        .set_shaders(sbv, sbf)
        .set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_push_constant(sizeof(u32), VK_SHADER_STAGE_FRAGMENT_BIT)
        .set_descriptor_set_layout(shadow_blur_ds_layout_)
        .build(device_, shadow_blur_render_pass_, &shadow_blur_layout_);

    vkDestroyShaderModule(device_, sv, nullptr);
    vkDestroyShaderModule(device_, smv, nullptr);
    vkDestroyShaderModule(device_, smf, nullptr);
    vkDestroyShaderModule(device_, suv, nullptr);
    vkDestroyShaderModule(device_, sf, nullptr);
    vkDestroyShaderModule(device_, sof, nullptr);
    vkDestroyShaderModule(device_, sbv, nullptr);
    vkDestroyShaderModule(device_, sbf, nullptr);

    spdlog::info("Shadow pipelines created (terrain + mesh + unit + mask blur)");
}

void Renderer::create_bloom_resources() {
    u32 w = window_width_;
    u32 h = window_height_;
    u32 half_w = std::max(w / 2, 1u);
    u32 half_h = std::max(h / 2, 1u);

    // A picture for colours, with its view.
    auto create_color_image = [&](AllocatedImage& img, u32 iw, u32 ih,
                                VkImageUsageFlags usage) {
        VkImageCreateInfo img_ci{};
        img_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        img_ci.imageType = VK_IMAGE_TYPE_2D;
        img_ci.format = kSceneColorFormat;
        img_ci.extent = {iw, ih, 1};
        img_ci.mipLevels = 1;
        img_ci.arrayLayers = 1;
        img_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        img_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        img_ci.usage = usage;

        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        VK_CHECK(vmaCreateImage(allocator_, &img_ci, &alloc_ci,
                       &img.image, &img.allocation, nullptr));

        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = img.image;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = kSceneColorFormat;
        view_ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(device_, &view_ci, nullptr, &img.view));
    };

    // The same format as in the scene's pass.
    create_color_image(scene_color_image_, w, h,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    create_color_image(water_refraction_image_, w, h,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT);
    create_color_image(water_reflection_image_, half_w, half_h,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT);
    create_color_image(bloom_bright_image_, half_w, half_h,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT);
    create_color_image(bloom_blur_h_image_, half_w, half_h,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT);
    create_color_image(bloom_blur_v_image_, half_w, half_h,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_SAMPLED_BIT);

    const bool sampled = samples_ != VK_SAMPLE_COUNT_1_BIT;
    if (sampled &&
        (!scene_sampled_.make(device_, allocator_, {w, h}, kSceneColorFormat, depth_format_,
                              samples_, true) ||
         !water_reflection_sampled_.make(device_, allocator_, {half_w, half_h}, kSceneColorFormat,
                                         depth_format_, samples_, false)))
        spdlog::error("No pictures with {} samples a pixel", static_cast<u32>(samples_));

    // A pass with several samples ends by writing their mean into a third picture.
    const VkAttachmentReference mean_ref{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const auto add_samples = [&](std::vector<VkAttachmentDescription>& attachments,
                                 VkSubpassDescription& subpass) {
        if (!sampled) return;
        VkAttachmentDescription mean = attachments[0];
        mean.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        mean.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].samples = attachments[1].samples = samples_;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments.push_back(mean);
        subpass.pResolveAttachments = &mean_ref;
    };
    // Nobody goes on with its samples.
    const auto forget_samples = [](std::vector<VkAttachmentDescription>& attachments) {
        attachments[0].storeOp = attachments[1].storeOp = attachments[1].stencilStoreOp =
            VK_ATTACHMENT_STORE_OP_DONT_CARE;
    };

    // The same formats, so that the same pipelines fit. Half the size.
    {
        VkImageCreateInfo image_ci{};
        image_ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image_ci.imageType = VK_IMAGE_TYPE_2D;
        image_ci.format = depth_format_;
        image_ci.extent = {half_w, half_h, 1};
        image_ci.mipLevels = 1;
        image_ci.arrayLayers = 1;
        image_ci.samples = VK_SAMPLE_COUNT_1_BIT;
        image_ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        image_ci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        VmaAllocationCreateInfo alloc_ci{};
        alloc_ci.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        VK_CHECK(vmaCreateImage(allocator_, &image_ci, &alloc_ci,
                                &water_reflection_depth_image_.image,
                                &water_reflection_depth_image_.allocation,
                                nullptr));
        VkImageViewCreateInfo view_ci{};
        view_ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_ci.image = water_reflection_depth_image_.image;
        view_ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_ci.format = depth_format_;
        view_ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT |
                                              VK_IMAGE_ASPECT_STENCIL_BIT;
        view_ci.subresourceRange.levelCount = 1;
        view_ci.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(device_, &view_ci, nullptr,
                                   &water_reflection_depth_image_.view));
    }

    {
        VkAttachmentDescription color_att{};
        color_att.format = kSceneColorFormat;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        color_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentDescription depth_att{};
        depth_att.format = depth_format_;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        // The pass ends before the water, because what is behind the surface is copied then,
        // and it goes on with this depth.
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        // For the fog, which comes later, so it is kept as well.
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;

        std::vector<VkAttachmentDescription> attachments = {color_att, depth_att};
        add_samples(attachments, subpass);

        std::array<VkSubpassDependency, 2> deps{};
        // All before has to be written.
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        // And this before anybody reads it.
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(attachments.size());
        rp_ci.pAttachments = attachments.data();
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();

        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr, &scene_render_pass_));
        set_pass_samples(scene_render_pass_, samples_);
        if (sampled) {
            forget_samples(attachments);
            VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr, &scene_once_render_pass_));
            set_pass_samples(scene_once_render_pass_, samples_);
        }
    }

    // The same pass once more, which goes on with what is there: for the water and all after
    // it.
    {
        VkAttachmentDescription color_att{};
        color_att.format = kSceneColorFormat;
        color_att.samples = VK_SAMPLE_COUNT_1_BIT;
        color_att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        color_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color_att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentDescription depth_att{};
        depth_att.format = depth_format_;
        depth_att.samples = VK_SAMPLE_COUNT_1_BIT;
        depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        depth_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        depth_att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        depth_att.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depth_att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;
        std::vector<VkAttachmentDescription> attachments = {color_att, depth_att};
        add_samples(attachments, subpass);
        if (sampled) forget_samples(attachments);
        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        // The same dependencies as in the first pass, or the pipelines would not fit both. The
        // barrier after the copy does the rest.
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                               VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = static_cast<u32>(attachments.size());
        rp_ci.pAttachments = attachments.data();
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(deps.size());
        rp_ci.pDependencies = deps.data();
        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr,
                                    &scene_resume_render_pass_));
    }

    {
        std::vector<VkImageView> views = {scene_color_image_.view, depth_image_.view};
        if (sampled)
            views = {scene_sampled_.color.view, scene_sampled_.depth.view, scene_color_image_.view};
        VkFramebufferCreateInfo fb_ci{};
        fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb_ci.renderPass = scene_render_pass_;
        fb_ci.attachmentCount = static_cast<u32>(views.size());
        fb_ci.pAttachments = views.data();
        fb_ci.width = w;
        fb_ci.height = h;
        fb_ci.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr, &scene_framebuffer_));
    }

    {
        std::vector<VkImageView> views = {
            water_reflection_image_.view, water_reflection_depth_image_.view};
        if (sampled)
            views = {water_reflection_sampled_.color.view, water_reflection_sampled_.depth.view,
                     water_reflection_image_.view};
        VkFramebufferCreateInfo fb_ci{};
        fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb_ci.renderPass = whole_scene_pass();
        fb_ci.attachmentCount = static_cast<u32>(views.size());
        fb_ci.pAttachments = views.data();
        fb_ci.width = half_w;
        fb_ci.height = half_h;
        fb_ci.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr,
                                     &water_reflection_framebuffer_));
    }

    // For the glow: one colour, no depth.
    {
        VkAttachmentDescription att{};
        att.format = kSceneColorFormat;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkAttachmentReference color_ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color_ref;

        std::array<VkSubpassDependency, 2> bloom_deps{};
        // What was drawn before has to be there.
        bloom_deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        bloom_deps[0].dstSubpass = 0;
        bloom_deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        bloom_deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        bloom_deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bloom_deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        // And this before anybody reads it.
        bloom_deps[1].srcSubpass = 0;
        bloom_deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        bloom_deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        bloom_deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        bloom_deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bloom_deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rp_ci{};
        rp_ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rp_ci.attachmentCount = 1;
        rp_ci.pAttachments = &att;
        rp_ci.subpassCount = 1;
        rp_ci.pSubpasses = &subpass;
        rp_ci.dependencyCount = static_cast<u32>(bloom_deps.size());
        rp_ci.pDependencies = bloom_deps.data();
        VK_CHECK(vkCreateRenderPass(device_, &rp_ci, nullptr, &bloom_render_pass_));
    }

    // Half the size.
    auto create_fb = [&](VkFramebuffer& fb, VkImageView view, u32 fw, u32 fh, VkRenderPass rp) {
        VkFramebufferCreateInfo fb_ci{};
        fb_ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb_ci.renderPass = rp;
        fb_ci.attachmentCount = 1;
        fb_ci.pAttachments = &view;
        fb_ci.width = fw;
        fb_ci.height = fh;
        fb_ci.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb_ci, nullptr, &fb));
    };

    create_fb(bloom_bright_fb_, bloom_bright_image_.view, half_w, half_h, bloom_render_pass_);
    create_fb(bloom_blur_h_fb_, bloom_blur_h_image_.view, half_w, half_h, bloom_render_pass_);
    create_fb(bloom_blur_v_fb_, bloom_blur_v_image_.view, half_w, half_h, bloom_render_pass_);

    // The sets
    {
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = 4;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr, &bloom_ds_pool_));

        VkDescriptorSetLayout layouts[4] = {texture_ds_layout_, texture_ds_layout_,
                                             texture_ds_layout_, texture_ds_layout_};
        VkDescriptorSetAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc.descriptorPool = bloom_ds_pool_;
        alloc.descriptorSetCount = 4;
        alloc.pSetLayouts = layouts;
        VkDescriptorSet sets[4];
        VK_CHECK(vkAllocateDescriptorSets(device_, &alloc, sets));
        scene_ds_ = sets[0];
        bloom_bright_ds_ = sets[1];
        bloom_blur_h_ds_ = sets[2];
        bloom_blur_v_ds_ = sets[3];

        auto write_ds = [&](VkDescriptorSet ds, VkImageView view) {
            VkDescriptorImageInfo img_info{};
            // Ends at the edge and has one level only. The ordinary sampler would repeat the
            // picture and blur one side into the other.
            img_info.sampler = water_clamp_sampler_;
            img_info.imageView = view;
            img_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = ds;
            write.dstBinding = 0;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.pImageInfo = &img_info;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        };

        write_ds(scene_ds_, scene_color_image_.view);
        write_ds(bloom_bright_ds_, bloom_bright_image_.view);
        write_ds(bloom_blur_h_ds_, bloom_blur_h_image_.view);
        write_ds(bloom_blur_v_ds_, bloom_blur_v_image_.view);
    }

    water_refraction_initialized_ = false;
    update_water_target_descriptors();
    spdlog::info("Bloom/water RT resources created ({}x{}, reflection {}x{})",
                 w, h, half_w, half_h);
}

void Renderer::update_water_target_descriptors() {
    if (!water_tex_ds_ || !water_mask_tex_ds_ ||
        !water_refraction_image_.view || !water_reflection_image_.view)
        return;
    VkDescriptorSet sets[2] = {water_tex_ds_, water_mask_tex_ds_};
    VkImageView views[2] = {water_refraction_image_.view,
                            water_reflection_image_.view};
    std::array<VkDescriptorImageInfo, 4> infos{};
    std::array<VkWriteDescriptorSet, 4> writes{};
    u32 out = 0;
    for (VkDescriptorSet set : sets) {
        for (u32 i = 0; i < 2; ++i) {
            infos[out].sampler = water_clamp_sampler_;
            infos[out].imageView = views[i];
            infos[out].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[out].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[out].dstSet = set;
            writes[out].dstBinding = 6 + i;
            writes[out].descriptorCount = 1;
            writes[out].descriptorType =
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[out].pImageInfo = &infos[out];
            ++out;
        }
    }
    vkUpdateDescriptorSets(device_, out, writes.data(), 0, nullptr);
}

void Renderer::destroy_bloom_resources() {
    // With all of its sets.
    if (bloom_ds_pool_) {
        vkDestroyDescriptorPool(device_, bloom_ds_pool_, nullptr);
        bloom_ds_pool_ = VK_NULL_HANDLE;
    }

    if (bloom_bright_pipeline_) vkDestroyPipeline(device_, bloom_bright_pipeline_, nullptr);
    if (bloom_bright_layout_) vkDestroyPipelineLayout(device_, bloom_bright_layout_, nullptr);
    if (bloom_blur_pipeline_) vkDestroyPipeline(device_, bloom_blur_pipeline_, nullptr);
    if (bloom_blur_layout_) vkDestroyPipelineLayout(device_, bloom_blur_layout_, nullptr);
    if (bloom_composite_pipeline_) vkDestroyPipeline(device_, bloom_composite_pipeline_, nullptr);
    if (bloom_composite_layout_) vkDestroyPipelineLayout(device_, bloom_composite_layout_, nullptr);

    if (bloom_bright_fb_) vkDestroyFramebuffer(device_, bloom_bright_fb_, nullptr);
    if (bloom_blur_h_fb_) vkDestroyFramebuffer(device_, bloom_blur_h_fb_, nullptr);
    if (bloom_blur_v_fb_) vkDestroyFramebuffer(device_, bloom_blur_v_fb_, nullptr);
    if (scene_framebuffer_) vkDestroyFramebuffer(device_, scene_framebuffer_, nullptr);
    if (water_reflection_framebuffer_)
        vkDestroyFramebuffer(device_, water_reflection_framebuffer_, nullptr);

    if (bloom_render_pass_) vkDestroyRenderPass(device_, bloom_render_pass_, nullptr);
    for (const VkRenderPass pass : {scene_render_pass_, scene_once_render_pass_}) {
        // The next pass may get the same handle.
        set_pass_samples(pass, VK_SAMPLE_COUNT_1_BIT);
        if (pass) vkDestroyRenderPass(device_, pass, nullptr);
    }
    if (scene_resume_render_pass_)
        vkDestroyRenderPass(device_, scene_resume_render_pass_, nullptr);
    scene_sampled_.free(device_, allocator_);
    water_reflection_sampled_.free(device_, allocator_);

    auto destroy_img = [&](AllocatedImage& img) {
        if (img.view) vkDestroyImageView(device_, img.view, nullptr);
        if (img.image) vmaDestroyImage(allocator_, img.image, img.allocation);
        img = {};
    };
    destroy_img(scene_color_image_);
    destroy_img(water_refraction_image_);
    destroy_img(water_reflection_image_);
    destroy_img(water_reflection_depth_image_);
    destroy_img(bloom_bright_image_);
    destroy_img(bloom_blur_h_image_);
    destroy_img(bloom_blur_v_image_);

    bloom_bright_pipeline_ = VK_NULL_HANDLE;
    bloom_bright_layout_ = VK_NULL_HANDLE;
    bloom_blur_pipeline_ = VK_NULL_HANDLE;
    bloom_blur_layout_ = VK_NULL_HANDLE;
    bloom_composite_pipeline_ = VK_NULL_HANDLE;
    bloom_composite_layout_ = VK_NULL_HANDLE;
    bloom_bright_fb_ = VK_NULL_HANDLE;
    bloom_blur_h_fb_ = VK_NULL_HANDLE;
    bloom_blur_v_fb_ = VK_NULL_HANDLE;
    scene_framebuffer_ = VK_NULL_HANDLE;
    water_reflection_framebuffer_ = VK_NULL_HANDLE;
    bloom_render_pass_ = VK_NULL_HANDLE;
    scene_render_pass_ = VK_NULL_HANDLE;
    scene_resume_render_pass_ = VK_NULL_HANDLE;
    scene_once_render_pass_ = VK_NULL_HANDLE;
    water_refraction_initialized_ = false;
}

void Renderer::create_bloom_pipelines() {
    auto bright_v = compile_glsl(device_, shaders::bloom_bright_vert, "bloom_bright.vert", true);
    auto bright_f = compile_glsl(device_, shaders::bloom_bright_frag, "bloom_bright.frag", false);
    auto blur_f = compile_glsl(device_, shaders::bloom_blur_frag, "bloom_blur.frag", false);
    auto comp_f = compile_glsl(device_, shaders::bloom_composite_frag, "bloom_composite.frag", false);

    if (!bright_v || !bright_f || !blur_f || !comp_f) {
        spdlog::error("One or more bloom shaders failed to compile");
        auto safe_destroy = [&](VkShaderModule m) {
            if (m) vkDestroyShaderModule(device_, m, nullptr);
        };
        safe_destroy(bright_v); safe_destroy(bright_f);
        safe_destroy(blur_f); safe_destroy(comp_f);
        return;
    }

    // Without culling: Vulkan's Y goes down, so the triangle is the other way round.

    // What glows
    bloom_bright_pipeline_ = PipelineBuilder()
        .set_shaders(bright_v, bright_f)
        .set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_push_constant(8, VK_SHADER_STAGE_FRAGMENT_BIT)
        .set_descriptor_set_layout(texture_ds_layout_)
        .build(device_, bloom_render_pass_, &bloom_bright_layout_);

    // In one direction, for both
    bloom_blur_pipeline_ = PipelineBuilder()
        .set_shaders(bright_v, blur_f)
        .set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_push_constant(12, VK_SHADER_STAGE_FRAGMENT_BIT)
        .set_descriptor_set_layout(texture_ds_layout_)
        .build(device_, bloom_render_pass_, &bloom_blur_layout_);

    // Both together, for the screen
    bloom_composite_pipeline_ = PipelineBuilder()
        .set_shaders(bright_v, comp_f)
        .set_depth_test(false, false)
        .set_cull_mode(VK_CULL_MODE_NONE, VK_FRONT_FACE_COUNTER_CLOCKWISE)
        .set_push_constant(4, VK_SHADER_STAGE_FRAGMENT_BIT)
        .set_descriptor_set_layout(texture_ds_layout_)    // set 0: scene
        .add_descriptor_set_layout(texture_ds_layout_)     // set 1: bloom
        .build(device_, render_pass_, &bloom_composite_layout_);

    vkDestroyShaderModule(device_, bright_v, nullptr);
    vkDestroyShaderModule(device_, bright_f, nullptr);
    vkDestroyShaderModule(device_, blur_f, nullptr);
    vkDestroyShaderModule(device_, comp_f, nullptr);

    spdlog::info("Bloom pipelines created — bright={} blur={} composite={}",
                 (void*)bloom_bright_pipeline_, (void*)bloom_blur_pipeline_,
                 (void*)bloom_composite_pipeline_);
}

void Renderer::clear_scene() {
    selection_renderer_.forget_blueprints();
    for (auto& brackets : cartographic_selection_) brackets.forget_blueprints();
    vkDeviceWaitIdle(device_);

    picture_ = nullptr;
    picture_maker_.forget();
    render_transforms_.clear();

    // The match is gone after this, and its ground with it.
    camera_.set_terrain(nullptr);
    // The next map can lie at the same address: without this the shadow fit would go on with
    // this one's heights, in a buffer of this one's size.
    shadow_heightfield_source_ = nullptr;

    terrain_mesh_.clear(allocator_);
    unit_renderer_.destroy(device_, allocator_);
    water_renderer_.destroy(device_, allocator_);
    command_renderer_.give_back();

    if (bone_ds_pool_) {
        vkDestroyDescriptorPool(device_, bone_ds_pool_, nullptr);
        bone_ds_pool_ = VK_NULL_HANDLE;
        for (auto& ds : bone_ds_) ds = VK_NULL_HANDLE;
    }
    for (const VkDescriptorSet set : {terrain_tex_ds_, water_tex_ds_, water_mask_tex_ds_})
        texture_cache_.forget(set);
    if (terrain_tex_ds_pool_) {
        vkDestroyDescriptorPool(device_, terrain_tex_ds_pool_, nullptr);
        terrain_tex_ds_pool_ = VK_NULL_HANDLE;
        terrain_tex_ds_ = VK_NULL_HANDLE;
    }
    if (water_tex_ds_pool_) {
        vkDestroyDescriptorPool(device_, water_tex_ds_pool_, nullptr);
        water_tex_ds_pool_ = VK_NULL_HANDLE;
        water_tex_ds_ = VK_NULL_HANDLE;
    }
    // Textures of this map and this match have names that the next one uses as well.
    strategic_icon_renderer_.release_atlas();
    cartographic_renderer_.forget_map();
    sky_renderer_.clear_map(allocator_);
    texture_cache_.release_scene_textures();

    stored_decals_.clear();
    stored_normal_decals_.clear();
    decal_mask_ds_ = VK_NULL_HANDLE;
    // The match's own marks. The sets of their textures stay, because they go by the path and
    // the cache stays as well.
    runtime_decals_.clear();
    runtime_normal_decals_.clear();
    runtime_decal_signature_ = 0;
    runtime_decal_inputs_ = {};
    runtime_decal_id_watermark_ = 0;
    decal_sight_.clear();
    runtime_decal_census_ = {};
    terrain_revision_ = 0;
    terrain_revision_events_ = 0;
    terrain_refresh_count_ = 0;
    terrain_refresh_vertices_ = 0;
    particle_system_.clear();
    shared_emitter_blueprints().clear();

    terrain_map_width_ = 0;
    terrain_map_height_ = 0;
    terrain_min_height_ = 0;
    std::fill(std::begin(terrain_strata_scales_),
              std::end(terrain_strata_scales_), 0.0f);
    std::fill(std::begin(terrain_strata_normal_scales_),
              std::end(terrain_strata_normal_scales_), 0.0f);
}

void Renderer::take_picture(const sim::SimState& sim) {
    const picture::Picture& picture = look_at(sim);
    if (places_taken_) return;
    PROFILE_ZONE("Render::poses");
    render_transforms_.take(picture);
    places_taken_ = true;
}

const picture::Picture& Renderer::look_at(const sim::SimState& sim) {
    const picture::Picture::Match match{&sim, sim::SimState::sim_generation()};
    const bool nothing_new = picture_ && picture_->match == match && picture_->tick == sim.tick_count() &&
                             picture_->viewer == player_army_ && picture_inputs_ == sim.inputs_taken();
    if (picture_in_every_frame_ || !nothing_new) {
        picture_ = picture_maker_.make(sim, player_army_);
        picture_inputs_ = sim.inputs_taken();
        places_taken_ = false;
    }
    return *picture_;
}

void Renderer::build_scene(const sim::SimState& sim,
                           vfs::VirtualFileSystem* vfs, lua_State* L,
                           blueprints::BlueprintStore* store) {
    auto* terrain = sim.terrain();
    if (!terrain) {
        spdlog::warn("No terrain loaded — skipping scene build");
        return;
    }

    follow_texture_detail(); // before the files are read

    terrain_mesh_.build(terrain->heightmap(), device_, allocator_, cmd_pool_,
                        graphics_queue_);
    // To see later whether a building has levelled the ground.
    terrain_revision_ = terrain->heightmap().revision();
    // Everything up to here was made while the map was loaded.
    runtime_decal_id_watermark_ = 0;
    for (const auto& fx : sim.effect_registry().all())
        if (fx && fx->id() > runtime_decal_id_watermark_)
            runtime_decal_id_watermark_ = fx->id();
    terrain_revision_events_ = 0;
    terrain_refresh_count_ = 0;
    terrain_refresh_vertices_ = 0;

    // Also for a map without textures, because the frame around the map needs it.
    terrain_map_width_ = static_cast<f32>(terrain->map_width());
    terrain_map_height_ = static_cast<f32>(terrain->map_height());
    terrain_min_height_ = std::numeric_limits<f32>::max();
    terrain_max_height_ = std::numeric_limits<f32>::lowest();
    const auto& world_hm = terrain->heightmap();
    for (u32 z = 0; z < world_hm.grid_height(); ++z) {
        for (u32 x = 0; x < world_hm.grid_width(); ++x) {
            const f32 h = world_hm.get_height_at_grid(x, z);
            terrain_min_height_ = std::min(terrain_min_height_, h);
            terrain_max_height_ = std::max(terrain_max_height_, h);
        }
    }

    unit_renderer_.build(device_, allocator_, cmd_pool_, graphics_queue_);

    // The meshes that will be needed.
    if (vfs && store) {
        // By itself, because the textures may be there from the menu already, and without it
        // there would only be cubes.
        if (!mesh_cache_initialized_) {
            mesh_cache_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                             vfs, store);
            mesh_cache_initialized_ = true;
        }
        if (!caches_initialized_) {
            texture_cache_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                                texture_ds_layout_, texture_sampler_, vfs,
                                mesh_auxiliary_ds_layout_, water_clamp_sampler_);
            font_cache_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                             texture_ds_layout_, water_clamp_sampler_, vfs);
            caches_initialized_ = true;
        }
        unit_renderer_.preload_meshes(look_at(sim), mesh_cache_, texture_cache_, L);
    }

    // The bones
    if (unit_renderer_.bone_ssbo_buffer(0) && bone_ds_layout_) {
        VkDescriptorPoolSize pool_size{};
        pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        pool_size.descriptorCount = FRAMES_IN_FLIGHT;

        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = FRAMES_IN_FLIGHT;
        pool_ci.poolSizeCount = 1;
        pool_ci.pPoolSizes = &pool_size;
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr, &bone_ds_pool_));

        for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
            VkDescriptorSetAllocateInfo alloc_info{};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = bone_ds_pool_;
            alloc_info.descriptorSetCount = 1;
            alloc_info.pSetLayouts = &bone_ds_layout_;
            VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info, &bone_ds_[i]));

            VkDescriptorBufferInfo buf_info{};
            buf_info.buffer = unit_renderer_.bone_ssbo_buffer(i);
            buf_info.offset = 0;
            buf_info.range = VK_WHOLE_SIZE;

            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = bone_ds_[i];
            write.dstBinding = 0;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.descriptorCount = 1;
            write.pBufferInfo = &buf_info;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }
    }

    // What meshes reflect until the map says otherwise, also when it has no strata: black, with
    // the env term off (shadowFill.a = 0). A mesh is not drawn without it (set 5).
    env_cube_ds_ = texture_cache_.cube_fallback_descriptor();
    env_cube_ds_by_name_.clear();
    env_cube_enabled_ = false;

    // The textures of the ground
    if (terrain_tex_ds_layout_ && !terrain->strata().empty() &&
        texture_cache_.fallback_view()) {
        // The map's light, or that of an ordinary map if it has none.
        {
            const auto& L = terrain->lighting();
            std::fill(std::begin(terrain_specular_color_),
                      std::end(terrain_specular_color_), 0.0f);
            if (L.present) {
                f32 sun[3] = {L.sun_direction[0], L.sun_direction[1], L.sun_direction[2]};
                // OSC_SUN_DIRECTION=x,y,z turns the light: two pictures of the same ground in
                // opposite light show its normals (terrain_normal_capture).
                if (const char* turned = std::getenv("OSC_SUN_DIRECTION"))
                    std::sscanf(turned, "%f,%f,%f", &sun[0], &sun[1], &sun[2]);
                f32 len2 = sun[0] * sun[0] + sun[1] * sun[1] + sun[2] * sun[2];
                if (len2 > 0.01f) {
                    f32 inv = 1.0f / std::sqrt(len2);
                    terrain_sun_[0] = sun[0] * inv;
                    terrain_sun_[1] = sun[1] * inv;
                    terrain_sun_[2] = sun[2] * inv;
                }
                if (L.lighting_multiplier > 0.0f)
                    terrain_sun_[3] = L.lighting_multiplier;
                std::memcpy(terrain_sun_color_, L.sun_color, sizeof(f32) * 3);
                std::memcpy(terrain_sun_ambience_, L.sun_ambience,
                            sizeof(f32) * 3);
                std::memcpy(terrain_shadow_fill_, L.shadow_fill_color,
                            sizeof(f32) * 3);
                std::memcpy(terrain_specular_color_, L.specular_color,
                            sizeof(terrain_specular_color_));
                std::memcpy(terrain_fog_color_, L.fog_color, sizeof(f32) * 3);
                terrain_fog_start_ = L.fog_start;
                terrain_fog_end_ = L.fog_end;
                // For tests: this colour is what lies beside the map.
                spdlog::info("[capture] scene-clear-color=0,0,0");
                spdlog::info(
                    "Terrain lighting: mult={:.2f} sunDir=({:.2f},{:.2f},{:.2f}) "
                    "sunColor=({:.2f},{:.2f},{:.2f}) fill=({:.2f},{:.2f},{:.2f}) "
                    "fogEnd={:.0f}",
                    terrain_sun_[3], terrain_sun_[0], terrain_sun_[1],
                    terrain_sun_[2], terrain_sun_color_[0],
                    terrain_sun_color_[1], terrain_sun_color_[2],
                    terrain_shadow_fill_[0], terrain_shadow_fill_[1],
                    terrain_shadow_fill_[2], L.fog_end);
            }
            terrain_sun_color_[3] = 0.0f; // unused
        }
        auto& strata = terrain->strata();
        // Strata 0 to 8 are mixed by the masks. The tenth lies over them by its own alpha.
        for (size_t i = 0; i < 10 && i < strata.size(); i++) {
            terrain_strata_scales_[i] = strata[i].albedo_scale;
            // The normals have a scale of their own. The tenth stratum has none.
            if (i < 9) {
                terrain_strata_normal_scales_[i] = strata[i].normal_scale;
            }
            spdlog::info("Terrain stratum {}: albedo='{}' normal='{}' "
                         "albedoScale={:.1f} normalScale={:.1f}",
                         i, strata[i].albedo_path, strata[i].normal_path,
                         strata[i].albedo_scale, strata[i].normal_scale);
        }
        terrain_upper_defined_ =
            strata.size() > 9 && !strata[9].albedo_path.empty();
        const auto choice = terrain_technique(terrain->terrain_shader());
        terrain_technique_ = choice.technique;
        if (!choice.known)
            spdlog::warn("Terrain shader '{}' is not implemented; drawing the "
                         "map with {}", terrain->terrain_shader(),
                         choice.technique == TerrainTechnique::TTerrainXP
                             ? "TTerrainXP" : "TTerrain");

        // 21 pictures: two masks, nine colours, nine normals, the upper colour.
        std::array<VkImageView, 21> views{};

        // The masks are in the map's file.
        VkImageView white_view = texture_cache_.fallback_view();
        VkImageView zero_view = texture_cache_.zero_fallback_view();
        // A flat normal is (128,128,255) here, and not as with meshes, which use two other
        // channels.
        static constexpr u8 kFlatNormal[4] = {128, 128, 255, 255};
        auto* rgb_flat_normal = texture_cache_.upload_rgba(
            "__terrain_flat_normal__",
            kFlatNormal, 1, 1);
        VkImageView normal_fb_view = rgb_flat_normal
            ? rgb_flat_normal->image.view
            : texture_cache_.normal_fallback_view();

        auto* blend0 = terrain->blend_dds_0().empty() ? nullptr
            : texture_cache_.get_raw("__terrain_blend0", terrain->blend_dds_0(),
                                     TextureLife::Scene);
        auto* blend1 = terrain->blend_dds_1().empty() ? nullptr
            : texture_cache_.get_raw("__terrain_blend1", terrain->blend_dds_1(),
                                     TextureLife::Scene);

        views[0] = blend0 ? blend0->image.view : zero_view;  // black = no blending
        views[1] = blend1 ? blend1->image.view : zero_view;

        spdlog::info("Terrain blend maps: blend0={} ({}B), blend1={} ({}B), map={}x{}",
                     blend0 ? "OK" : "NONE", terrain->blend_dds_0().size(),
                     blend1 ? "OK" : "NONE", terrain->blend_dds_1().size(),
                     terrain->map_width(), terrain->map_height());

        // One that is empty is black, so that it adds nothing. It waits for these, because the
        // set is only written once.
        for (size_t i = 0; i < 9; i++) {
            if (i < strata.size() && !strata[i].albedo_path.empty()) {
                auto* tex = texture_cache_.get_blocking(strata[i].albedo_path);
                views[2 + i] = tex ? tex->image.view : white_view;
            } else {
                views[2 + i] = zero_view; // black = no color contribution
            }
        }

        for (size_t i = 0; i < 9; i++) {
            if (i < strata.size() && !strata[i].normal_path.empty()) {
                auto* tex = texture_cache_.get_blocking(strata[i].normal_path);
                views[11 + i] = tex ? tex->image.view : normal_fb_view;
            } else {
                views[11 + i] = normal_fb_view;
            }
        }

        if (terrain_upper_defined_) {
            auto* tex = texture_cache_.get_blocking(strata[9].albedo_path);
            views[20] = tex ? tex->image.view : zero_view;
            if (!tex) terrain_upper_defined_ = false;
        } else {
            views[20] = zero_view;
        }

        // The colours of the shore by the depth of the water (terrain.fx, ApplyWaterColor).
        VkImageView ramp_view = zero_view;
        {
            const auto& wp = terrain->water_props();
            terrain_water_surface_ = terrain->has_water()
                ? terrain->water_elevation() : 0.0f;
            terrain_water_abyss_ = wp.present
                ? wp.abyss_elevation : 0.0f;
            terrain_water_ramp_ = false;
            if (terrain->has_water() && wp.present && !wp.ramp_path.empty()) {
                auto* tex = texture_cache_.get_blocking(wp.ramp_path);
                if (tex) {
                    ramp_view = tex->image.view;
                    terrain_water_ramp_ = true;
                    spdlog::info("Water ramp: loaded '{}' for shoreline blend",
                                 wp.ramp_path);
                }
            }
        }

        // What units reflect: the map's own sky, or the engine's.
        {
            for (const auto& [name, path] : terrain->env_cubemaps()) {
                if (path.empty()) continue;
                if (const GPUTexture* named = texture_cache_.get_cube(path)) {
                    env_cube_ds_by_name_[name] = named->descriptor_set;
                    spdlog::info("Env cubemap: '{}' -> '{}'", name, path);
                }
            }
            std::string cube_path = terrain->default_env_cubemap();
            const GPUTexture* cube = nullptr;
            if (!cube_path.empty())
                cube = texture_cache_.get_cube(cube_path);
            if (!cube) {
                cube = texture_cache_.get_cube(
                    "/textures/environment/defaultenvcube.dds");
            }
            if (cube) {
                env_cube_ds_ = cube->descriptor_set;
                env_cube_enabled_ = true;
                spdlog::info("Env cubemap: '{}' -> unit reflections enabled",
                             cube_path.empty() ? "<engine default>"
                                               : cube_path);
            } else {
                spdlog::info("Env cubemap: none available — "
                             "unit reflections disabled");
            }
        }

        // Pictures and samplers apart.
        const std::array<VkDescriptorPoolSize, 2> pool_sizes{{
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 26},
            {VK_DESCRIPTOR_TYPE_SAMPLER, 3}}};
        VkDescriptorPoolCreateInfo pool_ci{};
        pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pool_ci.maxSets = 1;
        pool_ci.poolSizeCount = static_cast<u32>(pool_sizes.size());
        pool_ci.pPoolSizes = pool_sizes.data();
        VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr,
                                &terrain_tex_ds_pool_));

        VkDescriptorSetAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        alloc_info.descriptorPool = terrain_tex_ds_pool_;
        alloc_info.descriptorSetCount = 1;
        alloc_info.pSetLayouts = &terrain_tex_ds_layout_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info, &terrain_tex_ds_));

        // Strata repeat, the shore and the table end at their edge, and the normals of the
        // screen are read by points.
        const auto samplers = terrain_sampler_infos(texture_sampler_,
            water_clamp_sampler_, water_point_sampler_);
        std::array<VkWriteDescriptorSet, 3> sampler_writes{};
        for (u32 i = 0; i < sampler_writes.size(); ++i) {
            auto& write = sampler_writes[i];
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = terrain_tex_ds_;
            write.dstBinding = 26 + i;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            write.pImageInfo = &samplers[i];
        }
        vkUpdateDescriptorSets(device_, static_cast<u32>(sampler_writes.size()),
                               sampler_writes.data(), 0, nullptr);

        // 0 to 19 are bindings 0 to 19, and the last one is 22. The others follow below.
        std::array<VkDescriptorImageInfo, 21> img_infos{};
        std::array<VkWriteDescriptorSet, 21> writes{};
        for (u32 i = 0; i < 21; i++) {
            img_infos[i].sampler = texture_sampler_;
            img_infos[i].imageView = views[i];
            img_infos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = terrain_tex_ds_;
            writes[i].dstBinding = (i < 20) ? i : 22;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType =
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[i].pImageInfo = &img_infos[i];
        }
        vkUpdateDescriptorSets(device_, 21, writes.data(), 0, nullptr);
        for (const auto& write : writes) texture_cache_.remember(write);

        // The shore, binding 23. It ends at its edge in both directions.
        {
            VkDescriptorImageInfo info{};
            info.sampler = water_clamp_sampler_;
            info.imageView = ramp_view;
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = terrain_tex_ds_;
            write.dstBinding = 23;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &info;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
            texture_cache_.remember(write);
        }

        // The water's table, binding 24. The real one is only made below, and on a dry map this
        // stays.
        {
            VkDescriptorImageInfo info{};
            info.sampler = water_clamp_sampler_;
            info.imageView = zero_view;
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = terrain_tex_ds_;
            write.dstBinding = 24;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &info;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        // The normals of the screen, binding 25. Here as well, because after a change of the
        // map the set is new and the picture is not.
        update_terrain_normal_descriptors();

        spdlog::info("Terrain textures: {} strata loaded, blend0={}, blend1={}",
                     strata.size(),
                     blend0 ? "OK" : "fallback",
                     blend1 ? "OK" : "fallback");
    }

    if (terrain->has_water()) {
        water_renderer_.build(*terrain, device_, allocator_, cmd_pool_,
                              graphics_queue_);

        // The depth of the water comes from its table and not from the heights, because our
        // mesh of the ground is coarser and would show.
        if (terrain_tex_ds_ && water_renderer_.utility_view()) {
            VkDescriptorImageInfo info{};
            info.sampler = water_clamp_sampler_;
            info.imageView = water_renderer_.utility_view();
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet write{};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = terrain_tex_ds_;
            write.dstBinding = 24;
            write.descriptorCount = 1;
            write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            write.pImageInfo = &info;
            vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        }

        // Two sets with the same table, one for reading between its texels and one by points
        // (TWaterLayAlphaMask).
        {
            const std::string* wave_paths = water_renderer_.wave_texture_paths();
            std::array<VkImageView, 9> views{};
            for (u32 i = 0; i < 4; i++) {
                const GPUTexture* tex = nullptr;
                if (!wave_paths[i].empty())
                    tex = texture_cache_.get_blocking(wave_paths[i]);
                if (!tex)
                    tex = texture_cache_.get_blocking(
                        "/textures/engine/waves.dds");
                views[i] = tex ? tex->image.view
                               : texture_cache_.normal_fallback_view();
            }
            views[4] = water_renderer_.utility_view()
                           ? water_renderer_.utility_view()
                           : texture_cache_.fallback_view();
            views[5] = water_renderer_.fresnel_view()
                           ? water_renderer_.fresnel_view()
                           : texture_cache_.fallback_view();
            views[6] = water_refraction_image_.view;
            views[7] = water_reflection_image_.view;
            const GPUTexture* sky = nullptr;
            if (!water_renderer_.cubemap_path().empty())
                sky = texture_cache_.get_cube(water_renderer_.cubemap_path());
            if (!sky)
                sky = texture_cache_.get_cube(
                    "/textures/engine/waterCubemap.dds");
            views[8] = sky ? sky->image.view
                           : texture_cache_.cube_fallback_view();

            texture_cache_.forget(water_tex_ds_);
            texture_cache_.forget(water_mask_tex_ds_);
            if (water_tex_ds_pool_)
                vkDestroyDescriptorPool(device_, water_tex_ds_pool_, nullptr);
            water_tex_ds_pool_ = VK_NULL_HANDLE;
            water_tex_ds_ = VK_NULL_HANDLE;
            water_mask_tex_ds_ = VK_NULL_HANDLE;

            VkDescriptorPoolSize pool_size{};
            pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            pool_size.descriptorCount = 18;
            VkDescriptorPoolCreateInfo pool_ci{};
            pool_ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pool_ci.maxSets = 2;
            pool_ci.poolSizeCount = 1;
            pool_ci.pPoolSizes = &pool_size;
            VK_CHECK(vkCreateDescriptorPool(device_, &pool_ci, nullptr,
                                            &water_tex_ds_pool_));

            VkDescriptorSetAllocateInfo alloc_info{};
            alloc_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            alloc_info.descriptorPool = water_tex_ds_pool_;
            VkDescriptorSetLayout layouts[2] = {water_tex_ds_layout_,
                                                water_tex_ds_layout_};
            VkDescriptorSet sets[2]{};
            alloc_info.descriptorSetCount = 2;
            alloc_info.pSetLayouts = layouts;
            VK_CHECK(vkAllocateDescriptorSets(device_, &alloc_info, sets));
            water_tex_ds_ = sets[0];
            water_mask_tex_ds_ = sets[1];

            std::array<VkDescriptorImageInfo, 18> infos{};
            std::array<VkWriteDescriptorSet, 18> writes{};
            for (u32 set_index = 0; set_index < 2; ++set_index) {
                for (u32 binding = 0; binding < 9; ++binding) {
                    const u32 i = set_index * 9 + binding;
                    VkSampler sampler = (binding < 4 || binding == 8)
                                            ? texture_sampler_
                                            : water_clamp_sampler_;
                    if (set_index == 1 && binding == 4)
                        sampler = water_point_sampler_;
                    infos[i].sampler = sampler;
                    infos[i].imageView = views[binding];
                    infos[i].imageLayout =
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = sets[set_index];
                    writes[i].dstBinding = binding;
                    writes[i].descriptorCount = 1;
                    writes[i].descriptorType =
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                    writes[i].pImageInfo = &infos[i];
                }
            }
            vkUpdateDescriptorSets(device_, static_cast<u32>(writes.size()),
                                   writes.data(), 0, nullptr);
            for (const auto& write : writes) texture_cache_.remember(write);
            spdlog::info(
                "Water high fidelity: 9 inputs bound (4 normals, utility, "
                "Fresnel, refraction RT, reflection RT, sky cube '{}')",
                water_renderer_.cubemap_path().empty()
                    ? "/textures/engine/waterCubemap.dds"
                    : water_renderer_.cubemap_path());
        }
    }

    // The map's own marks. Those for the normals go into the normals of the ground.
    if ((!terrain->decals().empty() || !terrain->normal_decals().empty()) &&
        decal_pipeline_ && terrain_normal_decal_pipeline_) {
        std::array<u32, 9> pass_counts{};
        std::vector<const map::DecalInfo*> rendered_decals;
        std::vector<map::DecalInfo> normal_decals;
        normal_decals.reserve(terrain->normal_decals().size());
        for (const auto& source : terrain->normal_decals()) {
            map::DecalInfo d{};
            d.decal_id = source.decal_id;
            d.decal_type = source.decal_type;
            d.texture_path = source.texture_path;
            d.texture2_path = source.texture2_path;
            d.position_x = source.position_x;
            d.position_y = source.position_y;
            d.position_z = source.position_z;
            d.scale_x = source.scale_x;
            d.scale_y = 1.0f;
            d.scale_z = source.scale_z;
            d.rotation_y = source.rotation_y;
            d.cut_off_lod = source.cut_off_lod;
            d.near_cut_off_lod = source.near_cut_off_lod;
            d.remove_tick = source.remove_tick;
            normal_decals.push_back(std::move(d));
        }
        pass_counts[static_cast<u32>(map::StaticDecalPass::TerrainNormals)] =
            static_cast<u32>(normal_decals.size());
        for (const auto& d : terrain->decals()) {
            const auto pass = map::static_decal_pass(d.decal_type);
            const u32 pass_index = static_cast<u32>(pass);
            if (pass_index < pass_counts.size()) ++pass_counts[pass_index];
            if (pass == map::StaticDecalPass::TerrainAlbedo ||
                pass == map::StaticDecalPass::WaterAlbedo ||
                pass == map::StaticDecalPass::Glow ||
                pass == map::StaticDecalPass::GlowMask)
                rendered_decals.push_back(&d);
            else if (pass == map::StaticDecalPass::TerrainNormalsAlpha)
                normal_decals.push_back(d);
        }
        std::sort(rendered_decals.begin(), rendered_decals.end(),
                  [](const map::DecalInfo* a, const map::DecalInfo* b) {
                      auto rank = [](u32 type) {
                          switch (type) {
                          case 8: return 0;
                          case 1: return 1;
                          case 4: return 2;
                          case 6: return 3;
                          default: return 4;
                          }
                      };
                      if (rank(a->decal_type) != rank(b->decal_type))
                          return rank(a->decal_type) < rank(b->decal_type);
                      if (a->texture_path != b->texture_path)
                          return a->texture_path < b->texture_path;
                      return a->texture2_path < b->texture2_path;
                  });

        std::unordered_map<std::string, VkDescriptorSet> texture_sets;
        std::unordered_map<std::string, VkDescriptorSet> normal_texture_sets;
        std::unordered_map<std::string, VkDescriptorSet> specular_sets;
        stored_decals_.reserve(rendered_decals.size());
        stored_normal_decals_.reserve(normal_decals.size());
        u32 normal_resolved = 0;
        u32 normal_missing = 0;
        u32 spec_records = 0;
        u32 spec_resolved = 0;
        u32 spec_missing = 0;
        u32 near_fade_records = 0;
        u32 scheduled_removal_records = 0;
        auto count_lifecycle = [&](const auto& d) {
            if (d.near_cut_off_lod > 0.0f) ++near_fade_records;
            if (d.remove_tick != ~u32{0}) ++scheduled_removal_records;
        };
        for (const auto& d : terrain->decals()) count_lifecycle(d);
        for (const auto& d : terrain->normal_decals()) count_lifecycle(d);
        for (const auto* source : rendered_decals) {
            const auto& d = *source;
            const auto place = map::decal_place(terrain->heightmap(), d);
            if (place.empty()) continue;

            StoredDecal sd;
            sd.texture_path = d.texture_path;
            sd.texture2_path = d.texture2_path;
            sd.decal_type = d.decal_type;
            sd.place = place;
            sd.position_x = d.position_x;
            sd.position_y = d.position_y;
            sd.position_z = d.position_z;
            sd.cut_off_lod = d.cut_off_lod;
            sd.near_cut_off_lod = d.near_cut_off_lod;

            stored_decals_.push_back(std::move(sd));
        }

        std::sort(normal_decals.begin(), normal_decals.end(),
                  [](const map::DecalInfo& a, const map::DecalInfo& b) {
                      if (a.decal_type != b.decal_type)
                          return a.decal_type < b.decal_type;
                      if (a.texture_path != b.texture_path)
                          return a.texture_path < b.texture_path;
                      return a.decal_id < b.decal_id;
                  });
        for (const auto& d : normal_decals) {
            const auto place = map::decal_place(terrain->heightmap(), d);
            if (place.empty()) continue;

            StoredNormalDecal sd;
            sd.decal_type = d.decal_type;
            sd.place = place;
            sd.position_x = d.position_x;
            sd.position_y = d.position_y;
            sd.position_z = d.position_z;
            sd.rotation_y = d.rotation_y;
            sd.cut_off_lod = d.cut_off_lod;
            sd.near_cut_off_lod = d.near_cut_off_lod;

            auto found = normal_texture_sets.find(d.texture_path);
            if (found == normal_texture_sets.end()) {
                const auto* tex = texture_cache_.get_blocking(d.texture_path);
                const VkDescriptorSet ds =
                    texture_cache_.descriptor_with_sampler(
                        tex, water_clamp_sampler_);
                if (!ds)
                    spdlog::warn(
                        "Normal decals: authored texture missing '{}'; "
                        "record will not be submitted",
                        d.texture_path);
                found = normal_texture_sets.emplace(d.texture_path, ds).first;
            }
            sd.texture_ds = found->second;
            if (sd.texture_ds) ++normal_resolved;
            else ++normal_missing;
            stored_normal_decals_.push_back(std::move(sd));
        }

        // They end at their edge (terrain.fx), unlike the other textures.
        for (auto& sd : stored_decals_) {
            auto found = texture_sets.find(sd.texture_path);
            if (found == texture_sets.end()) {
                const auto* tex = texture_cache_.get_blocking(sd.texture_path);
                const VkDescriptorSet ds =
                    texture_cache_.descriptor_with_sampler(tex,
                                                           water_clamp_sampler_);
                found = texture_sets.emplace(sd.texture_path, ds).first;
            }
            sd.texture_ds = found->second;

            if (sd.texture2_path.empty()) {
                sd.texture2_ds = texture_cache_.specteam_fallback_descriptor();
            } else {
                ++spec_records;
                auto spec = specular_sets.find(sd.texture2_path);
                if (spec == specular_sets.end()) {
                    const auto* tex =
                        texture_cache_.get_blocking(sd.texture2_path);
                    const VkDescriptorSet ds =
                        texture_cache_.descriptor_with_sampler(
                            tex, water_clamp_sampler_);
                    if (!ds)
                        spdlog::warn(
                            "Decals: authored spec texture missing '{}'; "
                            "using zero-specular fallback",
                            sd.texture2_path);
                    spec = specular_sets.emplace(sd.texture2_path, ds).first;
                }
                sd.texture2_ds = spec->second;
                if (sd.texture2_ds) ++spec_resolved;
                else {
                    ++spec_missing;
                    sd.texture2_ds =
                        texture_cache_.specteam_fallback_descriptor();
                }
            }
        }
        const auto* mask = texture_cache_.get_blocking(
            "/textures/engine/decalMask.dds");
        decal_mask_ds_ =
            texture_cache_.descriptor_with_sampler(mask, water_clamp_sampler_);

        spdlog::info(
            "Decals: type1={} type2={} type4={} type6={} type7={} type8={} "
            "rendered={} normalRendered={} albedoTextures={} "
            "normalTextures={} normalRecords={}/{} normalMissing={} "
            "specTextures={} specRecords={}/{} missing={} nearFade={} "
            "scheduledRemoval={}",
            pass_counts[static_cast<u32>(map::StaticDecalPass::TerrainAlbedo)],
            pass_counts[static_cast<u32>(map::StaticDecalPass::TerrainNormals)],
            pass_counts[static_cast<u32>(map::StaticDecalPass::WaterAlbedo)],
            pass_counts[static_cast<u32>(map::StaticDecalPass::Glow)],
            pass_counts[static_cast<u32>(
                map::StaticDecalPass::TerrainNormalsAlpha)],
            pass_counts[static_cast<u32>(map::StaticDecalPass::GlowMask)],
            stored_decals_.size(), stored_normal_decals_.size(),
            texture_sets.size(),
            normal_texture_sets.size(), normal_resolved,
            stored_normal_decals_.size(), normal_missing,
            specular_sets.size(), spec_resolved, spec_records, spec_missing,
            near_fade_records, scheduled_removal_records);
        if (!decal_mask_ds_)
            spdlog::error("Decals: retail engine mask did not resolve; "
                          "static passes disabled rather than smearing "
                          "the projection outside its footprint");
    }

    // From the game's pictures, or simple shapes without them.
    if (sim.terrain())
        cartographic_renderer_.set_map(*sim.terrain(), texture_cache_);
    if (const auto* ground = sim.terrain())
        sky_renderer_.set_map(ground->sky(), static_cast<f32>(ground->map_width()),
                              static_cast<f32>(ground->map_height()), allocator_, cmd_pool_, graphics_queue_,
                              texture_cache_, icon_point_sampler_);
    if (store) {
        strategic_icon_renderer_.build_atlas(texture_cache_, *store, L, vfs,
                                             icon_point_sampler_);
        command_renderer_.reset_scene();
        overlay_renderer_.build_life_bar_catalog(*store, L);
        overlay_renderer_.build_projectile_marker_catalog(*store, L);
        overlay_renderer_.load_projectile_marker_textures(texture_cache_);
    } else {
        spdlog::warn("[StrategicIcon] no BlueprintStore — no unit has an "
                     "icon");
    }

    camera_.set_viewport(static_cast<f32>(window_width_), static_cast<f32>(window_height_));
    camera_.init(static_cast<f32>(terrain->map_width()),
                 static_cast<f32>(terrain->map_height()));
    // From here on it goes above the ground (Camera::set_terrain).
    camera_.set_terrain(terrain);

    // Some black pictures, until everything is on the graphics card.
    black_present_frames_ = 3;

    spdlog::info("Scene built");
}

VkDescriptorSet Renderer::runtime_decal_texture(const std::string& name,
                                                bool is_splat) {
    const std::string path =
        map::resolve_runtime_decal_texture(name, is_splat);
    if (path.empty()) return VK_NULL_HANDLE;
    auto found = runtime_decal_texture_sets_.find(path);
    if (found != runtime_decal_texture_sets_.end()) return found->second;
    const auto* tex = texture_cache_.get_blocking(path);
    // They end at their edge, as the map's own do; the mask cuts them out.
    const VkDescriptorSet ds =
        texture_cache_.descriptor_with_sampler(tex, water_clamp_sampler_);
    if (!ds)
        spdlog::warn("Runtime decals: texture '{}' did not resolve; the "
                     "record will not be submitted", path);
    runtime_decal_texture_sets_.emplace(path, ds);
    return ds;
}

void Renderer::update_runtime_decals(const sim::SimState& sim) {
    const auto* terrain = sim.terrain();
    if (!terrain) return;

    // Only when it has changed which there are, which of them the player has found, or the
    // ground under them. Between two ticks none of this can happen.
    const auto& effects = sim.effect_registry().all();
    const DecalInputs inputs{&sim, sim.tick_count(), effects.empty() ? 0 : effects.back()->id(),
                             player_army_, fog_enabled_};
    const bool looked = inputs == runtime_decal_inputs_;
    runtime_decal_inputs_ = inputs;
    if (!looked) decal_sight_.update(sim);
    const auto player_sees = [&](const sim::IEffect& fx) {
        return !fog_enabled_ || decal_sight_.shown(fx.id(), player_army_);
    };
    u64 signature = 1;
    u32 records = 0, unseen = 0;
    if (looked) {
        signature = runtime_decal_signature_;
        records = runtime_decal_census_.records;
        unseen = runtime_decal_census_.unseen;
    } else {
        for (const auto& fx : effects) {
            if (!fx || fx->destroyed()) continue;
            const auto type = fx->type();
            if (type != sim::EffectType::DECAL && type != sim::EffectType::SPLAT)
                continue;
            ++records;
            if (!player_sees(*fx)) { ++unseen; continue; }
            signature = signature * 1000003ull + fx->id();
        }
    }

    const bool rebuild = signature != runtime_decal_signature_;
    if (rebuild) {
        const auto rebuild_started = std::chrono::steady_clock::now();
        runtime_decal_signature_ = signature;
        const u32 rebuilds = runtime_decal_census_.rebuilds + 1;
        runtime_decal_census_ = {};
        runtime_decal_census_.rebuilds = rebuilds;
        runtime_decals_.clear();
        runtime_normal_decals_.clear();

        for (const auto& fx : effects) {
            if (!fx || fx->destroyed()) continue;
            const auto type = fx->type();
            const bool is_splat = type == sim::EffectType::SPLAT;
            if (type != sim::EffectType::DECAL && !is_splat) continue;
            if (!player_sees(*fx)) continue;

            // A splat is always of the first kind. A decal has its kind from the script.
            const u32 decal_type =
                is_splat ? static_cast<u32>(map::StaticDecalType::Albedo)
                         : map::static_decal_type_from_name(
                               fx->ramp_texture());
            const auto pass = map::static_decal_pass(decal_type);
            // These go to the terrain normal target, with the map's own; they have their own
            // three numbers in the census.
            const bool normals =
                pass == map::StaticDecalPass::TerrainNormals ||
                pass == map::StaticDecalPass::TerrainNormalsAlpha;
            if (normals) {
                ++runtime_decal_census_.normal_only;
            } else if (pass != map::StaticDecalPass::TerrainAlbedo &&
                       pass != map::StaticDecalPass::WaterAlbedo &&
                       pass != map::StaticDecalPass::Glow &&
                       pass != map::StaticDecalPass::GlowMask) {
                ++runtime_decal_census_.undrawable;
                continue;
            } else {
                ++runtime_decal_census_.drawable;
            }

            // The script gives the middle, and the corner is needed.
            const f32 rotation =
                static_cast<f32>(fx->get_param("ROTATION"));
            const f32 width = static_cast<f32>(fx->get_param("WIDTH"));
            const f32 length = static_cast<f32>(fx->get_param("HEIGHT"));

            map::DecalInfo info = map::runtime_decal_footprint(
                fx->offset_x(), fx->offset_y(), fx->offset_z(), rotation,
                width, length);
            info.decal_id = fx->id();
            info.decal_type = decal_type;
            info.cut_off_lod =
                static_cast<f32>(fx->get_param("LOD_CUTOFF"));
            if (!(info.cut_off_lod > 0.0f)) info.cut_off_lod = 1000.0f;

            const auto place = map::decal_place(terrain->heightmap(), info);
            if (place.empty()) {
                if (!normals) ++runtime_decal_census_.no_geometry;
                continue;
            }

            RuntimeDecal rd;
            rd.effect_id = fx->id();
            rd.decal_type = decal_type;
            rd.texture_ds =
                runtime_decal_texture(fx->blueprint_path(), is_splat);
            if (!rd.texture_ds) {
                if (!normals) ++runtime_decal_census_.texture_missing;
                continue;
            }
            rd.post_scene = fx->id() > runtime_decal_id_watermark_;
            if (normals) {
                rd.rotation_y = rotation;
                ++runtime_decal_census_.normal_stored;
            } else {
                const VkDescriptorSet spec =
                    runtime_decal_texture(fx->glow_texture(), is_splat);
                rd.texture2_ds =
                    spec ? spec : texture_cache_.specteam_fallback_descriptor();
                ++runtime_decal_census_.stored;
                if (rd.post_scene) ++runtime_decal_census_.post_scene;
            }
            rd.position_x = fx->offset_x();
            rd.position_y = fx->offset_y();
            rd.position_z = fx->offset_z();
            rd.cut_off_lod = info.cut_off_lod;
            rd.place = place;
            // Only those of the running match, because a battle leaves very many.
            if (rd.post_scene)
              spdlog::debug("runtime decal id={} type={} tex='{}' spec='{}' "
                            "centre=({:.2f},{:.2f},{:.2f}) size={:.2f}x{:.2f} "
                            "rot={:.3f} lod={:.1f}",
                            fx->id(), decal_type, fx->blueprint_path(),
                            fx->glow_texture(), fx->offset_x(), fx->offset_y(),
                            fx->offset_z(), width, length, rotation,
                            info.cut_off_lod);
            (normals ? runtime_normal_decals_ : runtime_decals_).push_back(rd);
        }

        runtime_decal_census_.rebuild_us = static_cast<u32>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - rebuild_started).count());
    }

    // Every frame: one more decal the player has not found is no rebuild.
    runtime_decal_census_.records = records;
    runtime_decal_census_.unseen = unseen;
}

void Renderer::collect_custom_world_render(
    lua_State* L, ui::UIControlRegistry& registry, f64 delta) {
    overlay_renderer_.clear_map_paint_primitives();
    custom_world_render_active_ = false;
    if (!L) return;

    const int base = lua_gettop(L);
    for (const auto& control : registry.all()) {
        auto* view = dynamic_cast<ui::WorldView*>(control.get());
        if (!view || view->destroyed() || view->hidden() ||
            view->is_minimap() || !view->custom_render_enabled() ||
            view->lua_table_ref() < 0)
            continue;

        lua_rawgeti(L, LUA_REGISTRYINDEX, view->lua_table_ref());
        if (!lua_istable(L, -1)) {
            lua_settop(L, base);
            continue;
        }
        lua_pushstring(L, "OnRenderWorld");
        lua_gettable(L, -2); // inherited class handler, not only raw instance
        if (!lua_isfunction(L, -1)) {
            lua_settop(L, base);
            continue;
        }
        lua_pushvalue(L, -2); // self
        lua_pushnumber(L, static_cast<lua_Number>(delta));
        custom_world_render_active_ = true;
        ui::call_lua(L, 2, 0, "OnRenderWorld", "WorldView custom render");
        custom_world_render_active_ = false;
        lua_settop(L, base);
    }
    lua_settop(L, base);
}

void Renderer::draw_ui_world_meshes(ui::UIControlRegistry& registry, lua_State* L,
                                    f32 tick) {
    const auto lod_plane = camera_.lod_plane();
    const auto draw = [&](ui::WorldMesh& wm) {
        if (wm.hidden) return;
        const f32 away = lod_metric(lod_plane, wm.position[0], wm.position[1], wm.position[2]);
        if (away > wm.lod_cutoff) return;
        f32 size = wm.uniform_scale;
        const GPUMesh* mesh = !wm.mesh_name.empty()
            ? mesh_cache_.get_parts(wm.mesh_name, wm.texture_name, wm.shader_name)
            : wm.blueprint_id.empty() ? nullptr
            : wm.shader_name.empty() ? mesh_cache_.get(wm.blueprint_id, L)
            : mesh_cache_.get_dressed(wm.blueprint_id, wm.texture_name, wm.shader_name, L, size);
        if (!mesh) return;
        if (wm.born < 0) wm.born = tick;
        size *= mesh->uniform_scale;
        MeshInstance instance{};
        instance.r = instance.g = instance.b = 1.0f;
        instance.material_birth = wm.born;
        set_instance_state(instance, *mesh, wm.fraction_complete, wm.fraction_health);
        if (mesh->material == blueprints::MeshMaterial::CommandFeedback) {
            const auto look = blueprints::command_mark_look(mesh->passes.front(), mesh->parameter, away, tick - wm.born, wm.lifetime);
            size *= look.size;
            instance.a = look.opacity;
        }
        const f32 x = wm.orientation[0], y = wm.orientation[1], z = wm.orientation[2],
                  w = wm.orientation[3];
        const f32 turn[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + w * z), 2 * (x * z - w * y),
                             2 * (x * y - w * z), 1 - 2 * (x * x + z * z), 2 * (y * z + w * x),
                             2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)};
        for (size_t axis = 0; axis < 3; ++axis) {
            for (size_t i = 0; i < 3; ++i)
                instance.model[axis * 4 + i] = turn[axis * 3 + i] * size * wm.scale[axis];
            instance.model[12 + axis] = wm.position[axis];
        }
        instance.model[15] = 1.0f;
        unit_renderer_.inject_world_mesh(mesh, instance, &texture_cache_);
    };
    for (const auto& control : registry.all())
        if (control && !control->destroyed() && control->world_mesh()) draw(*control->world_mesh());
    for (auto& mark : registry.command_marks()) draw(mark.mesh);
}

const map::VisibilityGrid* Renderer::fog(const sim::SimState& sim) const {
    return map::fog_of(fog_enabled_ ? sim.visibility_grid() : nullptr, player_army_);
}

void Renderer::render(sim::SimState& sim, lua_State* L,
                      ui::UIControlRegistry* ui_registry,
                      const std::set<u32>* selected_ids,
                      f32 sim_blend_fraction) {
    PROFILE_ZONE("Render::frame");
    last_ghost_at_.reset();
    PresentationSwitches presentation = PresentationSwitches::current();
    if (L) {
        lua_pushstring(L, "__osc_preferences");
        lua_rawget(L, LUA_REGISTRYINDEX);
        if (const auto* prefs = static_cast<const core::Preferences*>(lua_touserdata(L, -1)))
            presentation.attached_unit_bars =
                prefs->get_option("show_attached_unit_lifebars", true);
        lua_pop(L, 1);
    }
    strategic_icon_renderer_.set_unit_icons_enabled(
        presentation.draws_ui() && presentation.nis_render_icons);

    strategic_icon_renderer_.set_always_icons(presentation.always_icons);
    strategic_icon_renderer_.set_team_colors(TeamColors::current(L));

    // With ren_Oblivion there is no world and no glow, but the interface is there.
    if (!presentation.draws_world()) {
        render_ui_only_with_switch(L, ui_registry, presentation.draws_ui(), true);
        return;
    }
    if (counts_draws_ != FrameMeter::on()) follow_meter();
    FrameMeter::lap(FrameMeter::Part::Interface);
    u32 fi = frame_index_;
    reflection_draws_ = 0;  // counted anew in each frame
    shoreline_draw_vertices_ = 0;
    submitted_decal_counts_.fill(0);
    runtime_decal_census_.submitted = 0;
    runtime_decal_census_.post_scene_submitted = 0;
    runtime_decal_census_.normal_submitted = 0;

    take_picture(sim);
    {
        PROFILE_ZONE("Render::poses");
        render_transforms_.begin_frame(sim_blend_fraction);
        if (ui_registry) ui::follow_units(*ui_registry, sim, render_transforms_);
    }
    // The water moves by the match's clock, tick and part of a tick, as in retail. Not by the
    // computer's: it follows the speed of the game and stops in a pause.
    const f32 water_animation_time =
        WaterRenderer::animation_time(sim.tick_count(), sim_blend_fraction);

    // The match's clock and not the computer's, also for particles: they follow the speed of
    // the game, stop when it is paused, and a capture is the same each time.
    const f64 presentation_seconds =
        static_cast<f64>(water_animation_time) *
        sim::SimState::SECONDS_PER_TICK;
    presentation_dt_ =
        (last_presentation_seconds_ < 0.0)
            ? 0.0f
            : static_cast<f32>(std::clamp(
                  presentation_seconds - last_presentation_seconds_,
                  0.0, 1.0));
    last_presentation_seconds_ = presentation_seconds;

    // The graphics card is done with this frame's buffers.
    FrameMeter::lap(FrameMeter::Part::Scene);
    {
        PROFILE_ZONE("Render::gpu_wait");
        vkWaitForFences(device_, 1, &render_fence_[fi], VK_TRUE, UINT64_MAX);
    }

    // First of all, so that everything below writes into the buffers of this frame.
    unit_renderer_.set_frame_index(fi);
    ui_renderer_.set_frame_index(fi);
    overlay_renderer_.set_frame_index(fi);
    strategic_icon_renderer_.set_frame_index(fi);
    profile_overlay_.set_frame_index(fi);

    u32 image_index = 0;
    VkResult acq_result = VK_SUCCESS;
    {
        PROFILE_ZONE("Render::acquire");
        acq_result = vkAcquireNextImageKHR(
            device_, swapchain_, UINT64_MAX, present_semaphore_[fi],
            VK_NULL_HANDLE, &image_index);
    }

    FrameMeter::lap(FrameMeter::Part::Waiting);

    if (acq_result == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain();
        return;  // don't reset fence — no submission this frame
    }

    vkResetFences(device_, 1, &render_fence_[fi]);

    // A building levels the ground under it. Only what has moved is sent.
    if (auto* live_terrain = sim.terrain()) {
        const u64 revision = live_terrain->heightmap().revision();
        if (revision != terrain_revision_) {
            PROFILE_ZONE("Render::terrain_refresh");
            const auto changed =
                live_terrain->heightmap().changed_since(terrain_revision_);
            terrain_revision_ = revision;
            ++terrain_revision_events_;
            const u32 moved =
                terrain_mesh_.refresh(live_terrain->heightmap(), changed);
            if (moved > 0) {
                ++terrain_refresh_count_;
                terrain_refresh_vertices_ += moved;
            }
        }
    }

    // The match's own marks lie on it, so they come after it.
    {
        PROFILE_ZONE("Render::runtime_decals");
        update_runtime_decals(sim);
    }

    // The shaking of explosions.
    {
        auto shakes = sim.camera_shake_events(); // copy before clear
        if (!shakes.empty()) {
            sim.clear_camera_shake_events();
            f32 total_intensity = 0;
            for (const auto& ev : shakes) {
                f32 dx = camera_.target_x() - ev.x;
                f32 dz = camera_.target_z() - ev.z;
                f32 dist = std::sqrt(dx * dx + dz * dz);
                if (dist < ev.radius) {
                    f32 t = 1.0f - dist / ev.radius;
                    total_intensity += ev.min_shake + t * (ev.max_shake - ev.min_shake);
                }
            }
            camera_.apply_shake(total_intensity * presentation.camera_shake);
        }
    }

    // Textures that have arrived, before anything is drawn with them.
    {
        PROFILE_ZONE("Render::upload");
        texture_cache_.flush_uploads(4);
    }

    // The first pictures of a match are black. Textures go on arriving meanwhile.
    if (black_present_frames_ > 0) {
        --black_present_frames_;
        vkResetCommandBuffer(cmd_buf_[fi], 0);
        VkCommandBufferBeginInfo begin_info{};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd_buf_[fi], &begin_info);

        std::array<VkClearValue, 2> clear{};
        clear[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
        clear[1].depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = render_pass_;
        rp.framebuffer = framebuffers_[image_index];
        rp.renderArea.extent = {window_width_, window_height_};
        rp.clearValueCount = static_cast<u32>(clear.size());
        rp.pClearValues = clear.data();
        vkCmdBeginRenderPass(cmd_buf_[fi], &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdEndRenderPass(cmd_buf_[fi]);
        vkEndCommandBuffer(cmd_buf_[fi]);

        VkPipelineStageFlags wait_stage =
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &present_semaphore_[fi];
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd_buf_[fi];
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &render_semaphore_[fi];
        submit_frame(submit, render_fence_[fi]);

        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &render_semaphore_[fi];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index;
        last_presented_image_ = static_cast<int>(image_index);  // for capture_frame()
        VkResult pres_result = vkQueuePresentKHR(graphics_queue_, &present);
        if (pres_result == VK_ERROR_OUT_OF_DATE_KHR ||
            pres_result == VK_SUBOPTIMAL_KHR) {
            recreate_swapchain();
        }
        vkQueueWaitIdle(graphics_queue_);
        frame_index_ = (frame_index_ + 1) % FRAMES_IN_FLIGHT;
        return;
    }

    // The interface has its frame before anything asks where the camera stands: keys, the sides
    // of the screen, a drag and a click on the minimap all move it. Retail's order too (exe
    // 0x00910831, 0x009108bb).
    FrameMeter::lap(FrameMeter::Part::Scene);
    f32 ui_dt = 0.0f;
    if (ui_registry) {
        PROFILE_ZONE("Render::ui_lua");
        const f64 now = core::app_clock_seconds();
        // All of it, however long (exe 0x00910833: only the match gets a smoothed one). The
        // first frame of a match has the time that building it took: by that the loading screen
        // is gone, and the panels are there, when vanilla's gamemain selects the commander
        // three seconds later.
        ui_dt = (last_shown_ > 0.0) ? static_cast<f32>(now - last_shown_) : 0.0f;
        last_shown_ = now;
        frame_dt_ = ui_dt;
        ui_dispatch_.set_frame_context(ui_width(), ui_height(), &camera_, &render_transforms_);
        if (ui_dt > 0.0f) {
            PROFILE_ZONE("Render::ui_anim");
            ui_renderer_.advance_animations(L, *ui_registry, ui_dt);
        }
        ui_dispatch_.run_frame(L, *ui_registry, static_cast<f64>(ui_dt));
    }
    FrameMeter::lap(FrameMeter::Part::Interface);

    // One view for the whole picture: meshes, bars, icons and lines, and what is culled.
    f32 aspect = static_cast<f32>(window_width_) /
                 static_cast<f32>(window_height_);
    auto vp = camera_.view_proj(aspect);
    Frustum frustum(vp);

    // The interface may have given an order just now, and what it has changed is shown at once. Where
    // everything is stays as it was at the beginning of the frame.
    look_at(sim);
    const auto shown = picture_; // held, whatever a script does until the frame is done
    const picture::Picture& picture = *shown;

    // The units
    {
        PROFILE_ZONE("Render::unit_update");
        unit_renderer_.update(picture, mesh_cache_, L, &texture_cache_, &camera_,
                              selected_ids, &frustum, fog(sim),
                              &strategic_icon_renderer_, render_transforms_);
    }

    // The frame around the map, as uiutil.lua has chosen it: one mesh over the whole map, by
    // its width and the mesh's own scale (exe 0x007df7b0).
    if (sim.terrain()) {
        const auto border_paths = world_border_paths(L);
        u32 resolved = 0;
        for (const auto& path : border_paths) {
            const GPUMesh* mesh = mesh_cache_.get(path, L);
            if (!mesh || mesh->material != blueprints::MeshMaterial::MapImager)
                continue;
            const auto placement = world_border_placement(
                0.0f, terrain_min_height_, 0.0f,
                terrain_map_width_, terrain_max_height_, terrain_map_height_,
                mesh->uniform_scale);
            MeshInstance instance{};
            instance.model[0] = placement.scale;
            instance.model[5] = placement.scale;
            instance.model[10] = placement.scale;
            instance.model[15] = 1.0f;
            instance.model[12] = placement.x;
            instance.model[13] = placement.y;
            instance.model[14] = placement.z;
            instance.r = instance.g = instance.b = instance.a = 1.0f;
            instance.color_lookup = 1.0f;
            instance.material_parameter = 1.0f;
            if (unit_renderer_.inject_world_mesh(mesh, instance,
                                                 &texture_cache_))
                ++resolved;
        }
        static size_t logged_path_count = std::numeric_limits<size_t>::max();
        if (logged_path_count != border_paths.size()) {
            spdlog::info("World border: resolved {}/{} installed MapImager meshes",
                         resolved, border_paths.size());
            logged_path_count = border_paths.size();
        }
    }

    if (ui_registry) draw_ui_world_meshes(*ui_registry, L, water_animation_time);

    // Only shown. Asking the match for a formation would reserve places.
    ui_dispatch_.update_formation_preview(L);
    if (sim.terrain() && ui_dispatch_.formation_drag().visible()) {
        const auto& preview = ui_dispatch_.formation_drag();
        for (const auto& slot : preview.locations()) {
            const auto* e = sim.entity_registry().find(slot.entity_id);
            if (!e || !e->is_unit() || e->destroyed() || e->is_killed() ||
                e->army() != player_army_) continue;
            const auto* mesh = mesh_cache_.get(e->blueprint_id(), L);
            if (!mesh) continue;
            const auto p = slot.position;
            unit_renderer_.inject_ghost(mesh, p.x, p.y, p.z,
                216.f/255.f, 216.f/255.f, 216.f/255.f, .2f, &texture_cache_,
                preview.command().formation_heading, true);
        }
    }

    // The building at the mouse.
    const auto& in_hand = ui::build_in_hand(L);
    const auto& ghost_bp = in_hand.blueprint;
    bool placing = false;
    std::vector<ui::PlannedBuilding> planned;
    if (!ghost_bp.empty() && sim.terrain()) {
        f32 wx, wy, wz;
        // In points, as the interface counts. On the ground and not at height 0, or it would
        // stand beside the mouse. Over the minimap it stands where the minimap says the mouse
        // is.
        const auto* under = ui_registry
            ? static_cast<const ui::WorldView*>(ui_registry->world_cursor().view)
            : nullptr;
        const bool own_view = under && under->has_own_camera();
        const f32 vw = static_cast<f32>(ui_width()), vh = static_cast<f32>(ui_height());
        const bool row = in_hand.press.has_value();
        const auto sx = static_cast<f32>(ui_dispatch_.mouse_x());
        const auto sy = static_cast<f32>(ui_dispatch_.mouse_y());
        if (!own_view ? ui::pick_terrain_point(camera_, sim.terrain(), sx, sy, vw, vh, wx, wy, wz)
            : row     ? under->get_mouse_world_pos(sx, sy, wx, wy, wz)
                      : ui::place_under_mouse(L, sim, *under, sx, sy, wx, wy, wz)) {
            if (!own_view && !row) ui::draw_to_deposit(L, sim, camera_, vw, vh, wx, wy, wz);
            // What letting go of the button here would order, all of it, and red what would be
            // left out.
            const sim::Vector3 press = in_hand.press.value_or(sim::Vector3{wx, wy, wz});
            planned = ui::planned_buildings(L, sim, press.x, press.z, wx, wz, player_army_);
            placing = true;
            for (const auto& b : planned) {
                last_ghost_valid_ = b.allowed;
                last_ghost_tint_ = build_ghost_tint(b.allowed);
                last_ghost_at_ = b.at;
                if (const GPUMesh* mesh = mesh_cache_.get(b.blueprint, L))
                    unit_renderer_.inject_ghost(mesh, b.at.x, b.at.y, b.at.z, last_ghost_tint_.r,
                                                last_ghost_tint_.g, last_ghost_tint_.b,
                                                last_ghost_tint_.a, &texture_cache_);
            }
        }
    }

    // What is ordered to be built.
    std::vector<OrderedSite> sites;
    if (sim.terrain()) {
        PROFILE_ZONE("Render::pending_builds");
        sites = ordered_sites(sim, player_army_);
        const auto& drag = ui_dispatch_.mark_drag();
        const auto lod_plane = camera_.lod_plane();
        for (const auto& site : sites) {
            // One whose mark is dragged is under the mouse, off the grid, and red where it may
            // not be built (exe 0x0082e98b).
            const bool dragged = drag.moved && drag.order == site.order;
            if (!dragged && !site.has_ghost(ui_dispatch_.command_graph_shown())) continue;
            const f32 px = dragged ? drag.x : site.at.x, pz = dragged ? drag.z : site.at.z;
            const f32 py = dragged ? drag.y : site.at.y;
            const f32 away = lod_metric(lod_plane, px, py, pz);
            const GPUMesh* m = mesh_cache_.get_lod(site.blueprint, away, L);
            const auto cutoff = mesh_cache_.last_cutoff(site.blueprint, L);
            if (!m || (cutoff && !mesh_in_reach(*cutoff, away))) continue;
            // As the command graph draws an order to build (exe 0x0082d09b).
            const GhostTint t = build_ghost_tint(!dragged || drag.allowed);
            unit_renderer_.inject_ghost(m, px, py, pz, t.r, t.g, t.b, t.a,
                                        &texture_cache_);
        }
    }

    // By SortOrder, when all are there: the filling of a shield (999) before its surface
    // (1000).
    unit_renderer_.sort_mesh_groups_for_submission();

    FrameMeter::lap(FrameMeter::Part::Scene);
    if (ui_registry) {
        PROFILE_ZONE("Render::ui_update");
        // FAF's scripts paint on the map in this callback and nowhere else. After the input,
        // which may change it, and before it is drawn.
        {
            PROFILE_ZONE("Render::ui_world_custom");
            collect_custom_world_render(L, *ui_registry,
                                        static_cast<f64>(ui_dt));
        }

        // DrawCircle and DrawLine of the simulation are drawn in the same way. They last a
        // tick.
        for (const auto& primitive : sim.debug_draw_primitives()) {
            const std::array<f32, 3> from{
                primitive.from.x, primitive.from.y, primitive.from.z};
            if (primitive.kind == sim::SimDebugDrawPrimitive::Kind::Circle) {
                queue_map_paint_circle(from, primitive.radius,
                                       primitive.color, 0.15f);
            } else {
                const std::array<f32, 3> to{
                    primitive.to.x, primitive.to.y, primitive.to.z};
                queue_map_paint_line(from, to, primitive.color, 0.15f);
            }
        }

        // Films in the interface, at their own speed.
        for (auto& ctrl_ptr : ui_registry->all()) {
            if (!ctrl_ptr || ctrl_ptr->destroyed()) continue;
            if (ctrl_ptr->movie_playing() && ctrl_ptr->video_decoder()) {
                auto* dec = ctrl_ptr->video_decoder();
                if (dec->is_open() && dec->advance(ui_dt)) {
                    ctrl_ptr->set_video_needs_upload(true);
                }
            }
        }

        {
            // The more controls there are the longer it takes.
            PROFILE_ZONE("Render::ui_collect");
            ui_renderer_.update(L, *ui_registry, texture_cache_, font_cache_,
                                window_width_, window_height_,
                                static_cast<f32>(ui_dispatch_.mouse_x()),
                                static_cast<f32>(ui_dispatch_.mouse_y()));
        }
    } else {
        overlay_renderer_.clear_map_paint_primitives();
        custom_world_render_active_ = false;
    }
    FrameMeter::lap(FrameMeter::Part::Interface);

    // The interface is laid out in points, or in pixels if main.cpp says so. All that follows
    // goes by that, and is enlarged when it is drawn.
    u32 ui_w = window_width_;
    u32 ui_h = window_height_;
    f32 pixel_scale = 1.0f;
    {
        f32 lw = ui_renderer_.layout_width();
        f32 lh = ui_renderer_.layout_height();
        if (lw > 0.0f && lh > 0.0f) {
            ui_w = static_cast<u32>(lw + 0.5f);
            ui_h = static_cast<u32>(lh + 0.5f);
        } else {
            // No interface yet: as large as it will be.
            ui_w = ui_width();
            ui_h = ui_height();
        }
        if (ui_scale_override_ > 0.0f) {
            pixel_scale = ui_scale_override_;
        } else if (ui_w > 0 && ui_h > 0) {
            pixel_scale = static_cast<f32>(window_width_) /
                          static_cast<f32>(ui_w);
        }
        // Letters at the size of the screen's pixels.
        font_cache_.set_render_scale(pixel_scale);
    }

    // For all that draws the interface.
    UIViewport ui_view{ui_w, ui_h, pixel_scale};

    // Only what is seen now counts for the darkness. Retail has code for three levels that
    // nothing uses.
    if (fog_enabled_ && map::has_fog(player_army_)) {
        PROFILE_ZONE("Render::vision_update");
        vision_renderer_.update(sim, static_cast<u32>(player_army_), fi);
    }

    u32 hovered = 0;
    if (L) {
        lua_pushstring(L, "__osc_hover_entity_id");
        lua_rawget(L, LUA_REGISTRYINDEX);
        hovered = static_cast<u32>(std::max(0.0, double{lua_tonumber(L, -1)}));
        lua_pop(L, 1);
    }
    {
        PROFILE_ZONE("Render::overlay_update");
        overlay_renderer_.update(sim, camera_, vp, texture_cache_,
                                 ui_w, ui_h,
                                 presentation_dt_,
                                 &frustum,
                                 fog(sim),
                                 player_army_, &render_transforms_,
                                 presentation, ui_view.pixel_scale, hovered, &font_cache_);
    }

    const EmitterView effect_view{frustum, camera_.lod_plane(aspect)};
    {
        PROFILE_ZONE("Render::particle_update");
        particle_system_.set_view(effect_view);
        particle_system_.sync_effects(sim, shared_emitter_blueprints(), L,
                                      &render_transforms_, water_animation_time,
                                      fog(sim),
                                      player_army_);
        particle_system_.update(presentation_dt_);
    }
    f32 p_eye_x, p_eye_y, p_eye_z;
    camera_.eye_position(p_eye_x, p_eye_y, p_eye_z);
    {
        PROFILE_ZONE("Render::particle_instances");
        const auto particle_instances = particle_system_.build_instances(
            p_eye_x, p_eye_y, p_eye_z, &frustum,
            particle_renderer_.room(fi, particle_system_.particle_count()));
        particle_renderer_.update(particle_instances, particle_system_, texture_cache_, fi);
    }
    {
        PROFILE_ZONE("Render::selection_update");
        selection_renderer_.update(
            sim, presentation.select_boxes ? selected_ids : nullptr,
            presentation.select_boxes ? hovered : 0, player_army_,
            render_transforms_, mesh_cache_, texture_cache_, camera_, aspect,
            ui_width(), L, fi);
    }
    {
        PROFILE_ZONE("Render::beam_update");
        beam_renderer_.update(sim, shared_emitter_blueprints(), L, texture_cache_, fi,
                              &render_transforms_,
                              fog(sim), player_army_,
                              &effect_view);
    }
    {
        PROFILE_ZONE("Render::command_update");
        command_renderer_.update(L, camera_, {ui_dispatch_.order_graph(), ui_w, ui_h},
                                 texture_cache_, presentation_dt_, fi);
    }

    update_squares(L, sim, sites, placing ? &planned : nullptr, presentation, frustum,
                   static_cast<f32>(ui_w));

    {
        PROFILE_ZONE("Render::icon_update");
        strategic_icon_renderer_.update(sim, camera_, vp, selected_ids,
                                        texture_cache_,
                                        ui_w, ui_h,
                                        fog(sim),
                                        player_army_, &render_transforms_,
                                        static_cast<f32>(ui_dispatch_.mouse_x()),
                                        static_cast<f32>(ui_dispatch_.mouse_y()),
                                        PresentationSwitches::current()
                                            .strategic_icon_scale);
    }

    {
        PROFILE_ZONE("Render::range_update");
        update_range_rings(L, sim, ui_registry, selected_ids, hovered, presentation,
                           frustum);
    }
    collect_cartographic_views(ui_registry, ui_view);
    for (size_t i = 0; i < cartographic_views_.size(); ++i) {
        PROFILE_ZONE("Render::minimap_update");
        auto& v = cartographic_views_[i];
        const f32 mx = static_cast<f32>(ui_dispatch_.mouse_x());
        const f32 my = static_cast<f32>(ui_dispatch_.mouse_y());
        const bool inside = v.view->contains(mx, my);
        constexpr f32 ELSEWHERE = std::numeric_limits<f32>::quiet_NaN();
        v.icons = strategic_icon_renderer_.add_view(
            sim, *v.view->camera(), v.view->view_proj_matrix(), selected_ids,
            v.ui.layout_w, v.ui.layout_h,
            fog(sim), player_army_,
            &render_transforms_, inside ? mx - v.view->left() : ELSEWHERE,
            inside ? my - v.view->top() : ELSEWHERE,
            presentation.strategic_icon_scale);
        // No glow: these views lie over the finished picture.
        v.marks = overlay_renderer_.add_projectile_view(
            sim, *v.view->camera(), v.view->view_proj_matrix(), v.ui.layout_w, v.ui.layout_h,
            v.ui.pixel_scale, std::nullopt, fog(sim), player_army_, &render_transforms_,
            presentation);
        cartographic_selection_[i].update(
            sim, presentation.select_boxes ? selected_ids : nullptr,
            presentation.select_boxes ? hovered : 0, player_army_,
            render_transforms_, mesh_cache_, texture_cache_, *v.view->camera(),
            v.ui.push_w() / v.ui.push_h(), v.ui.push_w(), L, fi);
    }

    // OSC_ICON_RECT_PROBE: where each icon is, in pixels of the picture, for a test.
    static const bool icon_probe = std::getenv("OSC_ICON_RECT_PROBE") != nullptr;
    if (icon_probe) {
        const auto& rects = strategic_icon_renderer_.icon_rects();
        const f32 scale = ui_view.pixel_scale;
        std::string line;
        const size_t limit = std::min<size_t>(rects.size(), 64);
        for (size_t i = 0; i < limit; ++i) {
            if (!line.empty()) line += ";";
            line += fmt::format("{:.1f},{:.1f},{:.1f},{:.1f}",
                                rects[i][0] * scale, rects[i][1] * scale,
                                rects[i][2] * scale, rects[i][3] * scale);
        }
        spdlog::info("[StrategicIcon] icon-rects n={} scale={:.3f} {}",
                     rects.size(), scale, line);
    }

    profile_overlay_.update(font_cache_, texture_cache_,
                             ui_w, ui_h);
    if (FrameMeter::on()) {
        PROFILE_ZONE("Render::performance_overlay");
        performance_overlay_.update(
            FrameMeter::instance(), font_cache_, texture_cache_.fallback_descriptor(), ui_w,
            pixel_scale, fi, [&] {
                PerformanceOverlay::Facts facts;
                facts.units = picture.units.size();
                facts.shots = static_cast<size_t>(std::count_if(
                    picture.others.begin(), picture.others.end(), [](const auto& t) { return t.is_shot(); }));
                return facts;
            });
    }

    // -- Drawing --
    vkResetCommandBuffer(cmd_buf_[fi], 0);

    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_buf_[fi], &begin_info);
    gpu_timer_.begin(physical_device_, device_, graphics_queue_family_, cmd_buf_[fi], fi);
    std::array<f32, 16> light_vp{};
    if (const auto* ground = sim.terrain()) {
        PROFILE_ZONE("Render::ground");
        terrain_mesh_.upload(cmd_buf_[fi], allocator_, fi, ground->heightmap());
        light_vp = compute_light_vp(*ground);
        // What stands in the light throws its shadow however near to it it is.
        auto planes = Frustum(light_vp).plane_equations();
        planes[4] = planes[5] = {0, 0, 0, 1};
        const Frustum light(planes);
        choose_ground(*ground, frustum,
                      presentation.draws_shadows(camera_.distance()) ? &light
                                                                     : nullptr,
                      presentation, fi);
    }

    // View, light, fog and water of this frame, for all that draws the scene.
    if (scene_ubo_mapped_[fi]) {
        SceneUBO ubo{};
        const auto set_camera = [](SceneUBO& target,
                                   const Camera::ViewConstants& seen) {
            std::memcpy(target.view_proj, seen.view_proj.data(),
                        sizeof(target.view_proj));
            std::copy(seen.eye.begin(), seen.eye.end(), target.eye);
            std::copy(seen.right.begin(), seen.right.end(), target.cam_right);
            std::copy(seen.up.begin(), seen.up.end(), target.cam_up);
            std::copy(seen.back.begin(), seen.back.end(), target.cam_back);
        };
        set_camera(ubo, camera_.view_constants(aspect));
        ubo.eye[3] = water_animation_time;
        std::memcpy(ubo.sun, terrain_sun_, sizeof(ubo.sun)); // dir.xyz + mult .w
        std::memcpy(ubo.sun_color, terrain_sun_color_, sizeof(f32) * 3);
        std::memcpy(ubo.sun_ambience, terrain_sun_ambience_, sizeof(f32) * 3);
        std::memcpy(ubo.shadow_fill, terrain_shadow_fill_, sizeof(f32) * 3);
        std::memcpy(ubo.specular_color, terrain_specular_color_,
                    sizeof(ubo.specular_color));
        std::memcpy(ubo.fog_color, terrain_fog_color_, sizeof(f32) * 3);
        ubo.cam_back[3] = faf_mesh_effect_file() ? 0.0f : 1.0f;
        // The map's fog counts from the point the camera looks at (exe 0x007fe5d0), so the
        // ground in front of it is clear at every zoom.
        const FogRange fog = distance_fog(
            terrain_fog_start_, terrain_fog_end_, camera_.eye_distance(),
            presentation.fog_offset_multiplier);
        ubo.fog_range[0] = fog.start;
        ubo.fog_range[1] = fog.end;
        ubo.fog_range[2] =
            presentation.distance_fog && terrain_fog_end_ > 0.0f ? 1.0f : 0.0f;
        ubo.water_params[0] = terrain_water_surface_;
        ubo.water_params[1] = terrain_water_abyss_;
        ubo.water_params[2] = terrain_water_ramp_ ? 1.0f : 0.0f;
        ubo.water_params[3] = env_cube_enabled_ ? 1.0f : 0.0f;
        std::memcpy(scene_ubo_mapped_[fi], &ubo, sizeof(ubo));

        cartographic_renderer_.begin_frame(fi);
        for (auto& v : cartographic_views_) {
            SceneUBO seen = ubo;
            const auto constants = v.view->camera()->view_constants(
                v.ui.push_w() / v.ui.push_h());
            set_camera(seen, constants);
            v.target = cartographic_renderer_.add_view(
                v.pixels, constants.view_proj, &seen, sizeof(seen));
        }

        if (reflection_scene_ubo_mapped_[fi]) {
            SceneUBO reflection = ubo;
            set_camera(reflection, camera_.reflected_view_constants(
                                       aspect, terrain_water_surface_));
            // mesh.fx's `mirrored`: nothing below the water, and an alpha of 0.5 for units, by
            // which the water knows them.
            reflection.cam_right[3] = 1.0f;
            std::memcpy(reflection_scene_ubo_mapped_[fi], &reflection,
                        sizeof(reflection));
        }
    }

    // -- The normals of the ground --
    // In retail's order: normals, basis, shadows, ground.
    if (terrain_normal_render_pass_ && terrain_normal_framebuffer_ &&
        terrain_normal_basis_render_pass_ &&
        terrain_normal_basis_framebuffer_) {
        PROFILE_ZONE("Render::terrain_normals");
        struct TerrainNormalPC {
            f32 mapWidth;
            f32 mapHeight;
            u32 technique;
            f32 groundAlpha;
            f32 scales0_3[4];
            f32 scales4_7[4];
            f32 scales8_pad[4];
            f32 normalScales0_3[4];
            f32 normalScales4_7[4];
        } pc{};
        static_assert(sizeof(TerrainNormalPC) == TERRAIN_PUSH_SIZE);
        pc.technique = static_cast<u32>(terrain_technique_);
        pc.mapWidth = terrain_map_width_;
        pc.mapHeight = terrain_map_height_;
        std::memcpy(pc.scales0_3, &terrain_strata_scales_[0],
                    sizeof(f32) * 4);
        std::memcpy(pc.scales4_7, &terrain_strata_scales_[4],
                    sizeof(f32) * 4);
        pc.scales8_pad[0] = terrain_strata_scales_[8];
        pc.scales8_pad[1] = terrain_strata_scales_[9];
        pc.scales8_pad[2] = terrain_upper_defined_ ? 1.0f : 0.0f;
        pc.scales8_pad[3] = terrain_strata_normal_scales_[8];
        std::memcpy(pc.normalScales0_3, &terrain_strata_normal_scales_[0],
                    sizeof(f32) * 4);
        std::memcpy(pc.normalScales4_7, &terrain_strata_normal_scales_[4],
                    sizeof(f32) * 4);

        std::array<VkClearValue, 2> clears{};
        // Straight up.
        clears[0].color = {{0.5f, 0.5f, 0.5f, 0.5f}};
        clears[1].depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = terrain_normal_render_pass_;
        begin.framebuffer = terrain_normal_framebuffer_;
        begin.renderArea.extent = {window_width_, window_height_};
        begin.clearValueCount = static_cast<u32>(clears.size());
        begin.pClearValues = clears.data();
        vkCmdBeginRenderPass(cmd_buf_[fi], &begin,
                             VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{};
        viewport.width = static_cast<f32>(window_width_);
        viewport.height = static_cast<f32>(window_height_);
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);
        VkRect2D scissor{};
        scissor.extent = {window_width_, window_height_};
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);

        if (terrain_normal_pipeline_ && terrain_tex_ds_ &&
            terrain_mesh_.ready()) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              terrain_normal_pipeline_);
            vkCmdPushConstants(cmd_buf_[fi], terrain_normal_layout_,
                               VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(pc), &pc);
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_normal_layout_, 0, 1,
                                    &terrain_tex_ds_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_normal_layout_, 1, 1,
                                    &scene_ubo_ds_[fi], 0, nullptr);
            terrain_mesh_.bind(cmd_buf_[fi], terrain_normal_layout_, 2, fi);
            terrain_mesh_.draw(cmd_buf_[fi], terrain_mesh_.seen());
        }

        // The marks with normals change only the normals (RG) and not the slope of the ground
        // (BA). The map's own first, then what the running game laid.
        const auto draw_normal_decals = [&](const auto& decals) -> u32 {
            if (!decals_enabled_ || !terrain_normal_decal_pipeline_ ||
                decals.empty() || !terrain_mesh_.ready() || !decal_mask_ds_ ||
                !scene_ubo_ds_[fi])
                return 0;
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_normal_decal_layout_, 1, 1,
                                    &decal_mask_ds_, 0, nullptr);
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_normal_decal_layout_, 2, 1,
                                    &scene_ubo_ds_[fi], 0, nullptr);
            terrain_mesh_.bind(cmd_buf_[fi], terrain_normal_decal_layout_, 3, fi);

            u32 submitted = 0;
            VkPipeline bound_pipeline = VK_NULL_HANDLE;
            VkDescriptorSet bound_texture = VK_NULL_HANDLE;
            const auto lod_plane = camera_.lod_plane();
            for (const auto& sd : decals) {
                const auto lod = map::static_decal_lod(
                    sd.cut_off_lod, sd.near_cut_off_lod,
                    lod_metric(lod_plane, sd.position_x, sd.position_y,
                                       sd.position_z));
                if (!lod.visible) continue;
                if (!sd.texture_ds) continue;

                VkPipeline pipeline = sd.decal_type == 7
                    ? terrain_normal_decal_alpha_pipeline_
                    : terrain_normal_decal_pipeline_;
                if (!pipeline) continue;
                ++submitted; // the ones out of the picture too
                if (!sd.pieces.count) continue;
                if (pipeline != bound_pipeline) {
                    vkCmdBindPipeline(cmd_buf_[fi],
                                      VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      pipeline);
                    bound_pipeline = pipeline;
                }
                if (sd.texture_ds != bound_texture) {
                    vkCmdBindDescriptorSets(
                        cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                        terrain_normal_decal_layout_, 0, 1,
                        &sd.texture_ds, 0, nullptr);
                    bound_texture = sd.texture_ds;
                }
                struct NormalDecalPC {
                    f32 tangent_cos;
                    f32 tangent_sin;
                    f32 decal_alpha;
                    f32 _pad;
                    std::array<f32, 2> corner, across, along;
                } ndpc{std::cos(sd.rotation_y), std::sin(sd.rotation_y),
                       lod.alpha, 0.0f, sd.place.corner, sd.place.across,
                       sd.place.along};
                static_assert(sizeof(NormalDecalPC) == sizeof(f32) * 10);
                vkCmdPushConstants(cmd_buf_[fi],
                                   terrain_normal_decal_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT |
                                       VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(ndpc), &ndpc);
                terrain_mesh_.draw_mark(cmd_buf_[fi], sd.pieces);
            }
            return submitted;
        };
        draw_normal_decals(stored_normal_decals_);
        runtime_decal_census_.normal_submitted =
            draw_normal_decals(runtime_normal_decals_);
        vkCmdEndRenderPass(cmd_buf_[fi]);

        VkClearValue basis_clear{};
        basis_clear.color = {{0.5f, 1.0f, 0.5f, 0.0f}};
        begin.renderPass = terrain_normal_basis_render_pass_;
        begin.framebuffer = terrain_normal_basis_framebuffer_;
        begin.clearValueCount = 1;
        begin.pClearValues = &basis_clear;
        vkCmdBeginRenderPass(cmd_buf_[fi], &begin,
                             VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);
        if (terrain_normal_basis_pipeline_ && terrain_normal_source_ds_) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              terrain_normal_basis_pipeline_);
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_normal_basis_layout_, 0, 1,
                                    &terrain_normal_source_ds_, 0, nullptr);
            cmd_draw(cmd_buf_[fi], 3, 1, 0, 0);
        }
        vkCmdEndRenderPass(cmd_buf_[fi]);
        gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::terrain_normals");
    }

    // -- Shadows --
    if (shadow_render_pass_ && shadow_framebuffer_[fi] &&
        light_ubo_mapped_[fi] &&
        sim.terrain()) {
        PROFILE_ZONE("Render::shadow_pass");
        const bool shadows = presentation.draws_shadows(camera_.distance());
        std::array<f32, 20> light_ubo{};
        std::memcpy(light_ubo.data(), light_vp.data(), sizeof(f32) * 16);
        light_ubo[16] = 1.0f / static_cast<f32>(shadow_map_size_);
        light_ubo[17] = presentation.shadow_depth_steps();
        light_ubo[18] = 0.005f; // retail ren_ShadowBias @ 0x10899068
        light_ubo[19] = presentation.soft_shadows() ? 1.0f : 0.0f;
        std::memcpy(light_ubo_mapped_[fi], light_ubo.data(),
                    sizeof(light_ubo));

        std::array<VkClearValue, 2> shadow_clears{};
        shadow_clears[0].color = {{1.0f, 1.0f, 1.0f, 1.0f}};
        shadow_clears[1].depthStencil = {1.0f, 0};

        VkRenderPassBeginInfo shadow_rp{};
        shadow_rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        shadow_rp.renderPass = shadow_render_pass_;
        shadow_rp.framebuffer = shadow_framebuffer_[fi];
        shadow_rp.renderArea.extent = {shadow_map_size_, shadow_map_size_};
        shadow_rp.clearValueCount = static_cast<u32>(shadow_clears.size());
        shadow_rp.pClearValues = shadow_clears.data();
        vkCmdBeginRenderPass(cmd_buf_[fi], &shadow_rp, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport shadow_vp{};
        shadow_vp.width = static_cast<f32>(shadow_map_size_);
        shadow_vp.height = static_cast<f32>(shadow_map_size_);
        shadow_vp.minDepth = 0.0f;
        shadow_vp.maxDepth = 1.0f;
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &shadow_vp);

        VkRect2D shadow_sc{};
        shadow_sc.extent = {shadow_map_size_, shadow_map_size_};
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &shadow_sc);

        // Emptied also without shadows, or an old one would be seen.
        if (shadows && terrain_mesh_.ready() && shadow_terrain_pipeline_) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              shadow_terrain_pipeline_);
            vkCmdPushConstants(cmd_buf_[fi], shadow_terrain_layout_,
                               VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(f32) * 16, light_vp.data());

            terrain_mesh_.bind(cmd_buf_[fi], shadow_terrain_layout_, 0, fi);
            terrain_mesh_.draw(cmd_buf_[fi], terrain_mesh_.lit());
        }

        // Units that are shown as icons are not in these lists.
        if (shadows && !unit_renderer_.mesh_groups().empty() &&
            shadow_mesh_pipeline_ && shadow_solid_mesh_pipeline_ &&
            bone_ds_[fi]) {
            VkPipeline bound = VK_NULL_HANDLE;

            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    shadow_mesh_layout_, 0, 1, &bone_ds_[fi],
                                    0, nullptr);

            struct ShadowMeshPC {
                f32 lightVP[16];
                u32 boneBase;
                u32 bonesPerInst;
                u32 materialFamily;
                f32 time;
                u32 depthClip;
            } spc{};
            std::memcpy(spc.lightVP, light_vp.data(), sizeof(f32) * 16);
            spc.time = water_animation_time;

            VkDescriptorSet shadow_albedo_fallback =
                texture_cache_.fallback_descriptor();

            for (auto& group : unit_renderer_.mesh_groups()) {
                if (!shadow_pass_admits(group)) continue;

                const bool holes = group.mesh->shadow_alpha_clip;
                const VkPipeline pipe = holes ? shadow_mesh_pipeline_
                                              : shadow_solid_mesh_pipeline_;
                if (pipe != bound) {
                    vkCmdBindPipeline(cmd_buf_[fi],
                                      VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                    bound = pipe;
                }

                spc.boneBase = group.bone_base_offset;
                spc.bonesPerInst = group.bones_per_instance;
                spc.materialFamily = static_cast<u32>(group.material);
                spc.depthClip = holes ? 1u : 0u;
                vkCmdPushConstants(cmd_buf_[fi], shadow_mesh_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT |
                                       VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(spc), &spc);

                VkDescriptorSet shadow_albedo = group.texture_ds
                    ? group.texture_ds : shadow_albedo_fallback;
                if (holes && shadow_albedo)
                    vkCmdBindDescriptorSets(
                        cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                        shadow_mesh_layout_, 1, 1, &shadow_albedo, 0, nullptr);

                VkBuffer vbufs[] = {group.mesh->vertex_buf.buffer,
                                    unit_renderer_.mesh_instance_buffer()};
                VkDeviceSize buf_offsets[] = {
                    0,
                    static_cast<VkDeviceSize>(group.instance_offset) *
                        sizeof(MeshInstance)};
                vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 2, vbufs, buf_offsets);
                vkCmdBindIndexBuffer(cmd_buf_[fi], group.mesh->index_buf.buffer, 0,
                                     VK_INDEX_TYPE_UINT32);
                cmd_draw_indexed(cmd_buf_[fi], group.mesh->index_count,
                                 group.instance_count, 0, 0, 0);
            }
        }

        // Nor in these.
        if (shadows &&
            unit_renderer_.cube_instance_count() > 0 && shadow_unit_pipeline_) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              shadow_unit_pipeline_);
            vkCmdPushConstants(cmd_buf_[fi], shadow_unit_layout_,
                               VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(f32) * 16, light_vp.data());

            VkBuffer vbufs[] = {unit_renderer_.cube_vertex_buffer(),
                                unit_renderer_.cube_instance_buffer()};
            VkDeviceSize offsets[] = {0, 0};
            vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 2, vbufs, offsets);
            vkCmdBindIndexBuffer(cmd_buf_[fi], unit_renderer_.cube_index_buffer(), 0,
                                 VK_INDEX_TYPE_UINT32);
            cmd_draw_indexed(cmd_buf_[fi], unit_renderer_.cube_index_count(),
                             unit_renderer_.cube_instance_count(), 0, 0, 0);
        }

        vkCmdEndRenderPass(cmd_buf_[fi]);
        gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::shadow");

        // Written out for each picture, because MoltenVK did not wait by the pass alone, and
        // the shadow of the frame before was seen.
        auto shadow_sampleable = [&](VkImage image) {
            make_color_attachment_sampleable(cmd_buf_[fi], image);
        };
        shadow_sampleable(shadow_mask_image_[fi].image);
        if (shadow_blur_pipeline_ && shadow_blur_h_framebuffer_[fi] &&
            shadow_blur_v_framebuffer_[fi]) {
            VkRenderPassBeginInfo blur_begin{
                VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            blur_begin.renderPass = shadow_blur_render_pass_;
            blur_begin.renderArea.extent = {shadow_map_size_, shadow_map_size_};
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              shadow_blur_pipeline_);
            for (u32 vertical = 0; vertical < 2; ++vertical) {
                blur_begin.framebuffer = vertical == 0
                    ? shadow_blur_h_framebuffer_[fi]
                    : shadow_blur_v_framebuffer_[fi];
                vkCmdBeginRenderPass(cmd_buf_[fi], &blur_begin,
                                     VK_SUBPASS_CONTENTS_INLINE);
                vkCmdSetViewport(cmd_buf_[fi], 0, 1, &shadow_vp);
                vkCmdSetScissor(cmd_buf_[fi], 0, 1, &shadow_sc);
                VkDescriptorSet ds = vertical == 0
                    ? shadow_blur_h_ds_[fi] : shadow_blur_v_ds_[fi];
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        shadow_blur_layout_, 0, 1, &ds,
                                        0, nullptr);
                vkCmdPushConstants(cmd_buf_[fi], shadow_blur_layout_,
                                   VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(vertical), &vertical);
                cmd_draw(cmd_buf_[fi], 3, 1, 0, 0);
                vkCmdEndRenderPass(cmd_buf_[fi]);
                shadow_sampleable(vertical == 0 ? shadow_mask_h_image_[fi].image
                                               : shadow_mask_v_image_[fi].image);
            }
            gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::shadow_blur");
        }
    }

    // -- The reflection in the water --
    // Only units, as in retail (WRenViewport::RenderReflections).
    const bool water_drawn =
        water_enabled_ && water_renderer_.has_water() && water_pipeline_ && plain_water_pipeline_ &&
        water_mask_pipeline_ && shoreline_mask_pipeline_ && water_tex_ds_ &&
        water_mask_tex_ds_ &&
        water_reflection_framebuffer_ && scene_resume_render_pass_;
    // Below graphics_Fidelity 2 the water neither bends nor mirrors anything, and has no shoreline
    // (exe 0x00816cc0, 0x007fdf90, 0x007fdf02).
    const bool high_fidelity_water = water_drawn && presentation.fidelity >= 2;
    if (high_fidelity_water) {
        PROFILE_ZONE("Render::water_reflection");
        const u32 reflection_w = std::max(window_width_ / 2, 1u);
        const u32 reflection_h = std::max(window_height_ / 2, 1u);
        std::array<VkClearValue, 2> clears{};
        clears[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
        clears[1].depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo reflection_begin{};
        reflection_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        reflection_begin.renderPass = whole_scene_pass();
        reflection_begin.framebuffer = water_reflection_framebuffer_;
        reflection_begin.renderArea.extent = {reflection_w, reflection_h};
        reflection_begin.clearValueCount = static_cast<u32>(clears.size());
        reflection_begin.pClearValues = clears.data();
        vkCmdBeginRenderPass(cmd_buf_[fi], &reflection_begin,
                             VK_SUBPASS_CONTENTS_INLINE);
        VkViewport reflection_viewport{};
        reflection_viewport.width = static_cast<f32>(reflection_w);
        reflection_viewport.height = static_cast<f32>(reflection_h);
        reflection_viewport.maxDepth = 1.0f;
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &reflection_viewport);
        VkRect2D reflection_scissor{};
        reflection_scissor.extent = {reflection_w, reflection_h};
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &reflection_scissor);

        VkDescriptorSet fallback_ds = texture_cache_.fallback_descriptor();
        VkDescriptorSet specteam_fallback =
            texture_cache_.specteam_fallback_descriptor();
        VkDescriptorSet normal_fallback =
            texture_cache_.normal_fallback_descriptor();
        if (fallback_ds)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 0, 1, &fallback_ds, 0, nullptr);
        if (bone_ds_[fi])
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 1, 1, &bone_ds_[fi], 0, nullptr);
        if (specteam_fallback)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 2, 1, &specteam_fallback, 0, nullptr);
        if (normal_fallback)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 3, 1, &normal_fallback, 0, nullptr);
        if (shadow_ds_[fi])
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 4, 1, &shadow_ds_[fi], 0, nullptr);
        if (env_cube_ds_)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 5, 1, &env_cube_ds_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                mesh_layout_, 6, 1,
                                &reflection_scene_ubo_ds_[fi], 0, nullptr);

        struct ReflectionMeshPC {
            u32 boneBase;
            u32 bonesPerInst;
            u32 materialFamily;
            u32 materialPass;
            f32 normalOffset;
            u32 hardShadows;
        } pc{};
        VkPipeline bound = VK_NULL_HANDLE;
        for (const auto& group : unit_renderer_.mesh_groups()) {
            if (!reflection_pass_admits(group))
                continue;
            VkDescriptorSet albedo = group.texture_ds
                                         ? group.texture_ds : fallback_ds;
            VkDescriptorSet specteam = group.specteam_ds
                                           ? group.specteam_ds
                                           : specteam_fallback;
            VkDescriptorSet normal = group.normal_ds
                                         ? group.normal_ds : normal_fallback;
            VkDescriptorSet lookup = group.lookup_ds
                                         ? group.lookup_ds : fallback_ds;
            VkDescriptorSet secondary = group.secondary_ds
                                            ? group.secondary_ds : fallback_ds;
            if (albedo)
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 0, 1, &albedo, 0, nullptr);
            if (specteam)
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 2, 1, &specteam, 0, nullptr);
            if (normal)
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 3, 1, &normal, 0, nullptr);
            VkDescriptorSet group_env = env_cube_ds_;
            if (!group.mesh->environment_key.empty()) {
                auto found = env_cube_ds_by_name_.find(
                    group.mesh->environment_key);
                if (found != env_cube_ds_by_name_.end()) group_env = found->second;
            }
            if (group_env)
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 5, 1, &group_env, 0, nullptr);
            const VkDescriptorSet auxiliary =
                texture_cache_.auxiliary_descriptor(lookup, secondary);
            if (!auxiliary) continue;
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 7, 1, &auxiliary, 0, nullptr);
            pc.boneBase = group.bone_base_offset;
            pc.bonesPerInst = group.bones_per_instance;
            pc.materialFamily = static_cast<u32>(group.material);
            VkBuffer buffers[] = {group.mesh->vertex_buf.buffer,
                                  unit_renderer_.mesh_instance_buffer()};
            VkDeviceSize offsets[] = {
                0, static_cast<VkDeviceSize>(group.instance_offset) *
                       sizeof(MeshInstance)};
            vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 2, buffers, offsets);
            vkCmdBindIndexBuffer(cmd_buf_[fi], group.mesh->index_buf.buffer, 0,
                                 VK_INDEX_TYPE_UINT32);
            for (u32 pass = 0; pass < group.passes.size(); ++pass) {
                const VkPipeline pipe = mesh_pipeline(group.passes[pass]);
                if (!pipe) continue;
                if (pipe != bound) {
                    vkCmdBindPipeline(cmd_buf_[fi],
                                      VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
                    bound = pipe;
                }
                pc.materialPass = pass;
                pc.hardShadows = presentation.fidelity < 2 && !group.mesh->soft_at_medium;
                pc.normalOffset = blueprints::normal_offset(group.passes[pass]);
                vkCmdPushConstants(cmd_buf_[fi], mesh_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT |
                                       VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(pc), &pc);
                cmd_draw_indexed(cmd_buf_[fi], group.mesh->index_count,
                                 group.instance_count, 0, 0, 0);
            }
            ++reflection_draws_;
        }
        vkCmdEndRenderPass(cmd_buf_[fi]);
        gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::water_reflection");
    }

    // -- The scene --
    PROFILE_ZONE("Render::main_pass");

    const bool do_bloom = presentation.bloom && bloom_bright_pipeline_ && bloom_composite_pipeline_;

    // Into a picture of its own, and from there with the glow to the screen.
    std::array<VkClearValue, 2> clear_values{};
    // Black, as in retail (exe 0x007fed51), where there is no sky either. The alpha is 0,
    // because it says how much something glows.
    clear_values[0].color = {{0.0f, 0.0f, 0.0f, 0.0f}};
    clear_values[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rp_begin{};
    rp_begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    // The water breaks the pass in two.
    rp_begin.renderPass = high_fidelity_water ? scene_render_pass_ : whole_scene_pass();
    rp_begin.framebuffer = scene_framebuffer_;
    rp_begin.renderArea.extent = {window_width_, window_height_};
    rp_begin.clearValueCount = static_cast<u32>(clear_values.size());
    rp_begin.pClearValues = clear_values.data();
    vkCmdBeginRenderPass(cmd_buf_[fi], &rp_begin, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{};
    viewport.width = static_cast<f32>(window_width_);
    viewport.height = static_cast<f32>(window_height_);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.extent = {window_width_, window_height_};
    vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);

    // 0. The sky, behind everything (exe 0x007fef35).
    {
        PROFILE_ZONE("Render::sky");
        sky_renderer_.update(presentation.sky, frustum, camera_.view_constants(aspect).eye);
        sky_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], texture_cache_);
    }

    // 1. The ground. Not without its textures: a map without strata has none, and the program
    // would read them past the end of whichever set another draw left bound, which can end the
    // device.
    if (terrain_mesh_.ready() && terrain_pipeline_ && terrain_tex_ds_) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          terrain_pipeline_);

        // The map's own numbers.
        struct TerrainPC {
            f32 mapWidth;
            f32 mapHeight;
            u32 technique;
            f32 groundAlpha;
            f32 scales0_3[4];
            f32 scales4_7[4];
            // .x: scale of stratum 8, .y: of the upper one, .z: 1.0 if there is an upper one,
            // .w: scale of the normals of stratum 8.
            f32 scales8_pad[4];
            f32 normalScales0_3[4];  // normals of strata 0 to 3
            f32 normalScales4_7[4];  // normals of strata 4 to 7
        } tpc{};
        static_assert(sizeof(TerrainPC) == TERRAIN_PUSH_SIZE);
        tpc.technique = static_cast<u32>(terrain_technique_);
        tpc.groundAlpha = faf_terrain_xp_ground_alpha() ? 0.01f : 0.0f;
        tpc.mapWidth = terrain_map_width_;
        tpc.mapHeight = terrain_map_height_;
        std::memcpy(tpc.scales0_3, &terrain_strata_scales_[0], sizeof(f32) * 4);
        std::memcpy(tpc.scales4_7, &terrain_strata_scales_[4], sizeof(f32) * 4);
        tpc.scales8_pad[0] = terrain_strata_scales_[8];
        tpc.scales8_pad[1] = terrain_strata_scales_[9];  // UpperStratum tile scale
        tpc.scales8_pad[2] = terrain_upper_defined_ ? 1.0f : 0.0f;
        tpc.scales8_pad[3] = terrain_strata_normal_scales_[8];
        std::memcpy(tpc.normalScales0_3,
                    &terrain_strata_normal_scales_[0], sizeof(f32) * 4);
        std::memcpy(tpc.normalScales4_7,
                    &terrain_strata_normal_scales_[4], sizeof(f32) * 4);

        vkCmdPushConstants(cmd_buf_[fi], terrain_layout_,
                           VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(tpc), &tpc);

        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                terrain_layout_, 0, 1, &terrain_tex_ds_,
                                0, nullptr);
        if (shadow_ds_[fi]) {
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    terrain_layout_, 1, 1, &shadow_ds_[fi],
                                    0, nullptr);
        }
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                terrain_layout_, 2, 1, &scene_ubo_ds_[fi],
                                0, nullptr);

        terrain_mesh_.bind(cmd_buf_[fi], terrain_layout_, 3, fi);
        terrain_mesh_.draw(cmd_buf_[fi], terrain_mesh_.seen());
    }

    // 2. The marks on the ground, the map's own first and then those of the match. They are the
    // ground's own pieces once more; type 4's vertex program lifts them to the water. No map
    // has types 3 and 5.
    const auto draw_decals = [&](const auto& decals, const auto& count) {
        if (!decals_enabled_ || decals.empty() || !decal_pipeline_ ||
            !terrain_mesh_.ready() || !decal_mask_ds_ || !terrain_tex_ds_ ||
            !shadow_ds_[fi] || !scene_ubo_ds_[fi])
            return;
        const auto bind = [&](u32 set, VkDescriptorSet ds) {
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    decal_layout_, set, 1, &ds, 0, nullptr);
        };
        bind(1, decal_mask_ds_);
        bind(3, terrain_tex_ds_);
        bind(4, shadow_ds_[fi]);
        bind(5, scene_ubo_ds_[fi]);
        terrain_mesh_.bind(cmd_buf_[fi], decal_layout_, 6, fi);

        VkDescriptorSet bound_texture = VK_NULL_HANDLE;
        VkDescriptorSet bound_specular = VK_NULL_HANDLE;
        VkPipeline bound_pipeline = VK_NULL_HANDLE;
        const auto lod_plane = camera_.lod_plane();
        for (const auto& d : decals) {
            const auto lod = map::static_decal_lod(
                d.cut_off_lod, d.near_cut_off_lod,
                lod_metric(lod_plane, d.position_x, d.position_y, d.position_z));
            if (!lod.visible) continue;
            if (!d.texture_ds || !d.texture2_ds) continue;

            VkPipeline pipeline = VK_NULL_HANDLE;
            switch (d.decal_type) {
            case 1: pipeline = decal_pipeline_; break;
            case 4: pipeline = decal_water_albedo_pipeline_; break;
            case 6: pipeline = decal_glow_pipeline_; break;
            case 8: pipeline = decal_glow_mask_pipeline_; break;
            default: break;
            }
            if (!pipeline) continue;
            count(d); // the ones out of the picture too
            if (!d.pieces.count) continue;
            if (pipeline != bound_pipeline) {
                vkCmdBindPipeline(cmd_buf_[fi],
                                  VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                bound_pipeline = pipeline;
            }
            const DecalPush pc{d.decal_type, lod.alpha,
                               {terrain_map_width_, terrain_map_height_},
                               d.place.corner, d.place.across, d.place.along};
            vkCmdPushConstants(cmd_buf_[fi], decal_layout_,
                               VK_SHADER_STAGE_VERTEX_BIT |
                                   VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(pc), &pc);
            if (d.texture_ds != bound_texture) bind(0, bound_texture = d.texture_ds);
            if (d.texture2_ds != bound_specular)
                bind(2, bound_specular = d.texture2_ds);
            terrain_mesh_.draw_mark(cmd_buf_[fi], d.pieces);
        }
    };
    draw_decals(stored_decals_, [&](const StoredDecal& d) {
        if (d.decal_type < submitted_decal_counts_.size())
            ++submitted_decal_counts_[d.decal_type];
    });
    // Counted apart from the map's own, or nobody would see that these are missing.
    draw_decals(runtime_decals_, [&](const RuntimeDecal& d) {
        ++runtime_decal_census_.submitted;
        if (d.post_scene) ++runtime_decal_census_.post_scene_submitted;
    });

    // 2c. The range rings lie on the ground, under everything that follows (exe 0x007fefed).
    range_renderer_.render(cmd_buf_[fi],
                           RangeRenderer::View::of(camera_, scene_ubo_ds_[fi]));

    // 3. Meshes. Which of them come before the water and which after it is for the technique to
    // say (renderStage), and how each pass is blended is another question: PhaseShield is a
    // solid unit under a blended shell. Units that are shown as icons are not in the lists.
    enum class MeshLayer { Solid, Blended, Additive };
    const auto layer_of = [](const blueprints::TechniquePass& pass) {
        switch (pass.blend) {
        case blueprints::PassBlend::Off: return MeshLayer::Solid;
        case blueprints::PassBlend::Add: return MeshLayer::Additive;
        default: return MeshLayer::Blended;
        }
    };
    auto draw_mesh_variant = [&](MeshLayer layer,
                                 blueprints::MeshBucket stage,
                                 size_t group_begin,
                                 size_t group_end) {
        const auto& groups = unit_renderer_.mesh_groups();
        const auto in_layer = [&](const MeshDrawGroup& g) {
            return g.mesh && g.instance_count > 0 && g.bucket == stage &&
                   std::any_of(g.passes.begin(), g.passes.end(),
                               [&](const auto& pass) {
                                   return layer_of(pass) == layer;
                               });
        };
        if (std::none_of(groups.begin() + static_cast<std::ptrdiff_t>(group_begin),
                         groups.begin() + static_cast<std::ptrdiff_t>(group_end),
                         in_layer))
            return;

        // Bones (1), shadows (4), sky (5), scene (6), two more textures (7).
        VkDescriptorSet fallback_ds = texture_cache_.fallback_descriptor();
        if (fallback_ds)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 0, 1, &fallback_ds, 0, nullptr);
        if (bone_ds_[fi])
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 1, 1, &bone_ds_[fi], 0, nullptr);
        VkDescriptorSet specteam_fallback =
            texture_cache_.specteam_fallback_descriptor();
        if (specteam_fallback)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 2, 1, &specteam_fallback, 0, nullptr);
        VkDescriptorSet normal_fallback =
            texture_cache_.normal_fallback_descriptor();
        if (normal_fallback)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 3, 1, &normal_fallback, 0, nullptr);
        if (shadow_ds_[fi])
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 4, 1, &shadow_ds_[fi], 0, nullptr);
        if (env_cube_ds_)
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 5, 1, &env_cube_ds_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                mesh_layout_, 6, 1, &scene_ubo_ds_[fi], 0, nullptr);

        // The bones' place and the kind of surface.
        struct MeshPushConstants {
            u32 boneBase;
            u32 bonesPerInst;
            u32 materialFamily;
            u32 materialPass;
            f32 normalOffset;
            u32 hardShadows;
        } mesh_pc{};
        static_assert(sizeof(mesh_pc) == MESH_PUSH_SIZE);

        VkPipeline bound_pipe = VK_NULL_HANDLE;
        for (size_t group_index = group_begin;
             group_index < group_end; ++group_index) {
            const auto& group = groups[group_index];
            if (!in_layer(group)) continue;

            VkDescriptorSet albedo_ds = group.texture_ds ? group.texture_ds : fallback_ds;
            if (albedo_ds)
                vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 0, 1, &albedo_ds, 0, nullptr);
            VkDescriptorSet spec_ds = group.specteam_ds ? group.specteam_ds : specteam_fallback;
            if (spec_ds)
                vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 2, 1, &spec_ds, 0, nullptr);
            VkDescriptorSet norm_ds = group.normal_ds ? group.normal_ds : normal_fallback;
            if (norm_ds)
                vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 3, 1, &norm_ds, 0, nullptr);
            VkDescriptorSet group_env_ds = env_cube_ds_;
            if (!group.mesh->environment_key.empty()) {
                auto env_it = env_cube_ds_by_name_.find(
                    group.mesh->environment_key);
                if (env_it != env_cube_ds_by_name_.end())
                    group_env_ds = env_it->second;
            }
            if (group_env_ds)
                vkCmdBindDescriptorSets(cmd_buf_[fi],
                                        VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        mesh_layout_, 5, 1, &group_env_ds, 0,
                                        nullptr);
            VkDescriptorSet lookup_ds = group.lookup_ds ? group.lookup_ds : fallback_ds;
            VkDescriptorSet secondary_ds = group.secondary_ds
                                               ? group.secondary_ds : fallback_ds;
            const VkDescriptorSet auxiliary =
                texture_cache_.auxiliary_descriptor(lookup_ds, secondary_ds);
            if (!auxiliary) continue;
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    mesh_layout_, 7, 1, &auxiliary, 0, nullptr);

            mesh_pc.boneBase = group.bone_base_offset;
            mesh_pc.bonesPerInst = group.bones_per_instance;
            mesh_pc.materialFamily = static_cast<u32>(group.material);

            VkBuffer vbufs[] = {group.mesh->vertex_buf.buffer,
                                unit_renderer_.mesh_instance_buffer()};
            VkDeviceSize buf_offsets[] = {
                0,
                static_cast<VkDeviceSize>(group.instance_offset) *
                    sizeof(MeshInstance)};
            vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 2, vbufs, buf_offsets);
            vkCmdBindIndexBuffer(cmd_buf_[fi], group.mesh->index_buf.buffer, 0,
                                 VK_INDEX_TYPE_UINT32);
            for (u32 pass = 0; pass < group.passes.size(); ++pass) {
                if (layer_of(group.passes[pass]) != layer) continue;
                const VkPipeline pass_pipe =
                    mesh_pipeline(group.passes[pass], group.material);
                if (!pass_pipe) continue;
                if (pass_pipe != bound_pipe) {
                    vkCmdBindPipeline(cmd_buf_[fi],
                                      VK_PIPELINE_BIND_POINT_GRAPHICS,
                                      pass_pipe);
                    bound_pipe = pass_pipe;
                }
                mesh_pc.materialPass = pass;
                mesh_pc.hardShadows = presentation.fidelity < 2 && !group.mesh->soft_at_medium;
                mesh_pc.normalOffset =
                    blueprints::normal_offset(group.passes[pass]);
                vkCmdPushConstants(cmd_buf_[fi], mesh_layout_,
                                   VK_SHADER_STAGE_VERTEX_BIT |
                                       VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(mesh_pc), &mesh_pc);
                cmd_draw_indexed(cmd_buf_[fi], group.mesh->index_count,
                                 group.instance_count, 0, 0, 0);
            }
        }
    };

    // By SortOrder first, and within one number solid, blended, added.
    auto draw_meshes_of = [&](blueprints::MeshBucket stage) {
        const auto& groups = unit_renderer_.mesh_groups();
        size_t begin = 0;
        while (begin < groups.size()) {
            const f32 order = groups[begin].mesh
                ? groups[begin].mesh->sort_order : 0.0f;
            size_t end = begin + 1;
            while (end < groups.size()) {
                const f32 next_order = groups[end].mesh
                    ? groups[end].mesh->sort_order : 0.0f;
                if (next_order != order) break;
                ++end;
            }
            draw_mesh_variant(MeshLayer::Solid, stage, begin, end);
            draw_mesh_variant(MeshLayer::Blended, stage, begin, end);
            draw_mesh_variant(MeshLayer::Additive, stage, begin, end);
            begin = end;
        }
    };

    // The order of the whole scene is the original's (exe 0x007ff024): meshes, the effects under
    // the water and the meshes over them; the water; and the same three again.
    draw_meshes_of(blueprints::MeshBucket::Opaque);

    // Effects under the water (SortOrder below -101), before the surface, which tints and bends
    // them (Moho 0x103c4117).
    if (particle_renderer_.draw_count() > 0)
        particle_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi, true);
    draw_meshes_of(blueprints::MeshBucket::Underwater);

    // 4. Cubes for what has no mesh.
    if (unit_renderer_.cube_instance_count() > 0 && unit_pipeline_) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          unit_pipeline_);

        if (shadow_ds_[fi]) {
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    unit_layout_, 0, 1, &shadow_ds_[fi],
                                    0, nullptr);
        }
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                unit_layout_, 1, 1, &scene_ubo_ds_[fi],
                                0, nullptr);

        VkBuffer vbufs[] = {unit_renderer_.cube_vertex_buffer(),
                            unit_renderer_.cube_instance_buffer()};
        VkDeviceSize offsets[] = {0, 0};
        vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 2, vbufs, offsets);
        vkCmdBindIndexBuffer(cmd_buf_[fi], unit_renderer_.cube_index_buffer(), 0,
                             VK_INDEX_TYPE_UINT32);
        cmd_draw_indexed(cmd_buf_[fi], unit_renderer_.cube_index_count(),
                         unit_renderer_.cube_instance_count(), 0, 0, 0);
    }

    WaterRenderer::WaterPushConstants water_pc{};
    if (water_drawn) {
        std::memcpy(water_pc.surface_color, water_renderer_.surface_color(),
                    sizeof(f32) * 3);
        water_pc.surface_color[3] = water_renderer_.sun_shininess();
        water_pc.water_params[0] = water_renderer_.color_lerp_min();
        water_pc.water_params[1] = water_renderer_.color_lerp_max();
        water_pc.water_params[2] = water_renderer_.refraction_scale();
        water_pc.water_params[3] = water_renderer_.unit_reflection();
        water_pc.reflection_map[0] = water_renderer_.sky_reflection();
        water_pc.reflection_map[1] = water_renderer_.map_width();
        water_pc.reflection_map[2] = water_renderer_.map_height();
        std::memcpy(water_pc.sun_direction, water_renderer_.sun_direction(),
                    sizeof(f32) * 3);
        const f32* water_sun = water_renderer_.sun_color();
        for (u32 i = 0; i < 3; ++i)
            water_pc.sun_color[i] =
                water_sun[i] * water_renderer_.sun_reflection();
        std::memcpy(water_pc.normal_repeat, water_renderer_.normal_repeat(),
                    sizeof(water_pc.normal_repeat));
        const f32* movement0 = water_renderer_.normal_movement(0);
        const f32* movement1 = water_renderer_.normal_movement(1);
        const f32* movement2 = water_renderer_.normal_movement(2);
        const f32* movement3 = water_renderer_.normal_movement(3);
        water_pc.normal_movement_01[0] = movement0[0];
        water_pc.normal_movement_01[1] = movement0[1];
        water_pc.normal_movement_01[2] = movement1[0];
        water_pc.normal_movement_01[3] = movement1[1];
        water_pc.normal_movement_23[0] = movement2[0];
        water_pc.normal_movement_23[1] = movement2[1];
        water_pc.normal_movement_23[2] = movement3[0];
        water_pc.normal_movement_23[3] = movement3[1];
    }
    if (high_fidelity_water) {
        // Only the alpha: where there is water at all (TWaterLayAlphaMask).
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          water_mask_pipeline_);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                water_layout_, 0, 1, &scene_ubo_ds_[fi],
                                0, nullptr);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                water_layout_, 1, 1, &water_mask_tex_ds_,
                                0, nullptr);
        vkCmdPushConstants(cmd_buf_[fi], water_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT |
                               VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, WaterRenderer::PUSH_CONSTANT_SIZE, &water_pc);
        VkBuffer mask_buffers[] = {water_renderer_.vertex_buffer()};
        VkDeviceSize mask_offsets[] = {0};
        vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 1, mask_buffers, mask_offsets);
        vkCmdBindIndexBuffer(cmd_buf_[fi], water_renderer_.index_buffer(), 0,
                             VK_INDEX_TYPE_UINT32);
        cmd_draw_indexed(cmd_buf_[fi], water_renderer_.index_count(), 1,
                         0, 0, 0);

        // The shore, exactly (TShoreline), because the mask before has only a texel for every
        // two ogrids. The depth cuts off the half above the ground.
        if (water_renderer_.shoreline_vertex_count() > 0) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              shoreline_mask_pipeline_);
            VkBuffer shoreline_buffers[] = {
                water_renderer_.shoreline_vertex_buffer()};
            VkDeviceSize shoreline_offsets[] = {0};
            vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 1, shoreline_buffers,
                                   shoreline_offsets);
            cmd_draw(cmd_buf_[fi], water_renderer_.shoreline_vertex_count(),
                      1, 0, 0);
            shoreline_draw_vertices_ =
                water_renderer_.shoreline_vertex_count();
        }

        // What is behind the surface is copied now.
        vkCmdEndRenderPass(cmd_buf_[fi]);
        VkImageMemoryBarrier scene_to_copy{};
        scene_to_copy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        scene_to_copy.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        scene_to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        scene_to_copy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        scene_to_copy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        scene_to_copy.image = scene_color_image_.image;
        scene_to_copy.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        scene_to_copy.subresourceRange.levelCount = 1;
        scene_to_copy.subresourceRange.layerCount = 1;
        scene_to_copy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        scene_to_copy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd_buf_[fi],
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &scene_to_copy);

        VkImageMemoryBarrier refraction_to_copy{};
        refraction_to_copy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        refraction_to_copy.oldLayout = water_refraction_initialized_
                                           ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_UNDEFINED;
        refraction_to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        refraction_to_copy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        refraction_to_copy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        refraction_to_copy.image = water_refraction_image_.image;
        refraction_to_copy.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        refraction_to_copy.subresourceRange.levelCount = 1;
        refraction_to_copy.subresourceRange.layerCount = 1;
        refraction_to_copy.srcAccessMask = water_refraction_initialized_
                                               ? VK_ACCESS_SHADER_READ_BIT : 0;
        refraction_to_copy.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd_buf_[fi],
                             water_refraction_initialized_
                                 ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                 : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &refraction_to_copy);
        VkImageCopy copy{};
        copy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.srcSubresource.layerCount = 1;
        copy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.dstSubresource.layerCount = 1;
        copy.extent = {window_width_, window_height_, 1};
        vkCmdCopyImage(cmd_buf_[fi], scene_color_image_.image,
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       water_refraction_image_.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        std::array<VkImageMemoryBarrier, 2> copies_to_read{};
        copies_to_read[0] = scene_to_copy;
        copies_to_read[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        copies_to_read[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        copies_to_read[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        copies_to_read[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                          VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        copies_to_read[1] = refraction_to_copy;
        copies_to_read[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        copies_to_read[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        copies_to_read[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        copies_to_read[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd_buf_[fi], VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr,
                             static_cast<u32>(copies_to_read.size()),
                             copies_to_read.data());
        water_refraction_initialized_ = true;

        if (samples_ != VK_SAMPLE_COUNT_1_BIT) {
            // The samples stay where they are, and are gone on with.
            VkMemoryBarrier samples{};
            samples.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
            samples.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            samples.dstAccessMask = samples.srcAccessMask |
                                    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            vkCmdPipelineBarrier(cmd_buf_[fi],
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                                 0, 1, &samples, 0, nullptr, 0, nullptr);
        }

        VkRenderPassBeginInfo resume{};
        resume.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        resume.renderPass = scene_resume_render_pass_;
        resume.framebuffer = scene_framebuffer_;
        resume.renderArea.extent = {window_width_, window_height_};
        vkCmdBeginRenderPass(cmd_buf_[fi], &resume,
                             VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);
    }

    // 5. The water.
    if (water_drawn) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          high_fidelity_water ? water_pipeline_ : plain_water_pipeline_);

        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                water_layout_, 0, 1, &scene_ubo_ds_[fi],
                                0, nullptr);

        vkCmdPushConstants(cmd_buf_[fi], water_layout_,
                           VK_SHADER_STAGE_VERTEX_BIT |
                               VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, WaterRenderer::PUSH_CONSTANT_SIZE, &water_pc);

        if (water_tex_ds_)
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    water_layout_, 1, 1, &water_tex_ds_, 0,
                                    nullptr);

        VkBuffer vbufs[] = {water_renderer_.vertex_buffer()};
        VkDeviceSize offsets[] = {0};
        vkCmdBindVertexBuffers(cmd_buf_[fi], 0, 1, vbufs, offsets);
        vkCmdBindIndexBuffer(cmd_buf_[fi], water_renderer_.index_buffer(), 0,
                             VK_INDEX_TYPE_UINT32);
        cmd_draw_indexed(cmd_buf_[fi], water_renderer_.index_count(), 1, 0, 0, 0);
    }

    // The map beyond the ground in play, after the water and before the brackets, the clear
    // meshes and the effects, which are seen over the black (exe 0x007ff09b).
    if (presentation.playable_boundary)
        boundary_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], camera_);

    // The brackets of the selection.
    selection_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi);

    draw_meshes_of(blueprints::MeshBucket::Transparent);

    // Beams, then particles, then trails (exe 0x0049bc85).
    beam_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi);

    // Particles
    if (particle_renderer_.draw_count() > 0) {
        particle_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi, false);
    }

    // Shields come after the effects, because the first thing of a dome is its depth, and that
    // would hide every effect inside it.
    draw_meshes_of(blueprints::MeshBucket::Shields);

    // A shot is seen by its mesh and its effects, and from afar by its mark. One that has none
    // of them is not seen, as in retail.

    // The fog comes after all of this, and before the interface (Moho 0x103c3d00).
    if (fog_enabled_ && map::has_fog(player_army_))
        vision_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi);

    // The icons of deposits, in the scene, because their alpha makes them glow.
    const auto* main_view = ui_registry
        ? ui::find_world_view(*ui_registry, "WorldCamera") : nullptr;
    if (presentation.draws_ui() && resource_icon_pipeline_ &&
        (!main_view || main_view->resources_shown()) &&
        resource_icon_glow_pipeline_ &&
        strategic_icon_renderer_.resource_quad_count() > 0) {
        strategic_icon_renderer_.render_resources(
            cmd_buf_[fi], resource_icon_pipeline_,
            resource_icon_glow_pipeline_, resource_icon_layout_, ui_view,
            water_animation_time);
    }

    if (presentation.draws_ui())
        overlay_renderer_.render_projectiles(cmd_buf_[fi], projectile_icon_pipeline_,
                                             projectile_glow_pipeline_, ui_layout_, ui_view);

    // -- The glow, and to the screen --
    if (presentation.draws_ui()) {
        command_renderer_.render(cmd_buf_[fi], vp, window_width_, window_height_, fi);
        square_renderer_.render(cmd_buf_[fi], scene_ubo_ds_[fi], fi);
    }

    // The scene is done.
    vkCmdEndRenderPass(cmd_buf_[fi]);
    gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::scene");

    // Written out as with the shadows, or what reads the scene could come too early.
    {
        VkImageMemoryBarrier scene_to_bloom{};
        scene_to_bloom.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        scene_to_bloom.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        scene_to_bloom.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        scene_to_bloom.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        scene_to_bloom.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        scene_to_bloom.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        scene_to_bloom.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        scene_to_bloom.image = scene_color_image_.image;
        scene_to_bloom.subresourceRange = {
            VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd_buf_[fi],
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &scene_to_bloom);
    }

    // Without bloom nothing has written the bright target, not even its layout, and the
    // composite's second picture counts for nothing: it gets the first again.
    VkDescriptorSet bloom_result = do_bloom ? bloom_bright_ds_ : scene_ds_;
    bloom_drawn_ = do_bloom;
    if (do_bloom) {
        if (const auto* terrain = sim.terrain())
            bloom_ = bloom_settings(terrain->lighting());
        u32 half_w = std::max(window_width_ / 2, 1u);
        u32 half_h = std::max(window_height_ / 2, 1u);

        VkViewport bloom_vp{};
        bloom_vp.width = static_cast<f32>(half_w);
        bloom_vp.height = static_cast<f32>(half_h);
        bloom_vp.maxDepth = 1.0f;
        VkRect2D bloom_sc{};
        bloom_sc.extent = {half_w, half_h};

        // The same for each picture of the glow. Without this the blurring read numbers that
        // were none.
        auto make_bloom_sampleable = [&](VkImage image) {
            make_color_attachment_sampleable(cmd_buf_[fi], image);
        };

        // What glows.
        {
            VkRenderPassBeginInfo bright_rp{};
            bright_rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bright_rp.renderPass = bloom_render_pass_;
            bright_rp.framebuffer = bloom_bright_fb_;
            bright_rp.renderArea.extent = {half_w, half_h};
            vkCmdBeginRenderPass(cmd_buf_[fi], &bright_rp, VK_SUBPASS_CONTENTS_INLINE);

            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS, bloom_bright_pipeline_);
            vkCmdSetViewport(cmd_buf_[fi], 0, 1, &bloom_vp);
            vkCmdSetScissor(cmd_buf_[fi], 0, 1, &bloom_sc);

            struct {
                f32 glow_copy_scale;
                f32 glow_copy_add;
            } bright_pc = {bloom_.glow_copy_scale, bloom_.glow_copy_add};
            vkCmdPushConstants(cmd_buf_[fi], bloom_bright_layout_,
                               VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(bright_pc), &bright_pc);
            vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    bloom_bright_layout_, 0, 1, &scene_ds_, 0, nullptr);
            cmd_draw(cmd_buf_[fi], 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd_buf_[fi]);
            make_bloom_sampleable(bloom_bright_image_.image);
        }

        // Both ways, ren_BloomBlurCount times, each round on the last one's result (Moho
        // 0x103bfcf2).
        const auto blur = [&](VkFramebuffer target, VkImage image,
                              VkDescriptorSet source, f32 dx, f32 dy) {
            VkRenderPassBeginInfo rp{};
            rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rp.renderPass = bloom_render_pass_;
            rp.framebuffer = target;
            rp.renderArea.extent = {half_w, half_h};
            vkCmdBeginRenderPass(cmd_buf_[fi], &rp, VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              bloom_blur_pipeline_);
            vkCmdSetViewport(cmd_buf_[fi], 0, 1, &bloom_vp);
            vkCmdSetScissor(cmd_buf_[fi], 0, 1, &bloom_sc);
            const f32 pc[3] = {dx, dy, bloom_.blur_scale};
            vkCmdPushConstants(cmd_buf_[fi], bloom_blur_layout_,
                               VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), pc);
            vkCmdBindDescriptorSets(cmd_buf_[fi],
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    bloom_blur_layout_, 0, 1, &source, 0,
                                    nullptr);
            cmd_draw(cmd_buf_[fi], 3, 1, 0, 0);
            vkCmdEndRenderPass(cmd_buf_[fi]);
            make_bloom_sampleable(image);
        };
        for (i32 round = 0; round < bloom_.blur_count; ++round) {
            // The later rounds write what the round before still sampled.
            if (round > 0)
                vkCmdPipelineBarrier(
                    cmd_buf_[fi], VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                    nullptr, 0, nullptr, 0, nullptr);
            blur(bloom_blur_h_fb_, bloom_blur_h_image_.image, bloom_result,
                 1.0f / static_cast<f32>(half_w), 0.0f);
            blur(bloom_blur_v_fb_, bloom_blur_v_image_.image, bloom_blur_h_ds_,
                 0.0f, 1.0f / static_cast<f32>(half_h));
            bloom_result = bloom_blur_v_ds_;
        }
        gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::bloom");
    }

    {
        PROFILE_ZONE("Render::cartographic");
        cartographic_renderer_.render_frames(
            cmd_buf_[fi],
            [&](u32 target) {
                for (const auto& v : cartographic_views_) {
                    if (v.target != target) continue;
                    auto rings = RangeRenderer::View::of(
                        *v.view->camera(), cartographic_renderer_.scene_ubo(target));
                    rings.whole_map = true;
                    range_renderer_.render(cmd_buf_[fi], rings);
                    // Retail paints this after the fog (exe 0x007d7603, 0x007d7621). Black is
                    // no darker for fog, and the fog leaves its count in the stencil.
                    if (presentation.playable_boundary)
                        boundary_renderer_.render(cmd_buf_[fi],
                                                  cartographic_renderer_.scene_ubo(target),
                                                  *v.view->camera());
                }
            },
            fog_enabled_ && map::has_fog(player_army_) ? &vision_renderer_ : nullptr);
    }
    gpu_timer_.mark(cmd_buf_[fi], fi, "GPU::minimap");

    // The screen.
    std::array<VkClearValue, 2> swap_clear{};
    swap_clear[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    swap_clear[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo swap_rp{};
    swap_rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    swap_rp.renderPass = render_pass_;
    swap_rp.framebuffer = framebuffers_[image_index];
    swap_rp.renderArea.extent = {window_width_, window_height_};
    swap_rp.clearValueCount = static_cast<u32>(swap_clear.size());
    swap_rp.pClearValues = swap_clear.data();
    vkCmdBeginRenderPass(cmd_buf_[fi], &swap_rp, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);
    vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);

    // The scene and its glow.
    if (bloom_composite_pipeline_) {
        const f32 strength = do_bloom ? 1.0f : 0.0f;
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS, bloom_composite_pipeline_);
        vkCmdPushConstants(cmd_buf_[fi], bloom_composite_layout_,
                           VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(strength), &strength);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                bloom_composite_layout_, 0, 1, &scene_ds_, 0, nullptr);
        vkCmdBindDescriptorSets(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                                bloom_composite_layout_, 1, 1, &bloom_result, 0, nullptr);
        cmd_draw(cmd_buf_[fi], 3, 1, 0, 0);
    }

    // 6. The strategic icons
    if (presentation.draws_ui() && strategic_icon_pipeline_ &&
        strategic_icon_renderer_.icon_quad_count() > 0) {
        strategic_icon_renderer_.render(cmd_buf_[fi],
                                        strategic_icon_pipeline_, ui_layout_,
                                        ui_view);
    }

    // 7. Life bars and marks
    if (presentation.draws_ui() && ui_pipeline_ &&
        overlay_renderer_.quad_count() > 0) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          ui_pipeline_);
        overlay_renderer_.render(cmd_buf_[fi], ui_layout_, ui_view);
    }

    // 7b. Lines, with or without dashes.
    if (presentation.draws_ui() && line_pipeline_ &&
        (overlay_renderer_.line_count() > 0 || overlay_renderer_.dashed_count() > 0)) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          line_pipeline_);
        overlay_renderer_.render_lines(cmd_buf_[fi], line_layout_, ui_view);
    }

    // 8. The cartographic views: retail draws them after the 3D ones, before the UI (Moho
    // 0x103c440c).
    if (!cartographic_views_.empty()) {
        for (size_t i = 0; i < cartographic_views_.size(); ++i)
            draw_cartographic_view(cmd_buf_[fi], i, *ui_registry,
                                   presentation.draws_ui(),
                                   water_animation_time);
        vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);
        vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);
    }

    // 11. The interface
    FrameMeter::lap(FrameMeter::Part::Scene);
    if (presentation.draws_ui() && ui_pipeline_ &&
        ui_renderer_.quad_count() > 0) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          ui_pipeline_);
        ui_renderer_.render(cmd_buf_[fi], ui_layout_, ui_view);
    }

    // 12. The profiler's panel, over everything
    if (presentation.draws_ui() && ui_pipeline_ &&
        profile_overlay_.quad_count() > 0) {
        vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                          ui_pipeline_);
        profile_overlay_.render(cmd_buf_[fi], ui_layout_, ui_view);
    }
    if (FrameMeter::on()) {
        if (presentation.draws_ui() && ui_pipeline_) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              ui_pipeline_);
            performance_overlay_.render(cmd_buf_[fi], ui_layout_, ui_view);
        }
        const auto [calls, triangles] = take_draw_count();
        FrameMeter::instance().drawn(calls, triangles);
    }
    FrameMeter::lap(FrameMeter::Part::Interface);

    vkCmdEndRenderPass(cmd_buf_[fi]);
    gpu_timer_.finish(cmd_buf_[fi], fi, "GPU::interface");
    vkEndCommandBuffer(cmd_buf_[fi]);

    PROFILE_ZONE("Render::submit");
    font_cache_.upload_new_glyphs();
    VkPipelineStageFlags wait_stage =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &present_semaphore_[fi];
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd_buf_[fi];
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &render_semaphore_[fi];
    submit_frame(submit, render_fence_[fi]);

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &render_semaphore_[fi];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &image_index;
    last_presented_image_ = static_cast<int>(image_index);  // for capture_frame()
    FrameMeter::lap(FrameMeter::Part::Scene);
    VkResult pres_result = vkQueuePresentKHR(graphics_queue_, &present);
    FrameMeter::lap(FrameMeter::Part::Waiting);

    if (pres_result == VK_ERROR_OUT_OF_DATE_KHR ||
        pres_result == VK_SUBOPTIMAL_KHR) {
        recreate_swapchain();
    }

    frame_index_ = (frame_index_ + 1) % FRAMES_IN_FLIGHT;
}

// -- Only the interface --

void Renderer::render_ui_only(lua_State* L, ui::UIControlRegistry* ui_registry) {
    const PresentationSwitches presentation = PresentationSwitches::current();
    render_ui_only_with_switch(L, ui_registry, presentation.draws_ui());
}

void Renderer::render_ui_only_with_switch(
    lua_State* L, ui::UIControlRegistry* ui_registry, bool draw_ui, bool in_match) {
    if (counts_draws_ != FrameMeter::on()) follow_meter();
    u32 fi = frame_index_ % FRAMES_IN_FLIGHT;
    vkWaitForFences(device_, 1, &render_fence_[fi], VK_TRUE, UINT64_MAX);

    u32 image_index = 0;
    VkResult acq_result = vkAcquireNextImageKHR(
        device_, swapchain_, UINT64_MAX, present_semaphore_[fi],
        VK_NULL_HANDLE, &image_index);
    if (acq_result == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain();
        return;
    }
    vkResetFences(device_, 1, &render_fence_[fi]);

    ui_renderer_.set_frame_index(fi);

    // Textures that have arrived, before anything is drawn with them.
    texture_cache_.flush_uploads(4);

    vkResetCommandBuffer(cmd_buf_[fi], 0);
    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd_buf_[fi], &begin_info);

    // The time since the last frame, for the films and for the scripts: a menu that got a
    // sixtieth of a second each time ran twice as fast on a screen of 120.
    f64 frame_dt = 0.0;
    if (ui_registry) {
        const f64 now = core::app_clock_seconds();
        frame_dt = (last_shown_ > 0.0) ? now - last_shown_ : 0.0;
        last_shown_ = now;
        for (auto& ctrl_ptr : ui_registry->all()) {
            if (!ctrl_ptr || ctrl_ptr->destroyed()) continue;
            // At the film's own speed.
            if (ctrl_ptr->movie_playing() && ctrl_ptr->video_decoder()) {
                auto* dec = ctrl_ptr->video_decoder();
                if (dec->is_open() && dec->advance(frame_dt)) {
                    ctrl_ptr->set_video_needs_upload(true);
                }
            }
        }
    }

    // The screen's pass and not the scene's: a colour and a depth.
    std::array<VkClearValue, 2> clear{};
    clear[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clear[1].depthStencil = {1.0f, 0};

    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = render_pass_;
    rp.framebuffer = framebuffers_[image_index];
    rp.renderArea.extent = {window_width_, window_height_};
    rp.clearValueCount = static_cast<u32>(clear.size());
    rp.pClearValues = clear.data();
    vkCmdBeginRenderPass(cmd_buf_[fi], &rp, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{};
    viewport.width = static_cast<f32>(window_width_);
    viewport.height = static_cast<f32>(window_height_);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd_buf_[fi], 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.extent = {window_width_, window_height_};
    vkCmdSetScissor(cmd_buf_[fi], 0, 1, &scissor);

    // Input, and OnFrame.
    if (ui_registry && L) {
        ui_dispatch_.run_frame(L, *ui_registry, frame_dt);
    }

    // Without a Lua state nothing new is made, but what is there is drawn: the loading screen
    // has made its own.
    if (ui_registry && L) {
        const auto lay_out = [&] {
            ui_renderer_.update(L, *ui_registry, texture_cache_, font_cache_,
                                window_width_, window_height_,
                                static_cast<f32>(ui_dispatch_.mouse_x()),
                                static_cast<f32>(ui_dispatch_.mouse_y()));
        };
        lay_out();
        // A screen appears with all of its pictures, as in retail, which reads each when the
        // control is made. Only a match has something to lose by waiting. The copies go to the
        // queue before this frame.
        if (!in_match && texture_cache_.finish_loads()) lay_out();
    }

    {
        // In points, and enlarged when it is drawn, see render().
        u32 ui_w = window_width_;
        u32 ui_h = window_height_;
        f32 pixel_scale = 1.0f;
        f32 lw = ui_renderer_.layout_width();
        f32 lh = ui_renderer_.layout_height();
        if (lw > 0.0f && lh > 0.0f) {
            ui_w = static_cast<u32>(lw + 0.5f);
            ui_h = static_cast<u32>(lh + 0.5f);
        } else {
            ui_w = ui_width();
            ui_h = ui_height();
        }
        if (ui_scale_override_ > 0.0f) {
            pixel_scale = ui_scale_override_;
        } else if (ui_w > 0) {
            pixel_scale = static_cast<f32>(window_width_) /
                          static_cast<f32>(ui_w);
        }
        font_cache_.set_render_scale(pixel_scale);

        UIViewport ui_view{ui_w, ui_h, pixel_scale};

        if (draw_ui && ui_pipeline_ && ui_renderer_.quad_count() > 0) {
            vkCmdBindPipeline(cmd_buf_[fi], VK_PIPELINE_BIND_POINT_GRAPHICS,
                              ui_pipeline_);
            ui_renderer_.render(cmd_buf_[fi], ui_layout_, ui_view);
        }
    }

    vkCmdEndRenderPass(cmd_buf_[fi]);
    vkEndCommandBuffer(cmd_buf_[fi]);

    font_cache_.upload_new_glyphs();
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &present_semaphore_[fi];
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd_buf_[fi];
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &render_semaphore_[fi];
    submit_frame(submit, render_fence_[fi]);

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &render_semaphore_[fi];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &image_index;
    last_presented_image_ = static_cast<int>(image_index);  // for capture_frame()
    VkResult pres_result = vkQueuePresentKHR(graphics_queue_, &present);

    if (pres_result == VK_ERROR_OUT_OF_DATE_KHR ||
        pres_result == VK_SUBOPTIMAL_KHR) {
        recreate_swapchain();
    }

    // A semaphore could still be in use otherwise. Slow, but only menus come this way.
    vkQueueWaitIdle(graphics_queue_);

    frame_index_ = (frame_index_ + 1) % FRAMES_IN_FLIGHT;
}

void Renderer::init_ui_caches(vfs::VirtualFileSystem* vfs) {
    // Without files is fine, too: the setup screen begins without any and has its own font.
    // When this is called again with the game's files the caches get to know them and keep all
    // they have.
    if (caches_initialized_) {
        if (vfs != nullptr) {
            texture_cache_.set_vfs(vfs);
            font_cache_.set_vfs(vfs);
            spdlog::info("ui caches: rebound to the mounted VFS");
        }
        return;
    }
    texture_cache_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                        texture_ds_layout_, texture_sampler_, vfs,
                        mesh_auxiliary_ds_layout_, water_clamp_sampler_);
    font_cache_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                     texture_ds_layout_, water_clamp_sampler_, vfs);
    caches_initialized_ = true;
    spdlog::info("UI caches initialized (texture + font)");
}

void Renderer::load_splash(const std::string& path) {
    if (splash_tried_ || !initialized_) return;
    splash_tried_ = true;              // one attempt, success or not

    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (!read_png(path, rgba, w, h)) {
        spdlog::info("boot splash not loaded from {} — loading screen will be "
                     "text only", path);
        return;
    }
    if (!caches_initialized_) {
        // Too early; without this line it would look like a broken file.
        spdlog::warn("load_splash called before init_ui_caches — no texture "
                     "cache yet, so the splash cannot be uploaded");
        splash_tried_ = false;      // let a correctly-ordered call retry
        return;
    }
    splash_ = texture_cache_.upload_rgba("__osc_boot_splash", rgba.data(), w, h);
    if (!splash_) {
        spdlog::warn("boot splash decoded ({}x{}) but the upload failed", w, h);
        return;
    }
    splash_w_ = w;
    splash_h_ = h;
    spdlog::info("boot splash loaded: {}x{} from {}", w, h, path);
}

void Renderer::begin_ui_overlay() {
    const u32 fi = frame_index_ % FRAMES_IN_FLIGHT;
    // Its last frame may still be drawing from the buffer about to be written.
    vkWaitForFences(device_, 1, &render_fence_[fi], VK_TRUE, UINT64_MAX);
    ui_renderer_.set_frame_index(fi);
}

void Renderer::present_loading_frame(const char* message) {
    if (!initialized_) return;

    // Or the system would call the program unresponsive.
    glfwPollEvents();

    // For the frame that render_ui_only() is about to draw, or the letters would go into the
    // other buffer.
    begin_ui_overlay();

    // Letters only when there is a font. Until then it is a black window.
    if (caches_initialized_ && message && *message) {
        // First of all, because a new scale throws away the letters that are there, and the
        // text would not be seen.
        f32 scale = 1.0f;
        if (ui_scale_override_ > 0.0f) scale = ui_scale_override_;
        else if (ui_width() > 0)
            scale = static_cast<f32>(window_width_) /
                    static_cast<f32>(ui_width());
        font_cache_.set_render_scale(scale);

        const i32 kPointSize = 28;   // readable at a glance on a 1600x900 layout
        FontAtlas* atlas = font_cache_.get("Arial", kPointSize);
        if (atlas) {
            const f32 white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            // Two lines.
            const std::vector<std::string> lines{"Loading", message};

            // Half of its pixels in points, so that on a Retina screen each pixel is one of the
            // screen. If it looks too small the layout is wrong and not this.
            OverlayImage splash{};
            if (splash_) {
                splash.descriptor_set = texture_cache_.clamped_descriptor(*splash_);
                splash.width = static_cast<f32>(splash_w_) * 0.5f;
                splash.height = static_cast<f32>(splash_h_) * 0.5f;
                splash.gap_below = 16.0f;
            }

            ui_renderer_.build_text_overlay(
                *atlas, lines,
                static_cast<f32>(ui_width()) * 0.5f,
                static_cast<f32>(ui_height()) * 0.5f,
                white, ui_width(), ui_height(), kPointSize,
                splash_ ? &splash : nullptr);
        }
    }

    // With nulls it draws only what was made above.
    render_ui_only(nullptr, nullptr);

}

static constexpr const char* kShellFrameKey = "__osc_shell_frame";

bool Renderer::present_shell_frame(const unsigned char* rgba, int width,
                                   int height) {
    if (!initialized_ || rgba == nullptr || width <= 0 || height <= 0) {
        return false;
    }

    glfwPollEvents();

    begin_ui_overlay();

    // Without files, because there are none yet.
    if (!caches_initialized_) init_ui_caches(nullptr);

    const u32 w = static_cast<u32>(width);
    const u32 h = static_cast<u32>(height);

    // One name for all of them, or each would take a set of its own.
    if (shell_frame_tex_ == nullptr ||
        !texture_cache_.update_rgba(shell_frame_tex_, rgba, w, h)) {
        shell_frame_tex_ = texture_cache_.upload_rgba(kShellFrameKey, rgba, w, h);
    }
    if (shell_frame_tex_ == nullptr) {
        spdlog::warn("present_shell_frame: {}x{} upload failed", w, h);
        return false;
    }

    // Before it is drawn.
    texture_cache_.flush_uploads();

    OverlayImage image{};
    image.descriptor_set = texture_cache_.clamped_descriptor(*shell_frame_tex_);
    image.width = static_cast<f32>(w);
    image.height = static_cast<f32>(h);

    ui_renderer_.build_image_overlay(image, w, h);
    render_ui_only(nullptr, nullptr);
    return true;
}

void Renderer::reset_after_setup_shell() {
    // 1. The size of the interface, which the setup screen has changed.
    ui_renderer_.reset_layout();

    // 2. Its picture, 23 MB on a large screen.
    if (shell_frame_tex_) {
        vkDeviceWaitIdle(device_);
        texture_cache_.release(kShellFrameKey);
        shell_frame_tex_ = nullptr;
    }

    spdlog::debug("renderer: reset setup-shell state (layout, frame texture)");
}

std::string Renderer::chip_name() const {
    if (!physical_device_) return {};
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical_device_, &properties);
    return properties.deviceName;
}

std::vector<std::string> Renderer::picture_facts() const {
    const auto options = PresentationSwitches::current();
    const auto on = [](const char* what, bool is) {
        return fmt::format("{} {}", what, is ? "on" : "off");
    };
    std::vector<std::string> facts{fmt::format("{} x {}", window_width_, window_height_)};
    if (const int rate = hidden_window() ? 0 : refresh_rate(window_))
        facts.push_back(fmt::format("{} Hz", rate));
    facts.push_back(on("vertical sync", !hidden_window() && vertical_sync_));
    facts.push_back(options.render_shadows ? fmt::format("shadows {}", shadow_map_size_) : "shadows off");
    if (samples_ != VK_SAMPLE_COUNT_1_BIT)
        facts.push_back(fmt::format("{} samples a pixel", static_cast<u32>(samples_)));
    constexpr const char* STEPS[] = {"low", "medium", "high"};
    facts.push_back(fmt::format("fidelity {}", STEPS[options.fidelity]));
    facts.push_back(fmt::format("textures {}", STEPS[2 - std::min(options.left_out_levels, 2u)]));
    facts.push_back(on("bloom", options.bloom));
    return facts;
}

void Renderer::follow_meter() {
    counts_draws_ = FrameMeter::on();
    count_draws(counts_draws_);
    if (!counts_draws_) performance_overlay_.closed();
}

Renderer::GpuMemory Renderer::gpu_memory() const {
    if (!allocator_) return {};
    VmaTotalStatistics statistics{};
    vmaCalculateStatistics(allocator_, &statistics);
    const auto& total = statistics.total.statistics;
    return {total.allocationCount, total.allocationBytes};
}

bool Renderer::capture_frame(std::vector<u8>& out, u32& width, u32& height) {
    if (last_presented_image_ < 0 ||
        static_cast<size_t>(last_presented_image_) >= swapchain_images_.size()) {
        spdlog::warn("capture_frame: nothing presented yet");
        return false;
    }

    // Nothing may be drawing into the picture that is read here.
    vkDeviceWaitIdle(device_);

    VkImage src = swapchain_images_[static_cast<size_t>(last_presented_image_)];
    const u32 w = window_width_, h = window_height_;
    const VkDeviceSize bytes = VkDeviceSize(w) * h * 4;

    // In memory that the processor can read.
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_CPU_ONLY;
    ai.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

    AllocatedBuffer dst{};
    VmaAllocationInfo dst_info{};
    if (vmaCreateBuffer(allocator_, &bi, &ai, &dst.buffer, &dst.allocation,
                        &dst_info) != VK_SUCCESS) {
        spdlog::error("capture_frame: staging buffer allocation failed");
        return false;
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

    // The picture's layout is changed for the copy and changed back, or the screen would show
    // rubbish.
    auto barrier = [&](VkImageLayout from, VkImageLayout to,
                       VkAccessFlags src_access, VkAccessFlags dst_access) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = src;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.srcAccessMask = src_access;
        b.dstAccessMask = dst_access;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &b);
    };

    barrier(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_MEMORY_READ_BIT, VK_ACCESS_TRANSFER_READ_BIT);

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           dst.buffer, 1, &region);

    barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT);

    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vkQueueSubmit(graphics_queue_, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphics_queue_);
    vkFreeCommandBuffers(device_, cmd_pool_, 1, &cmd);

    out.resize(bytes);
    const u8* mapped = static_cast<const u8*>(dst_info.pMappedData);
    if (!mapped) {
        spdlog::error("capture_frame: staging buffer was not mapped");
        vmaDestroyBuffer(allocator_, dst.buffer, dst.allocation);
        return false;
    }

    // The screen's order is mostly BGRA. RGBA for everybody from here on.
    const bool bgra = (swapchain_format_ == VK_FORMAT_B8G8R8A8_UNORM ||
                       swapchain_format_ == VK_FORMAT_B8G8R8A8_SRGB);
    for (VkDeviceSize i = 0; i < bytes; i += 4) {
        out[i + 0] = bgra ? mapped[i + 2] : mapped[i + 0];
        out[i + 1] = mapped[i + 1];
        out[i + 2] = bgra ? mapped[i + 0] : mapped[i + 2];
        out[i + 3] = 255;  // alpha is undefined after present; pin it
    }

    vmaDestroyBuffer(allocator_, dst.buffer, dst.allocation);
    width = w;
    height = h;
    return true;
}

bool Renderer::should_close() const {
    return window_ && glfwWindowShouldClose(window_);
}

bool Renderer::is_key_pressed(int glfw_key) const {
    return window_ && glfwGetKey(window_, glfw_key) == GLFW_PRESS;
}

void Renderer::set_window_title(const char* title) {
    if (window_) glfwSetWindowTitle(window_, title);
}

bool Renderer::is_mouse_pressed(int glfw_button) const {
    return window_ && glfwGetMouseButton(window_, glfw_button) == GLFW_PRESS;
}

void Renderer::pace_frame(f32 at_least_ms) {
    using namespace std::chrono;
    // Retail waits with vertical sync too (exe 0x0091066a), when its hundred frames a second
    // were more than a screen showed. The screen sets the pace here.
    if (!hidden_window() && !vertical_sync_ && last_poll_ != steady_clock::time_point{})
        std::this_thread::sleep_until(
            last_poll_ + duration_cast<steady_clock::duration>(
                             duration<f32, std::milli>(std::clamp(at_least_ms, 0.0f, 100.0f))));
    last_poll_ = steady_clock::now();
}

void Renderer::poll_events(f64 dt, f64 match_dt) {
    if (!window_) return;
    pace_frame(PresentationSwitches::current().frame_time_clamp);
    ui_dispatch_.advance_input_time(dt);
    glfwPollEvents();

    // Not every driver says when a swapchain no longer fits its window.
    int fb_w = 0, fb_h = 0;
    glfwGetFramebufferSize(window_, &fb_w, &fb_h);
    const PresentationSwitches options = PresentationSwitches::current();
    const bool sync_changed = !hidden_window() && options.vertical_sync != vertical_sync_;
    if (swapchain_ && fb_w > 0 && fb_h > 0 &&
        (static_cast<u32>(fb_w) != asked_width_ ||
         static_cast<u32>(fb_h) != asked_height_ || sync_changed)) {
        vertical_sync_ = hidden_window() || options.vertical_sync;
        recreate_swapchain();
        if (sync_changed)
            spdlog::info("Vertical sync is {} now", vertical_sync_ ? "on" : "off");
    }

    if (const auto samples = sample_count(physical_device_, options.samples);
        swapchain_ && samples != samples_)
        change_samples(samples);

    const u32 shadow_size = std::min(options.shadow_size, most_shadow_map_size_);
    if (swapchain_ && shadow_size != shadow_map_size_) {
        vkDeviceWaitIdle(device_);
        destroy_shadow_maps();
        shadow_map_size_ = shadow_size;
        create_shadow_maps();
    }

    follow_texture_detail();

    // No key is asked for here, not even Esc: all of them go through the interface.

    // Only in full screen, never in a window: there the pointer goes on past the edge, and the
    // map would be off for as long as it is elsewhere on the desktop. A window nobody sees has
    // no pointer at all, and only a stage pushes its sides.
    if (!hidden_window()) {
        ScreenSide side;
        pointer_in_full_screen(window_, options.clip_cursor, side);
        ui_dispatch_.push_screen_side(side.x, side.y);
    }

    camera_.set_viewport(static_cast<f32>(window_width_), static_cast<f32>(window_height_));
    camera_.frame(static_cast<f32>(dt), static_cast<f32>(match_dt));
}

void Renderer::follow_texture_detail() {
    const u32 left_out = PresentationSwitches::current().left_out_levels;
    if (left_out == texture_cache_.left_out()) return;
    vkDeviceWaitIdle(device_);
    texture_cache_.set_left_out(left_out);
}

void Renderer::recreate_swapchain() {
    // Made small, there is nothing to draw to.
    int w = 0, h = 0;
    glfwGetFramebufferSize(window_, &w, &h);
    while (w == 0 || h == 0) {
        glfwGetFramebufferSize(window_, &w, &h);
        glfwWaitEvents();
    }
    measure_content_scale(); // the window may be on another screen now

    vkDeviceWaitIdle(device_);
    font_cache_.free_retired_atlases();

    // All pictures as large as the window are made anew. The pipelines stay, because the passes
    // are of the same kind.
    vision_renderer_.destroy(device_, allocator_);
    range_renderer_.destroy();
    boundary_renderer_.destroy();
    sky_renderer_.destroy();
    square_renderer_.destroy();
    cartographic_renderer_.destroy();
    destroy_terrain_normal_resources();
    destroy_bloom_resources();

    for (auto fb : framebuffers_)
        vkDestroyFramebuffer(device_, fb, nullptr);
    framebuffers_.clear();

    vkDestroyImageView(device_, depth_image_.view, nullptr);
    vmaDestroyImage(allocator_, depth_image_.image, depth_image_.allocation);

    for (auto iv : swapchain_image_views_)
        vkDestroyImageView(device_, iv, nullptr);

    // Needed below.
    VkSwapchainKHR old_sc = swapchain_;

    if (!create_swapchain(static_cast<u32>(w), static_cast<u32>(h))) {
        spdlog::error("recreate_swapchain: create_swapchain failed");
        swapchain_ = VK_NULL_HANDLE;
        return;
    }

    // Only now.
    if (old_sc != VK_NULL_HANDLE)
        vkDestroySwapchainKHR(device_, old_sc, nullptr);
    create_depth_image();
    create_framebuffers();

    create_bloom_resources();
    create_terrain_normal_resources();
    create_bloom_pipelines();
    vision_renderer_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                          scene_render_pass_, scene_ubo_ds_layout_);
    range_renderer_.init(device_, allocator_, cmd_pool_, graphics_queue_,
                         scene_render_pass_, scene_ubo_ds_layout_);
    boundary_renderer_.init(device_, scene_render_pass_, scene_ubo_ds_layout_);
    sky_renderer_.init(device_, scene_render_pass_, scene_ubo_ds_layout_, texture_ds_layout_);
    square_renderer_.init(device_, allocator_, scene_render_pass_, scene_ubo_ds_layout_);
    init_cartographic();
}

std::string Renderer::mesh_material_census() const {
    std::map<std::string, u32> counts;
    for (const auto& group : unit_renderer_.mesh_groups()) {
        if (!group.mesh || group.instance_count == 0) continue;
        const std::string key = group.mesh->shader_name.empty()
                                    ? "<unnamed>" : group.mesh->shader_name;
        counts[key] += group.instance_count;
    }
    std::ostringstream out;
    bool first = true;
    for (const auto& [name, count] : counts) {
        if (!first) out << ',';
        first = false;
        out << name << ':' << count;
    }
    return out.str();
}

u32 Renderer::unimplemented_mesh_instance_count() const {
    u32 count = 0;
    for (const auto& group : unit_renderer_.mesh_groups()) {
        if (group.mesh && group.instance_count > 0 &&
            !blueprints::material_family_is_implemented(group.material))
            count += group.instance_count;
    }
    return count;
}

Renderer::MeshPassState Renderer::mesh_pass_state(
    const blueprints::TechniquePass& pass) {
    return {pass.blend, pass.color_write, pass.depth, pass.cull,
            pass.depth_bias};
}

VkPipeline Renderer::mesh_pipeline(const blueprints::TechniquePass& pass) const {
    const auto found = mesh_pipelines_.find(mesh_pass_state(pass));
    return found == mesh_pipelines_.end() ? VK_NULL_HANDLE : found->second;
}

VkPipeline Renderer::mesh_pipeline(const blueprints::TechniquePass& pass,
                                   blueprints::MeshMaterial family) const {
    const auto found = family_pipelines_.find({mesh_pass_state(pass), family});
    return found == family_pipelines_.end() ? mesh_pipeline(pass) : found->second;
}

void Renderer::change_samples(VkSampleCountFlagBits samples) {
    samples_ = samples;
    recreate_swapchain();
    destroy_pipelines();
    create_pipelines();
    command_renderer_.destroy(device_, allocator_);
    command_renderer_.init(device_, allocator_, scene_render_pass_, texture_ds_layout_);
    beam_renderer_.destroy(device_, allocator_);
    beam_renderer_.init(device_, allocator_, scene_render_pass_,
                        texture_ds_layout_, scene_ubo_ds_layout_);
    selection_renderer_.destroy(device_, allocator_);
    selection_renderer_.init(device_, allocator_, scene_render_pass_, texture_ds_layout_,
                             scene_ubo_ds_layout_, water_clamp_sampler_);
    particle_renderer_.destroy(device_, allocator_);
    particle_renderer_.init(device_, allocator_, scene_render_pass_, texture_ds_layout_,
                            scene_ubo_ds_layout_, texture_sampler_);
    spdlog::info("Anti-aliasing: {} samples a pixel", static_cast<u32>(samples_));
}

void Renderer::destroy_pipelines() {
    vkDestroyPipeline(device_, terrain_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, terrain_layout_, nullptr);
    vkDestroyPipeline(device_, terrain_normal_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, terrain_normal_layout_, nullptr);
    vkDestroyPipeline(device_, terrain_normal_decal_pipeline_, nullptr);
    vkDestroyPipeline(device_, terrain_normal_decal_alpha_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, terrain_normal_decal_layout_, nullptr);
    vkDestroyPipeline(device_, terrain_normal_basis_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, terrain_normal_basis_layout_, nullptr);
    vkDestroyPipeline(device_, unit_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, unit_layout_, nullptr);
    if (water_pipeline_)
        vkDestroyPipeline(device_, water_pipeline_, nullptr);
    if (plain_water_pipeline_)
        vkDestroyPipeline(device_, plain_water_pipeline_, nullptr);
    if (water_mask_pipeline_)
        vkDestroyPipeline(device_, water_mask_pipeline_, nullptr);
    if (shoreline_mask_pipeline_)
        vkDestroyPipeline(device_, shoreline_mask_pipeline_, nullptr);
    if (water_layout_)
        vkDestroyPipelineLayout(device_, water_layout_, nullptr);
    for (const auto& [state, pipeline] : mesh_pipelines_)
        if (pipeline) vkDestroyPipeline(device_, pipeline, nullptr);
    mesh_pipelines_.clear();
    for (const auto& [state, pipeline] : family_pipelines_)
        if (pipeline) vkDestroyPipeline(device_, pipeline, nullptr);
    family_pipelines_.clear();
    vkDestroyPipelineLayout(device_, mesh_layout_, nullptr);
    vkDestroyPipeline(device_, decal_pipeline_, nullptr);
    vkDestroyPipeline(device_, decal_water_albedo_pipeline_, nullptr);
    vkDestroyPipeline(device_, decal_glow_pipeline_, nullptr);
    vkDestroyPipeline(device_, decal_glow_mask_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, decal_layout_, nullptr);
    if (ui_pipeline_) vkDestroyPipeline(device_, ui_pipeline_, nullptr);
    if (ui_layout_) vkDestroyPipelineLayout(device_, ui_layout_, nullptr);
    if (strategic_icon_pipeline_)
        vkDestroyPipeline(device_, strategic_icon_pipeline_, nullptr);
    if (strategic_icon_layout_)
        vkDestroyPipelineLayout(device_, strategic_icon_layout_, nullptr);
    if (resource_icon_pipeline_)
        vkDestroyPipeline(device_, resource_icon_pipeline_, nullptr);
    if (resource_icon_screen_pipeline_)
        vkDestroyPipeline(device_, resource_icon_screen_pipeline_, nullptr);
    if (projectile_icon_pipeline_)
        vkDestroyPipeline(device_, projectile_icon_pipeline_, nullptr);
    if (projectile_glow_pipeline_)
        vkDestroyPipeline(device_, projectile_glow_pipeline_, nullptr);
    if (resource_icon_glow_pipeline_)
        vkDestroyPipeline(device_, resource_icon_glow_pipeline_, nullptr);
    if (resource_icon_layout_)
        vkDestroyPipelineLayout(device_, resource_icon_layout_, nullptr);
    if (line_pipeline_) vkDestroyPipeline(device_, line_pipeline_, nullptr);
    if (line_layout_) vkDestroyPipelineLayout(device_, line_layout_, nullptr);
    // These two are asked for before they are made.
    mesh_layout_ = VK_NULL_HANDLE;
    resource_icon_layout_ = VK_NULL_HANDLE;
}

void Renderer::shutdown() {
    if (!initialized_) return;

    vkDeviceWaitIdle(device_);

    gpu_timer_.destroy(device_);
    // They belong to the scene's pass.
    vision_renderer_.destroy(device_, allocator_);
    range_renderer_.destroy();
    boundary_renderer_.destroy();
    sky_renderer_.destroy();
    sky_renderer_.clear_map(allocator_);
    square_renderer_.destroy();
    cartographic_renderer_.destroy();

    // While its layout and its sampler are still there.
    destroy_terrain_normal_resources();

    // First, because it refers to pictures of the texture cache.
    if (terrain_tex_ds_pool_)
        vkDestroyDescriptorPool(device_, terrain_tex_ds_pool_, nullptr);
    if (terrain_tex_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, terrain_tex_ds_layout_, nullptr);
    if (water_tex_ds_pool_)
        vkDestroyDescriptorPool(device_, water_tex_ds_pool_, nullptr);
    if (water_tex_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, water_tex_ds_layout_, nullptr);

    // The other classes
    terrain_mesh_.destroy(device_, allocator_);
    unit_renderer_.destroy(device_, allocator_);
    water_renderer_.destroy(device_, allocator_);
    ui_renderer_.destroy(device_, allocator_);
    overlay_renderer_.destroy(device_, allocator_);
    command_renderer_.destroy(device_, allocator_);
    particle_renderer_.destroy(device_, allocator_);
    beam_renderer_.destroy(device_, allocator_);
    selection_renderer_.destroy(device_, allocator_);
    for (auto& brackets : cartographic_selection_)
        brackets.destroy(device_, allocator_);
    strategic_icon_renderer_.destroy(device_, allocator_);
    profile_overlay_.destroy(device_, allocator_);
    performance_overlay_.destroy();
    font_cache_.destroy(device_, allocator_);
    mesh_cache_.destroy(device_, allocator_);
    texture_cache_.destroy(device_, allocator_);

    // The bones
    if (bone_ds_pool_)
        vkDestroyDescriptorPool(device_, bone_ds_pool_, nullptr);
    if (bone_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, bone_ds_layout_, nullptr);

    // The scene's block
    if (scene_ubo_ds_pool_)
        vkDestroyDescriptorPool(device_, scene_ubo_ds_pool_, nullptr);
    if (scene_ubo_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, scene_ubo_ds_layout_, nullptr);
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        if (scene_ubo_buf_[i].buffer)
            vmaDestroyBuffer(allocator_, scene_ubo_buf_[i].buffer,
                             scene_ubo_buf_[i].allocation);
        if (reflection_scene_ubo_buf_[i].buffer)
            vmaDestroyBuffer(allocator_, reflection_scene_ubo_buf_[i].buffer,
                             reflection_scene_ubo_buf_[i].allocation);
    }

    if (texture_sampler_) vkDestroySampler(device_, texture_sampler_, nullptr);
    if (water_clamp_sampler_)
        vkDestroySampler(device_, water_clamp_sampler_, nullptr);
    if (water_point_sampler_)
        vkDestroySampler(device_, water_point_sampler_, nullptr);
    if (icon_point_sampler_)
        vkDestroySampler(device_, icon_point_sampler_, nullptr);
    if (texture_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, texture_ds_layout_, nullptr);
    if (mesh_auxiliary_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, mesh_auxiliary_ds_layout_, nullptr);

    if (shadow_ds_pool_)
        vkDestroyDescriptorPool(device_, shadow_ds_pool_, nullptr);
    if (shadow_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, shadow_ds_layout_, nullptr);
    if (shadow_blur_ds_pool_)
        vkDestroyDescriptorPool(device_, shadow_blur_ds_pool_, nullptr);
    if (shadow_blur_ds_layout_)
        vkDestroyDescriptorSetLayout(device_, shadow_blur_ds_layout_, nullptr);
    vkDestroyPipeline(device_, shadow_terrain_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, shadow_terrain_layout_, nullptr);
    vkDestroyPipeline(device_, shadow_mesh_pipeline_, nullptr);
    vkDestroyPipeline(device_, shadow_solid_mesh_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, shadow_mesh_layout_, nullptr);
    vkDestroyPipeline(device_, shadow_unit_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, shadow_unit_layout_, nullptr);
    vkDestroyPipeline(device_, shadow_blur_pipeline_, nullptr);
    vkDestroyPipelineLayout(device_, shadow_blur_layout_, nullptr);
    destroy_shadow_maps();
    vkDestroyRenderPass(device_, shadow_render_pass_, nullptr);
    vkDestroyRenderPass(device_, shadow_blur_render_pass_, nullptr);
    if (shadow_sampler_) vkDestroySampler(device_, shadow_sampler_, nullptr);
    if (shadow_mask_point_sampler_)
        vkDestroySampler(device_, shadow_mask_point_sampler_, nullptr);
    if (shadow_mask_linear_sampler_)
        vkDestroySampler(device_, shadow_mask_linear_sampler_, nullptr);
    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        if (light_ubo_[i].buffer)
            vmaDestroyBuffer(allocator_, light_ubo_[i].buffer, light_ubo_[i].allocation);
    }

    destroy_bloom_resources();

    destroy_pipelines();

    for (u32 i = 0; i < FRAMES_IN_FLIGHT; ++i) {
        vkDestroyFence(device_, render_fence_[i], nullptr);
        vkDestroySemaphore(device_, present_semaphore_[i], nullptr);
        vkDestroySemaphore(device_, render_semaphore_[i], nullptr);
    }

    vkDestroyCommandPool(device_, cmd_pool_, nullptr);

    for (auto fb : framebuffers_)
        vkDestroyFramebuffer(device_, fb, nullptr);

    vkDestroyRenderPass(device_, render_pass_, nullptr);

    vkDestroyImageView(device_, depth_image_.view, nullptr);
    vmaDestroyImage(allocator_, depth_image_.image, depth_image_.allocation);

    for (auto iv : swapchain_image_views_)
        vkDestroyImageView(device_, iv, nullptr);

    vkDestroySwapchainKHR(device_, swapchain_, nullptr);

    if (const GpuMemory left = gpu_memory(); left.allocations)
        spdlog::warn("Renderer: {} GPU allocations, {} KB, were never freed",
                     left.allocations, left.bytes / 1024);
    vmaDestroyAllocator(allocator_);

    end_pipeline_validation(device_);
    vkDestroyDevice(device_, nullptr);
    vkDestroySurfaceKHR(instance_, surface_, nullptr);

    if (debug_messenger_ != VK_NULL_HANDLE) {
        vkb::destroy_debug_utils_messenger(instance_, debug_messenger_);
    }
    vkDestroyInstance(instance_, nullptr);

    glfwDestroyWindow(window_);
    glfwTerminate();

    initialized_ = false;
    spdlog::info("Renderer shut down");
}

} // namespace osc::renderer
