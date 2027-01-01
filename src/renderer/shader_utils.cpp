#include "renderer/shader_utils.hpp"
#include "renderer/pipeline_validation.hpp"

#include <shaderc/shaderc.hpp>
#include <spdlog/spdlog.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace osc::renderer {

namespace {
/// One for as long as the program runs. When the last compiler goes, glslang forgets its tables
/// of the built-in names, and to fill them again for each pipeline was three quarters of the
/// time to open the window.
const shaderc::Compiler& glsl_compiler() {
    static const auto* compiler = new shaderc::Compiler;
    return *compiler;
}

/// What has been translated already. The pipelines are made again when the window changes its size
/// or the player the number of samples, and translating is most of the time that takes.
std::unordered_map<std::string, std::vector<uint32_t>>& translated() {
    static std::unordered_map<std::string, std::vector<uint32_t>> programs;
    return programs;
}

bool translate(const char* source, const char* name, bool is_vertex,
               std::vector<uint32_t>& program) {
    const shaderc::Compiler& compiler = glsl_compiler();
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan,
                                shaderc_env_version_vulkan_1_0);
    // Not optimized under AddressSanitizer, which would stop at a harmless reading fault within
    // SPIRV-Tools.
#if defined(__SANITIZE_ADDRESS__) || defined(OSC_SANITIZERS)
    options.SetOptimizationLevel(shaderc_optimization_level_zero);
#else
    options.SetOptimizationLevel(shaderc_optimization_level_performance);
#endif

    auto kind = is_vertex ? shaderc_vertex_shader : shaderc_fragment_shader;
    auto result = compiler.CompileGlslToSpv(source, kind, name, options);

    if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
        spdlog::error("Shader compile error ({}): {}", name,
                      result.GetErrorMessage());
        return false;
    }

    program.assign(result.begin(), result.end());
    return true;
}
} // namespace

VkShaderModule compile_glsl(VkDevice device, const char* source,
                            const char* name, bool is_vertex) {
    std::vector<uint32_t>& program = translated()[(is_vertex ? "v" : "f") + std::string(source)];
    if (program.empty() && !translate(source, name, is_vertex, program)) return VK_NULL_HANDLE;

    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = program.size() * sizeof(uint32_t);
    ci.pCode = program.data();

    VkShaderModule mod = VK_NULL_HANDLE;
    if (checked_shader_module(device, &ci, nullptr, &mod, name) != VK_SUCCESS) {
        spdlog::error("Failed to create shader module: {}", name);
        return VK_NULL_HANDLE;
    }

    spdlog::debug("Compiled shader: {}", name);
    return mod;
}

bool validate_glsl(const char* source, const char* name, bool is_vertex,
                   std::string& error) {
    const shaderc::Compiler& compiler = glsl_compiler();
    shaderc::CompileOptions options;
    options.SetTargetEnvironment(shaderc_target_env_vulkan,
                                 shaderc_env_version_vulkan_1_0);
    options.SetOptimizationLevel(shaderc_optimization_level_performance);

    auto kind = is_vertex ? shaderc_vertex_shader : shaderc_fragment_shader;
    auto result = compiler.CompileGlslToSpv(source, kind, name, options);

    if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
        error = result.GetErrorMessage();
        return false;
    }
    error.clear();
    return true;
}

namespace shaders {

// View, light, fog and water of a frame, for every program of the scene. The number of the set
// differs. Only vec4 and mat4, so that it is the same as the C++ struct SceneUBO byte for byte.
#define OSC_SCENE_UBO(SET) \
"layout(set = " #SET ", binding = 0) uniform SceneUBO {\n" \
"    mat4 viewProj;\n" \
"    vec4 eye;          // xyz eye position, w = time\n" \
"    vec4 sun;          // sunDir.xyz (unit, toward sun), lightingMultiplier in .w\n" \
"    vec4 sunColor;     // rgb\n" \
"    vec4 sunAmbience;  // rgb\n" \
"    vec4 shadowFill;   // rgb\n" \
"    vec4 fogColor;     // rgb of the map's distance fog\n" \
"    vec4 waterParams;  // x=surfaceElev y=abyssElev z=waterRampFlag w=envCubeFlag\n" \
"    vec4 camRight;     // xyz camera right; w = mirrored reflection pass\n" \
"    vec4 camUp;        // xyz camera up (billboards)\n" \
"    vec4 specularColor;// SCMAP SpecularColor used by terrain decals\n" \
"    vec4 camBack;      // xyz third view axis, toward the viewer; w = vanilla mesh.fx\n" \
"    vec4 fogRange;     // view depth where fog starts (x) and is total (y); z = on\n" \
"} scene;\n"

// The ground's points (TerrainMesh): every height of the map, two to a word,
// and one grid of points for every piece of it that is drawn.
// GroundDetail::point() says the same on the CPU.
#define OSC_GROUND(SET) \
"layout(std430, set = " #SET ", binding = 0) readonly buffer GroundHeights {\n" \
"    uint across, down;\n" \
"    float unit;\n" \
"    uint unused;\n" \
"    uint pairs[];\n" \
"} ground;\n" \
"layout(location = 0) in uvec2 inPiece;\n" \
"vec3 groundPoint() {\n" \
"    uint level = inPiece.y & 15u;\n" \
"    uint column = uint(gl_VertexIndex) % 9u + ((inPiece.y >> 20) & 1u) * 4u;\n" \
"    uint row = uint(gl_VertexIndex) / 9u + ((inPiece.y >> 21) & 1u) * 4u;\n" \
"    uint x = (inPiece.x & 0xffffu) + (column << level);\n" \
"    uint z = (inPiece.x >> 16) + (row << level);\n" \
"    // Along a side with coarser ground beyond it, only that ground's points.\n" \
"    if (column == 0u) z &= 0xffffffffu << ((inPiece.y >> 4) & 15u);\n" \
"    if (column == 8u) z &= 0xffffffffu << ((inPiece.y >> 8) & 15u);\n" \
"    if (row == 0u) x &= 0xffffffffu << ((inPiece.y >> 12) & 15u);\n" \
"    if (row == 8u) x &= 0xffffffffu << ((inPiece.y >> 16) & 15u);\n" \
"    x = min(x, ground.across - 1u);\n" \
"    z = min(z, ground.down - 1u);\n" \
"    uint at = z * ground.across + x;\n" \
"    uint height = (ground.pairs[at >> 1] >> ((at & 1u) * 16u)) & 0xffffu;\n" \
"    return vec3(float(x), float(height) * ground.unit, float(z));\n" \
"}\n"

// Where a mark lies on the ground: its corner and the inverses of its two
// sides, after the numbers its fragment program reads. The pieces under it
// reach further than it does and are cut at its sides, as the original cuts
// the larger ones (ren_ClipDecals); nearer than a texel to them its mask is
// empty.
#define OSC_MARK \
"    layout(offset = 16) vec2 corner;\n" \
"    vec2 across, along;\n"
#define OSC_MARK_PLACE \
"vec2 markPlace(vec3 at) {\n" \
"    vec2 from = at.xz - pc.corner;\n" \
"    vec2 uv = vec2(dot(from, pc.across), dot(from, pc.along));\n" \
"    gl_ClipDistance[0] = uv.x;\n" \
"    gl_ClipDistance[1] = 1.0 - uv.x;\n" \
"    gl_ClipDistance[2] = uv.y;\n" \
"    gl_ClipDistance[3] = 1.0 - uv.y;\n" \
"    return uv;\n" \
"}\n"

// WRenViewport::FogOn. The device's linear pixel fog, which works on what the
// pixel program returns: everything drawn between FogOn and FogOff has it, the
// water and the particles included. gl_FragCoord.w is 1 / view depth.
#define OSC_DISTANCE_FOG \
"vec3 distanceFog(vec3 color) {\n" \
"    if (scene.fogRange.z < 0.5) return color;\n" \
"    float clear = (scene.fogRange.y - 1.0 / gl_FragCoord.w)\n" \
"                / (scene.fogRange.y - scene.fogRange.x);\n" \
"    return mix(scene.fogColor.rgb, color, clamp(clear, 0.0, 1.0));\n" \
"}\n"

// The strata of the ground, read from the uppermost down: each is seen as far as
// those over it leave it free. Nine pictures with nine names, so LAY is a macro.
// One that is not seen is not read: a pixel has about two of the nine. The sampler
// measures a pixel by its neighbours, so the four of a square decide together:
// inSquare() is above zero for all of them if the share is for one.
#define OSC_STRATA \
"layout(push_constant) uniform PushConstants {\n" \
"    float mapWidth, mapHeight;\n" \
"    uint technique;       // TerrainTechnique\n" \
"    float groundAlpha;    // TTerrainXP: what plain ground writes to the glow\n" \
"    vec4 scales0_3;       // how many ogrids a picture covers\n" \
"    vec4 scales4_7;\n" \
"    vec4 scales8_pad;     // x stratum 8, y the upper stratum, z whether there is one,\n" \
"                          // w the normals of stratum 8\n" \
"    vec4 normalScales0_3; // and the same for the normals\n" \
"    vec4 normalScales4_7;\n" \
"} pc;\n" \
"layout(set = 0, binding = 26) uniform sampler terrainRepeatSampler;\n" \
"layout(set = 0, binding = 0) uniform texture2D blendMap0Image;\n" \
"layout(set = 0, binding = 1) uniform texture2D blendMap1Image;\n" \
"layout(location = 1) in vec2 fragWorldXZ;\n" \
"vec4 laid = vec4(0.0);\n" \
"float unseen = 1.0;\n" \
"float inSquare(float share) {\n" \
"    share += abs(dFdxFine(share));\n" \
"    return share + abs(dFdyFine(share));\n" \
"}\n" \
"#define LAY(picture, tile, cover) { float shown = unseen * (cover); unseen -= shown; if (inSquare(shown) > 0.0) laid += shown * texture(sampler2D(picture, terrainRepeatSampler), fragWorldXZ / max(tile, 1.0)); }\n"

// Whether the sun reaches a point of the ground: a blurred mask of what stands
// in the light. Meshes compare depths instead.
#define OSC_SUN_MASK(SET) \
"layout(set = " #SET ", binding = 1) uniform LightUBO {\n" \
"    mat4 lightViewProj;\n" \
"    vec4 forMeshes;\n" \
"} lightUbo;\n" \
"layout(set = " #SET ", binding = 2) uniform sampler2D shadowMaskRaw;\n" \
"layout(set = " #SET ", binding = 3) uniform sampler2D shadowMaskBlurred;\n" \
"float sunReaches(vec3 at) {\n" \
"    vec2 uv = (lightUbo.lightViewProj * vec4(at, 1.0)).xy * 0.5 + 0.5;\n" \
"    if (uv != clamp(uv, 0.0, 1.0)) return 1.0;\n" \
"    return textureLod(shadowMaskBlurred, uv, 0.0).r;\n" \
"}\n"

// What the ground and the marks on it share: the normal that the pass before
// left under this pixel, the light, and the colour of the water above.
#define OSC_LIT_GROUND(SET) \
"layout(set = " #SET ", binding = 27) uniform sampler terrainClampSampler;\n" \
"layout(set = " #SET ", binding = 28) uniform sampler terrainPointSampler;\n" \
"layout(set = " #SET ", binding = 23) uniform texture2D waterRampImage;\n" \
"layout(set = " #SET ", binding = 24) uniform texture2D terrainWaterUtilityImage;\n" \
"layout(set = " #SET ", binding = 25) uniform texture2D terrainNormalTargetImage;\n" \
"vec3 normalUnderPixel() {\n" \
"    return texelFetch(sampler2D(terrainNormalTargetImage, terrainPointSampler),\n" \
"                      ivec2(gl_FragCoord.xy), 0).rgb * 2.0 - 1.0;\n" \
"}\n" \
"// The sun in the mirror of the ground; facing is dot(sun, normal).\n" \
"float sunGlint(vec3 at, vec3 normal, float facing) {\n" \
"    vec3 ray = normalize(at - scene.eye.xyz);\n" \
"    float mirrored = dot(ray, scene.sun.xyz) - 2.0 * facing * dot(ray, normal);\n" \
"    return pow(clamp(mirrored, 0.0, 1.0), 80.0);\n" \
"}\n" \
"// The map's fill colour comes in as far as the light falls short of one.\n" \
"vec3 groundLight(float sunlight, float glint) {\n" \
"    vec3 full = scene.sunColor.rgb * sunlight + scene.sunAmbience.rgb + glint;\n" \
"    return scene.shadowFill.rgb + full * (scene.sun.w - scene.shadowFill.rgb);\n" \
"}\n" \
"// The depth is the one that was worked out from the heights, not the drawn ground's.\n" \
"vec3 underWater(vec3 color, vec2 onMap) {\n" \
"    if (scene.waterParams.z < 0.5) return color;\n" \
"    float depth = texture(sampler2D(terrainWaterUtilityImage, terrainClampSampler), onMap).g;\n" \
"    vec4 tint = texture(sampler2D(waterRampImage, terrainClampSampler), vec2(depth, 0.5));\n" \
"    return mix(color, tint.rgb, tint.a);\n" \
"}\n"

const char* terrain_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) OSC_GROUND(3) R"glsl(
layout(location = 1) out vec2 fragWorldXZ;
layout(location = 2) out float fragWorldY;

void main() {
    vec3 at = groundPoint();
    gl_Position = scene.viewProj * vec4(at, 1.0);
    fragWorldXZ = at.xz;
    fragWorldY = at.y;
}
)glsl";

// The normals of the ground go to a target of their own, as large as the
// picture, before anything is lit: the strata's in RG, the slope of the ground
// in BA. The marks that have normals blend theirs into RG, and
// terrain_normal_basis_frag then turns the one by the other.
const char* terrain_normal_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) OSC_GROUND(2) R"glsl(
layout(location = 1) out vec2 fragWorldXZ;

void main() {
    vec3 at = groundPoint();
    gl_Position = scene.viewProj * vec4(at, 1.0);
    fragWorldXZ = at.xz;
}
)glsl";

const char* terrain_normal_frag = R"glsl(
#version 450
)glsl" OSC_STRATA R"glsl(
layout(set = 0, binding = 11) uniform texture2D normalMap0Image;
layout(set = 0, binding = 12) uniform texture2D normalMap1Image;
layout(set = 0, binding = 13) uniform texture2D normalMap2Image;
layout(set = 0, binding = 14) uniform texture2D normalMap3Image;
layout(set = 0, binding = 15) uniform texture2D normalMap4Image;
layout(set = 0, binding = 16) uniform texture2D normalMap5Image;
layout(set = 0, binding = 17) uniform texture2D normalMap6Image;
layout(set = 0, binding = 18) uniform texture2D normalMap7Image;
layout(set = 0, binding = 19) uniform texture2D normalMap8Image;
layout(location = 0) out vec4 outNormalBasis;

// The slope of the ground at every second height, which is what the original
// keeps in its map of normals: the light does not change with how finely the
// ground is drawn.
layout(std430, set = 2, binding = 1) readonly buffer GroundSlopes {
    uint slopes[];
};
vec2 groundSlope(vec2 world) {
    vec2 last = vec2(floor(pc.mapWidth * 0.5), floor(pc.mapHeight * 0.5));
    vec2 at = clamp(world * 0.5, vec2(0.0), last);
    vec2 corner = min(floor(at), last - 1.0);
    uint across = uint(last.x) + 1u;
    uint first = uint(corner.y) * across + uint(corner.x);
    vec2 part = at - corner;
    return mix(mix(unpackSnorm2x16(slopes[first]),
                   unpackSnorm2x16(slopes[first + 1u]), part.x),
               mix(unpackSnorm2x16(slopes[first + across]),
                   unpackSnorm2x16(slopes[first + across + 1u]), part.x),
               part.y);
}

void main() {
    // The masks count as they are stored here. The colours take only their upper
    // half, so a stratum begins to shape the ground before it begins to colour it.
    vec2 onMap = fragWorldXZ / vec2(pc.mapWidth, pc.mapHeight);
    if (pc.technique == 1u) {
        // Maps with four strata have a second mask too, which must not be read.
        vec4 upper = texture(sampler2D(blendMap1Image, terrainRepeatSampler), onMap);
        LAY(normalMap8Image, pc.scales8_pad.w, upper.a)
        LAY(normalMap7Image, pc.normalScales4_7.w, upper.b)
        LAY(normalMap6Image, pc.normalScales4_7.z, upper.g)
        LAY(normalMap5Image, pc.normalScales4_7.y, upper.r)
    }
    vec4 lower = texture(sampler2D(blendMap0Image, terrainRepeatSampler), onMap);
    LAY(normalMap4Image, pc.normalScales4_7.x, lower.a)
    LAY(normalMap3Image, pc.normalScales0_3.w, lower.b)
    LAY(normalMap2Image, pc.normalScales0_3.z, lower.g)
    LAY(normalMap1Image, pc.normalScales0_3.y, lower.r)
    LAY(normalMap0Image, pc.normalScales0_3.x, 1.0)

    vec2 detail = normalize(laid.rgb * 2.0 - 1.0).xy;
    outNormalBasis = vec4(detail, groundSlope(fragWorldXZ)) * 0.5 + 0.5;
}
)glsl";

// The marks that shape the ground without colouring it. The pipeline writes RG
// only, so the slope stays what it is.
const char* terrain_normal_decal_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) OSC_GROUND(3) R"glsl(
layout(push_constant) uniform PushConstants {
)glsl" OSC_MARK R"glsl(
} pc;
layout(location = 0) out vec2 fragUV;
)glsl" OSC_MARK_PLACE R"glsl(
void main() {
    vec3 at = groundPoint();
    gl_Position = scene.viewProj * vec4(at, 1.0);
    fragUV = markPlace(at);
}
)glsl";

const char* terrain_normal_decal_frag = R"glsl(
#version 450
layout(set = 0, binding = 0) uniform sampler2D decalNormalTexture;
layout(set = 1, binding = 0) uniform sampler2D decalMaskTexture;

layout(push_constant) uniform PushConstants {
    float tangentCos;
    float tangentSin;
    float decalAlpha;
    float _pad;
} pc;

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outNormalBasis;

void main() {
    // The lean is in alpha and green, how much of it counts in red.
    vec4 texel = texture(decalNormalTexture, fragUV);
    vec2 lean = mat2(pc.tangentCos, pc.tangentSin, -pc.tangentSin, pc.tangentCos)
              * (texel.ag * 2.0 - 1.0);
    // Two numbers that no unit vector has are drawn in to the nearest that one has.
    lean *= inversesqrt(max(dot(lean, lean), 1.0));
    float weight = texel.r * texture(decalMaskTexture, fragUV).a * pc.decalAlpha;
    outNormalBasis = vec4(lean * 0.5 + 0.5, 0.0, weight);
}
)glsl";

// Turns the normal of the strata by the slope of the ground: the turn that would
// take straight up to the slope, with the height mirrored on both sides of it, as
// the original has it. With unit vectors it needs neither axes nor a root more
// than the two that complete them.
const char* terrain_normal_basis_frag = R"glsl(
#version 450
layout(set = 0, binding = 0) uniform sampler2D normalBasisSource;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outWorldNormal;

float heightOf(vec2 lean) { return sqrt(max(1.0 - dot(lean, lean), 0.0)); }

void main() {
    vec4 leans = texelFetch(normalBasisSource, ivec2(gl_FragCoord.xy), 0) * 2.0 - 1.0;
    vec2 detail = leans.xy;
    vec2 slope = leans.zw;
    float detailUp = heightOf(detail);
    float slopeUp = heightOf(slope);
    float along = dot(detail, slope);
    vec2 turned = detail + slope * (detailUp - along / (1.0 + slopeUp));
    vec3 normal = vec3(turned.x, detailUp * slopeUp + along, turned.y);
    outWorldNormal = vec4(normal * 0.5 + 0.5, 0.0);
}
)glsl";

const char* terrain_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) OSC_STRATA R"glsl(
layout(set = 0, binding = 2) uniform texture2D stratum0Image;
layout(set = 0, binding = 3) uniform texture2D stratum1Image;
layout(set = 0, binding = 4) uniform texture2D stratum2Image;
layout(set = 0, binding = 5) uniform texture2D stratum3Image;
layout(set = 0, binding = 6) uniform texture2D stratum4Image;
layout(set = 0, binding = 7) uniform texture2D stratum5Image;
layout(set = 0, binding = 8) uniform texture2D stratum6Image;
layout(set = 0, binding = 9) uniform texture2D stratum7Image;
layout(set = 0, binding = 10) uniform texture2D stratum8Image;
layout(set = 0, binding = 22) uniform texture2D upperAlbedoImage;
layout(location = 2) in float fragWorldY;
layout(location = 0) out vec4 outColor;

)glsl" OSC_LIT_GROUND(0) OSC_SUN_MASK(1) OSC_DISTANCE_FOG R"glsl(
// A mask says nothing below a half.
vec4 covers(vec4 mask) { return clamp(mask * 2.0 - 1.0, 0.0, 1.0); }

void main() {
    bool xp = pc.technique == 1u;
    bool glowing = pc.technique == 2u;
    vec2 onMap = fragWorldXZ / vec2(pc.mapWidth, pc.mapHeight);
    if (xp) {
        // Maps with four strata have a second mask too, which must not be read.
        vec4 upper = covers(texture(sampler2D(blendMap1Image, terrainRepeatSampler), onMap));
        LAY(stratum8Image, pc.scales8_pad.x, upper.a)
        LAY(stratum7Image, pc.scales4_7.w, upper.b)
        LAY(stratum6Image, pc.scales4_7.z, upper.g)
        LAY(stratum5Image, pc.scales4_7.y, upper.r)
    }
    vec4 lower = covers(texture(sampler2D(blendMap0Image, terrainRepeatSampler), onMap));
    LAY(stratum4Image, pc.scales4_7.x, lower.a)
    LAY(stratum3Image, pc.scales0_3.w, lower.b)
    float ember = 0.0;
    if (glowing) {
        // The second stratum drifts in a small circle. Its alpha, read a quarter
        // turn away, glows and is no part of the ground's own.
        float turn = scene.eye.w * 0.125;
        vec2 drift = vec2(sin(turn), cos(turn)) * 0.01;
        vec2 uv = fragWorldXZ / max(pc.scales0_3.z, 1.0);
        float shown = unseen * lower.g;
        unseen -= shown;
        laid.rgb += shown * texture(sampler2D(stratum2Image, terrainRepeatSampler), uv + drift).rgb;
        ember = lower.g * texture(sampler2D(stratum2Image, terrainRepeatSampler), uv + drift.yx).a;
    } else {
        LAY(stratum2Image, pc.scales0_3.z, lower.g)
    }
    LAY(stratum1Image, pc.scales0_3.y, lower.r)
    LAY(stratum0Image, pc.scales0_3.x, 1.0)

    // Over them all one picture for the whole map, by its own alpha.
    vec3 paint = laid.rgb;
    if (pc.scales8_pad.z > 0.5) {
        vec4 over = texture(sampler2D(upperAlbedoImage, terrainRepeatSampler),
                            fragWorldXZ / max(pc.scales8_pad.y, 1.0));
        paint = mix(paint, over.rgb, over.a);
    }

    vec3 at = vec3(fragWorldXZ.x, fragWorldY, fragWorldXZ.y);
    vec3 normal = normalUnderPixel();
    if (xp) normal = normalize(normal);
    float facing = dot(scene.sun.xyz, normal);
    float sunlight = clamp(facing, 0.0, 1.0) * sunReaches(at);
    float glint = sunGlint(at, normal, facing);
    // Alpha is how much of a pixel the bloom takes; 0.01 is ground that does not glow.
    if (xp) {
        // The glint has a colour of its own, and the ground's alpha is its strength.
        paint += glint * laid.a * scene.specularColor.a * scene.specularColor.rgb;
        outColor = vec4(groundLight(sunlight, 0.0) * paint, pc.groundAlpha);
    } else {
        // It is light like the rest, so the ground colours it. Alpha takes it away.
        glint *= scene.specularColor.x * (1.0 - laid.a);
        outColor = vec4(groundLight(sunlight, glint) * paint,
                        0.01 + (glowing ? ember : glint * scene.specularColor.a));
    }
    outColor.rgb = distanceFog(underWater(outColor.rgb, onMap));
}
)glsl";

// The programs of a mesh by the numbers of blueprints::MeshMaterial, for the three shaders that
// tell them apart.
#define OSC_MESH_FAMILIES \
"const uint Unit = 1u, VertexNormal = 2u, NormalMappedAlpha = 3u,\n" \
"    UndulatingNormalMappedAlpha = 4u, NormalMappedTerrain = 5u, Aeon = 6u,\n" \
"    Insect = 7u, Seraphim = 8u, Flat = 9u, NormalMappedGlow = 10u,\n" \
"    BlackenedNormalMappedAlpha = 11u, Wreckage = 12u, AlphaFade = 13u,\n" \
"    OuterCloud = 14u, NukeEMP = 15u, NukeUEF = 16u, CybranBuild = 17u,\n" \
"    UEFBuild = 18u, UEFBuildCube = 19u, ShieldCybran = 20u,\n" \
"    SeraphimBuild = 21u, PhaseShield = 22u, ShieldUEF = 23u,\n" \
"    ShieldFill = 24u, ShieldImpact = 25u, MapImager = 26u,\n" \
"    ShieldAeon = 27u, ShieldSeraphim = 28u, AeonBuild = 29u,\n" \
"    SeraphimPersonalShield = 30u, AeonCZAR = 31u, AeonBuildPuddle = 32u,\n" \
"    CybranShieldImpact = 33u, GlassAlpha = 34u, Metal = 35u,\n" \
"    Clutter = 36u, UndulatingClutter = 37u,\n" \
"    BloatingNormalMappedAlpha = 38u, Cloud = 39u, Explosion = 40u,\n" \
"    Effect = 41u, NukeQuantum = 42u, PhalanxEffect = 43u,\n" \
"    UEFQuantumGate = 44u, EditorMarker = 45u, AeonPhaseShield = 46u,\n" \
"    AeonBuildNoAnimation = 47u, CommandFeedbackStill = 48u,\n" \
"    CommandFeedback = 49u, SonanceFade = 50u;\n"

// What places the points of a mesh, for the picture and for its shadow alike. A vertex hangs on
// one bone: the format has no weights.
#define OSC_MESH_POSE(SET) \
"layout(std430, set = " #SET ", binding = 0) readonly buffer Bones {\n" \
"    mat4 at[];\n" \
"} bones;\n" \
"mat4 boneOf(uint first, uint each, uint which) {\n" \
"    return bones.at[first + uint(gl_InstanceIndex) * each + which];\n" \
"}\n" \
"// The size of a Seraphim site, which grows from a quarter.\n" \
"float seraphimSize(float done) { return 0.25 + 0.75 * done; }\n" \
"// How far the wind moves a point, along x and along z. Where the mesh stands\n" \
"// sets the time, so neighbours do not sway together.\n" \
"float gust(float height, float reach, float beat, vec3 root) {\n" \
"    float swing = sin(beat - 0.707 * (root.x + root.z));\n" \
"    return 0.707 * reach * height * swing * swing;\n" \
"}\n" \
"// Two thousand units from its own mesh, or nowhere: a broken bone, which would\n" \
"// draw a streak across the screen. The comparison is negated for a NaN.\n" \
"bool astray(vec3 point, vec3 root) {\n" \
"    vec3 away = point - root;\n" \
"    return !(dot(away, away) < 4.0e6);\n" \
"}\n"

// The part of the sun that reaches a place, from the depth the light saw there: one reading, or
// five in a small cross for the soft edge. The map has a single level.
#define OSC_MESH_SHADOW(SET) \
"layout(set = " #SET ", binding = 0) uniform sampler2D shadowDepth;\n" \
"layout(set = " #SET ", binding = 1) uniform LightUBO {\n" \
"    mat4 toLight;\n" \
"    vec4 grain; // size of a texel, steps of the depth or 0, bias, 1 for the soft edge\n" \
"} light;\n" \
"layout(set = " #SET ", binding = 2) uniform sampler2D shadowMaskRaw;\n" \
"layout(set = " #SET ", binding = 3) uniform sampler2D shadowMaskBlurred;\n" \
"float seenDepth(vec2 at, float right, float down) {\n" \
"    float depth = textureLod(shadowDepth, at + vec2(right, down) * light.grain.x, 0.0).r;\n" \
"    if (light.grain.y > 0.0) depth = round(depth * light.grain.y) / light.grain.y;\n" \
"    return depth + light.grain.z;\n" \
"}\n" \
"float sunReaching(vec3 place, bool softly) {\n" \
"    vec4 lit = light.toLight * vec4(place, 1.0);\n" \
"    vec3 spot = lit.xyz / lit.w;\n" \
"    vec2 at = 0.5 * spot.xy + 0.5;\n" \
"    if (at != clamp(at, 0.0, 1.0)) return 1.0; // beside the map\n" \
"    if (!softly || light.grain.w <= 0.5)\n" \
"        return float(seenDepth(at, 0.0, 0.0) >= spot.z);\n" \
"    float depth = spot.z - 0.001;\n" \
"    vec4 rim = vec4(seenDepth(at, -1.0, 0.0), seenDepth(at, 1.0, 0.0),\n" \
"                    seenDepth(at, 0.0, 1.0), seenDepth(at, 0.0, -0.5));\n" \
"    float open = dot(vec4(greaterThan(rim, vec4(depth))), vec4(1.0));\n" \
"    return 0.2 * (open + float(seenDepth(at, -0.5, 0.0) > depth));\n" \
"}\n"

const char* unit_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) R"glsl(
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;

layout(location = 2) in vec3 inInstancePos;
layout(location = 3) in float inScale;
layout(location = 4) in vec4 inColor;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec4 fragColor;
layout(location = 2) out vec3 fragWorldPos;

void main() {
    fragWorldPos = inPosition * inScale + inInstancePos;
    fragNormal = inNormal;
    fragColor = inColor;
    gl_Position = scene.viewProj * vec4(fragWorldPos, 1.0);
}
)glsl";

const char* unit_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) OSC_MESH_SHADOW(0) R"glsl(
layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec4 fragColor;
layout(location = 2) in vec3 fragWorldPos;

layout(location = 0) out vec4 outColor;

)glsl" OSC_DISTANCE_FOG R"glsl(
// A stand-in for a mesh that is not there, lit from one side whatever the map says.
const vec3 LAMP = vec3(0.5, 1.0, 0.3) / 1.15758369;

void main() {
    float facing = max(dot(normalize(fragNormal), LAMP), 0.0);
    float shade = 0.4 + 0.6 * facing * sunReaching(fragWorldPos, true);
    outColor = vec4(distanceFog(fragColor.rgb * shade), fragColor.a);
}
)glsl";

// The sheet is flat. What moves is the four normal maps over it.
const char* water_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(location = 0) in vec3 inPosition;

layout(push_constant) uniform WaterConstants {
    vec4 surfaceColor;
    vec4 waterParams;
    vec4 reflectionMap;
    vec4 sunDirection;
    vec4 sunColor;
    vec4 normalRepeat;
    vec4 normalMovement01;
    vec4 normalMovement23;
} pc;

layout(location = 0) out vec2 mapUV;
layout(location = 1) out vec4 waveUV01; // two layers in each
layout(location = 2) out vec4 waveUV23;
layout(location = 3) out vec3 fromEye;

void main() {
    gl_Position = scene.viewProj * vec4(inPosition, 1.0);
    mapUV = inPosition.xz / max(pc.reflectionMap.yz, vec2(1.0));
    waveUV01 = (inPosition.xzxz + pc.normalMovement01 * scene.eye.w) * pc.normalRepeat.xxyy;
    waveUV23 = (inPosition.xzxz + pc.normalMovement23 * scene.eye.w) * pc.normalRepeat.zzww;
    fromEye = inPosition - scene.eye.xyz;
}
)glsl";

const char* water_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(push_constant) uniform WaterConstants {
    vec4 surfaceColor;       // xyz the water's own colour, w how sharp the sun is in it
    vec4 waterParams;        // least and most of that colour, bend, strength of the units
    vec4 reflectionMap;      // strength of the sky, map width, map height, unused
    vec4 sunDirection;       // from the sun
    vec4 sunColor;           // times its strength
    vec4 normalRepeat;
    vec4 normalMovement01;
    vec4 normalMovement23;
} pc;

layout(set = 1, binding = 0) uniform sampler2D waveNormal0;
layout(set = 1, binding = 1) uniform sampler2D waveNormal1;
layout(set = 1, binding = 2) uniform sampler2D waveNormal2;
layout(set = 1, binding = 3) uniform sampler2D waveNormal3;
layout(set = 1, binding = 4) uniform sampler2D utilityTexture;
layout(set = 1, binding = 5) uniform sampler2D fresnelLookup;
layout(set = 1, binding = 6) uniform sampler2D refractionMap;
layout(set = 1, binding = 7) uniform sampler2D reflectionTexture;
layout(set = 1, binding = 8) uniform samplerCube skyMap;

layout(location = 0) in vec2 mapUV;
layout(location = 1) in vec4 waveUV01;
layout(location = 2) in vec4 waveUV23;
layout(location = 3) in vec3 fromEye;

layout(location = 0) out vec4 outColor;

)glsl" OSC_DISTANCE_FOG R"glsl(
// refractionMap is the picture from before the water, with alpha zero where water
// is to come. Anything else there is land, or something that stands in front.
float inFront(vec4 before) { return clamp(before.a * 255.0, 0.0, 1.0); }

// Through the surface: bent, unless the bend leads to what is in front.
vec3 throughSurface(vec4 straight, vec2 bentUV, float depth) {
    vec4 bent = texture(refractionMap, bentUV);
    vec3 ground = mix(bent.rgb, straight.rgb, inFront(bent));
    float tint = clamp(depth, pc.waterParams.x, pc.waterParams.y);
    return mix(ground, pc.surfaceColor.rgb, tint);
}

// Off the surface: the units where there are any, and the sky.
vec3 offSurface(vec3 ray, vec2 bentUV) {
    vec4 units = texture(reflectionTexture, bentUV);
    return mix(texture(skyMap, ray).rgb, units.rgb,
               clamp(pc.waterParams.w * units.a, 0.0, 1.0));
}

void main() {
    vec4 chart = texture(utilityTexture, mapUV); // r how rough, g how deep, a keeps foam off
    vec4 straight = texelFetch(refractionMap, ivec2(gl_FragCoord.xy), 0);

    vec4 waves = texture(waveNormal0, waveUV01.xy) + texture(waveNormal1, waveUV01.zw)
               + texture(waveNormal2, waveUV23.xy) + texture(waveNormal3, waveUV23.zw);
    // Four texels between zero and one lie around two, and their blue is up.
    vec3 normal = mix(vec3(0.0, 1.0, 0.0), normalize(waves.xzy - 2.0), chart.r);

    vec3 ray = normalize(fromEye);
    float descent = -dot(ray, normal);
    vec3 mirrored = ray + 2.0 * descent * normal;
    vec2 bentUV = gl_FragCoord.xy / vec2(textureSize(refractionMap, 0))
                - normal.xz * (pc.waterParams.z * gl_FragCoord.w);

    float gloss = texture(fresnelLookup, vec2(chart.g, clamp(descent, 0.0, 1.0))).r;
    float sun = pow(clamp(-dot(mirrored, normalize(pc.sunDirection.xyz)), 0.0, 1.0),
                    pc.surfaceColor.w);
    // The shallows do not mirror the sky yet, but they do the sun.
    float sky = clamp(chart.g * 10.0, 0.0, 1.0) * pc.reflectionMap.x * gloss;
    vec3 color = mix(throughSurface(straight, bentUV, chart.g),
                     offSurface(mirrored, bentUV), clamp(sky, 0.0, 1.0));
    color += pc.sunColor.rgb * (sun * gloss);
    float foam = clamp(waves.a - 1.0, 0.0, 1.0) * (1.0 - chart.a);
    color = mix(color, vec3(1.0), foam);

    if (inFront(straight) >= 1.0) discard;
    outColor = vec4(distanceFog(color), 1.0);
}
)glsl";

// The water below High: a tint that is thicker where it is deep, and the crests of the waves over
// it. They are two passes in the original, and one here: blended with the factors 1 and 1 - alpha.
const char* plain_water_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(set = 1, binding = 0) uniform sampler2D waveNormal0;
layout(set = 1, binding = 1) uniform sampler2D waveNormal1;
layout(set = 1, binding = 2) uniform sampler2D waveNormal2;
layout(set = 1, binding = 3) uniform sampler2D waveNormal3;
layout(set = 1, binding = 4) uniform sampler2D utilityTexture;

layout(location = 0) in vec2 mapUV;
layout(location = 1) in vec4 waveUV01;
layout(location = 2) in vec4 waveUV23;

layout(location = 0) out vec4 outColor;

)glsl" OSC_DISTANCE_FOG R"glsl(
void main() {
    float depth = texture(utilityTexture, mapUV).g;
    // FAF has a colour of its own, and it covers more.
    bool vanilla = scene.camBack.w > 0.5;
    vec3 tint = vanilla ? vec3(0.7647, 0.8784, 0.9647) : vec3(0.1, 0.5, 1.0);
    float cover = vanilla ? min(depth, 0.3) : max(depth, 0.1);
    float crest = clamp(texture(waveNormal0, waveUV01.xy).a + texture(waveNormal1, waveUV01.zw).a
                        + texture(waveNormal2, waveUV23.xy).a + texture(waveNormal3, waveUV23.zw).a
                        - 1.0, 0.0, 1.0);
    outColor = vec4(mix(cover * distanceFog(tint), distanceFog(vec3(1.0)), crest),
                    1.0 - (1.0 - cover) * (1.0 - crest));
}
)glsl";

// Both masks write alpha only, where the picture is to have water. This one goes
// by a mask of the land in squares of two ogrids, and leaves out every square with
// a corner on land; shoreline_mask_frag fills those in.
const char* water_mask_frag = R"glsl(
#version 450
layout(set = 1, binding = 4) uniform sampler2D utilityTexture;
layout(location = 0) in vec2 mapUV;
layout(location = 0) out vec4 outColor;
void main() {
    float land = texture(utilityTexture, mapUV).b;
    if (land > (0.5 / 255.0)) discard;
    outColor = vec4(0.0);
}
)glsl";

// Flat triangles along the shore. The strict depth test cuts them off where the
// ground comes out of the water.
const char* shoreline_mask_frag = R"glsl(
#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.0); }
)glsl";

const char* mesh_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(6) OSC_MESH_FAMILIES R"glsl(
layout(push_constant) uniform PushConstants {
    uint boneBase;
    uint bonesPerInst;
    uint materialFamily;
    uint materialPass;
    float normalOffset; // how far this pass stands off the mesh, in world units
    uint hardShadows;
} pc;

// Of the vertex: both texture places, the first of four bone indices, the authored basis.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 15) in vec2 inUV2;
layout(location = 8) in uvec4 inBoneIndices;
layout(location = 9) in vec3 inBinormal;
layout(location = 10) in vec3 inTangent;

// Of the instance.
layout(location = 3) in mat4 inModel;
layout(location = 7) in vec4 inColor;
layout(location = 11) in vec2 inGhostLookup; // x: 1 for a building in hand,
                                            // y: row of the Seraphim ramp
layout(location = 12) in vec2 inScroll;      // zero unless the LOD scrolls
layout(location = 13) in float inMaterialBirth;
layout(location = 14) in float inMaterialParameter;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) flat out vec4 fragColor;
layout(location = 2) out vec2 fragUV;
layout(location = 3) out vec3 fragTangent;
layout(location = 4) out vec3 fragBitangent;
layout(location = 5) out vec3 fragWorldPos;
layout(location = 6) flat out float fragGhost;
layout(location = 7) flat out float fragColorLookup;
layout(location = 8) flat out float fragMaterialAge;
layout(location = 9) flat out float fragMaterialParameter;
layout(location = 10) flat out float fragMaterialBirth;
layout(location = 11) out vec2 fragUV2;
layout(location = 12) out vec3 fragToEye;

)glsl" OSC_MESH_POSE(1) R"glsl(
// The families that change size do it in the space of the mesh, before a bone turns it.
vec3 resized(vec3 p, vec3 root) {
    switch (pc.materialFamily) {
    case SeraphimBuild:
        return p * seraphimSize(inMaterialParameter);
    case AeonBuild:
        return p * max(inMaterialParameter, 0.75);
    case BloatingNormalMappedAlpha:
        // Each point along its own direction, and most where that is level.
        return p + p * (2.0 * length(p.xz) / dot(p, p)
                        * sin(0.1 * scene.eye.w + length(root.xz)));
    }
    return p;
}

// Vanilla takes the place of the point on the screen for a direction in the space of the
// camera. Its depth part points at the eye, its sideways part away from it. Y is down in ours.
vec3 vanillaTowardEye(vec4 clip) {
    vec3 screen = normalize(clip.xyz / clip.w);
    return mat3(scene.camRight.xyz, -scene.camUp.xyz, scene.camBack.xyz) * screen;
}

void main() {
    vec3 root = inModel[3].xyz;
    vec4 own = vec4(resized(inPosition, root), 1.0);
    vec4 world = inModel * own;
    mat3 turn = mat3(inModel);
    if (pc.bonesPerInst > 0u) {
        mat4 bone = boneOf(pc.boneBase, pc.bonesPerInst, inBoneIndices.x);
        world = inModel * (bone * own);
        turn *= mat3(bone);
    }

    switch (pc.materialFamily) {
    case Wreckage: {
        // Waves along all three axes, as deep as the place is far east. It is the direction
        // from the corner of the map that counts, not the normal.
        float deep = 0.15 * world.x * inversesqrt(dot(world.xyz, world.xyz));
        vec3 wave = vec3(14.5, 10.8, 20.5) * world.zxy + fract(0.01 * length(root));
        world.xyz += deep * vec3(sin(wave.x), cos(wave.y), sin(wave.z));
        break;
    }
    case UndulatingNormalMappedAlpha:
        world.xz += gust(inPosition.y, 0.003, 0.05 * scene.eye.w, root);
        break;
    case UndulatingClutter:
        world.xz += gust(inPosition.y, 0.1, 0.0625 * scene.eye.w, root);
        break;
    }
    if (pc.normalOffset != 0.0)
        world.xyz += pc.normalOffset * normalize(turn * inNormal);

    if (astray(world.xyz, root)) {
        world = inModel * own;
        turn = mat3(inModel);
    }

    gl_Position = scene.viewProj * world;
    fragWorldPos = world.xyz;
    fragToEye = scene.camBack.w > 0.5 ? vanillaTowardEye(gl_Position)
                                      : scene.eye.xyz - world.xyz;
    fragNormal = turn * inNormal;
    fragTangent = turn * inTangent;
    fragBitangent = turn * inBinormal;

    // Treads and running lights are two strips at the bottom of the picture. The shells that
    // stand off the mesh do not run.
    float run = 0.0;
    if (pc.normalOffset == 0.0 && inUV.y > 0.90)
        run = inUV.y > 0.95 ? inScroll.x : inScroll.y;
    fragUV = vec2(inUV.x + run, inUV.y);
    fragUV2 = vec2(inUV2.x + run, inUV2.y);

    fragColor = inColor;
    fragGhost = inGhostLookup.x;
    fragColorLookup = inGhostLookup.y;
    fragMaterialAge = max(scene.eye.w - inMaterialBirth, 0.0);
    fragMaterialParameter = inMaterialParameter;
    fragMaterialBirth = inMaterialBirth;
}
)glsl";

// One program for all meshes. What a family looks like is what the shipped mesh.fx says; the
// numbers are its constants, the calculation is ours. SpecTeam (`maps`) has r mirror, g gloss,
// b glow, a team colour.
const char* mesh_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(6) OSC_MESH_FAMILIES R"glsl(
layout(push_constant) uniform PushConstants {
    uint boneBase;
    uint bonesPerInst;
    uint materialFamily;
    uint materialPass;
    float normalOffset;
    uint hardShadows; // one reading of the shadow map at most
} pc;

// A pipeline may be made for one family. The general program asks the draw, and it alone is
// used for what the water mirrors.
const uint ANY = 0xffffffffu;
layout(constant_id = 0) const uint ONE_FAMILY = ANY;
uint family() { return ONE_FAMILY == ANY ? pc.materialFamily : ONE_FAMILY; }

layout(set = 0, binding = 0) uniform sampler2D texAlbedo;
layout(set = 2, binding = 0) uniform sampler2D texSpecTeam;
layout(set = 3, binding = 0) uniform sampler2D texNormal;
layout(set = 5, binding = 0) uniform samplerCube envCube;
layout(set = 7, binding = 0) uniform sampler2D texLookup;
layout(set = 7, binding = 1) uniform sampler2D texSecondary;

layout(location = 0) in vec3 fragNormal;
layout(location = 1) flat in vec4 fragColor;
layout(location = 2) in vec2 fragUV;
layout(location = 3) in vec3 fragTangent;
layout(location = 4) in vec3 fragBitangent;
layout(location = 5) in vec3 fragWorldPos;
layout(location = 6) flat in float fragGhost;
layout(location = 7) flat in float fragColorLookup;
layout(location = 8) flat in float fragMaterialAge;
layout(location = 9) flat in float fragMaterialParameter;
layout(location = 10) flat in float fragMaterialBirth;
layout(location = 11) in vec2 fragUV2;
layout(location = 12) in vec3 fragToEye;
layout(location = 0) out vec4 outColor;

)glsl" OSC_MESH_SHADOW(4) OSC_DISTANCE_FOG R"glsl(
// ---- Time -----------------------------------------------------------------

// A picture that slides over the mesh by `speed` a tick.
vec2 slid(vec2 uv, vec2 speed) { return uv + fragMaterialAge * speed; }

// What is left of an effect that begins to go at tick `from`.
float leftOf(float from, float rate) {
    return clamp(1.0 - (fragMaterialAge - from) * rate, 0.0, 1.0);
}

// Swells and falls once in 1 / pace ticks.
float swell(float pace, float tick) { return sin(3.14 * fract(pace * tick)); }

// The overlay of a building site is gone when the building is done.
float unfinished(float done) { return min(20.0 - 20.0 * done, 1.0); }

// ---- Opacity ----------------------------------------------------------------

// Of a unit the alpha channel is its glow. In the picture for the water it says how strongly
// the unit is mirrored there, and that is one half for all.
bool forWater() { return ONE_FAMILY == ANY && scene.camRight.w > 0.5; }
float alphaOr(float ordinary) { return forWater() ? 0.5 : ordinary; }

// The alpha test of a technique, with its reference in 255ths.
void keepAbove(float reference, float opacity) {
    if (opacity * 255.0 <= reference) discard;
}

// ---- Light --------------------------------------------------------------------

// Light falling on a surface as it comes back: the map's multiplier makes it stronger, and the
// colour of the shadows fills in what is missing to white.
vec3 returned(vec3 falling, float multiplier) {
    vec3 fill = scene.shadowFill.rgb;
    return fill + falling * (multiplier - fill);
}
vec3 daylight(float sun) {
    return returned(scene.sunAmbience.rgb + sun * scene.sunColor.rgb, scene.sun.w);
}
float sunOn(vec3 normal) {
    return clamp(dot(normal, scene.sun.xyz), 0.0, 1.0);
}

float shadowedSun(vec3 normal) {
    float sun = sunOn(normal);
    return sun > 0.0 ? sun * sunReaching(fragWorldPos, pc.hardShadows == 0u) : 0.0;
}

// A normal map keeps x in green and y in alpha. The basis is the authored one, mirrored where
// the texture is, and only the result is made a unit vector.
vec3 onBasis(vec3 v) {
    return normalize(v.x * fragBitangent + v.y * fragTangent + v.z * fragNormal);
}
vec3 bumped(vec4 texel) {
    vec2 lean = 2.0 * texel.ga - 1.0;
    return onBasis(vec3(lean, sqrt(max(1.0 - dot(lean, lean), 0.0))));
}
// Two programs take the root as Direct3D 9 does, which drops the sign. Where the picture leans
// by more than one, that is not zero but bright.
vec3 overBumped(vec2 lean) {
    return vec3(lean, sqrt(abs(1.0 - dot(lean, lean))));
}

// A surface between the sun and the eye. `toSun` and `toEye` are cosines with its normal.
struct Facet {
    vec3 normal, eye;
    float toSun, toEye;
};
Facet facet(vec3 normal) {
    // Vanilla uses its direction to the eye as it was interpolated, a little short.
    vec3 eye = scene.camBack.w > 0.5 ? fragToEye : normalize(fragToEye);
    return Facet(normal, eye, dot(normal, scene.sun.xyz), dot(normal, eye));
}
// What a mirror would show the eye: how near the sun is to that place, and the surroundings.
float sunMirrored(Facet f) {
    return clamp(2.0 * f.toSun * f.toEye - dot(scene.sun.xyz, f.eye), 0.0, 1.0);
}
vec3 skyMirrored(Facet f) {
    return scene.waterParams.w
         * texture(envCube, 2.0 * f.toEye * f.normal - f.eye).rgb;
}

// The highlight of the Cybran and of bare metal is a picture: across, the mirrored sun; down,
// the angle to it. The game clamps it and our sampler repeats, so stay half a texel inside the
// edge of the level that is read.
vec3 glintPicture(Facet f) {
    vec2 at = vec2(sunMirrored(f), f.toSun);
    float level = max(textureQueryLod(texLookup, at).y, 0.0);
    int coarser = min(int(ceil(level)), textureQueryLevels(texLookup) - 1);
    vec2 edge = 0.5 / vec2(textureSize(texLookup, coarser));
    return textureLod(texLookup, clamp(at, edge, 1.0 - edge), level).rgb;
}

// ---- Units, buildings and props -------------------------------------------------

// How a painted surface answers to the light.
struct Finish {
    float sun;        // strength of the sun on it
    float multiplier; // part of the map's light multiplier
    float sky;        // its reflection, in the colour of the paint
    vec4 glint;       // colour and sharpness of the highlight
};
const Finish ENAMEL = Finish(1.0, 1.0, 2.0, vec4(0.6, 0.8, 0.9, 2.0));
const Finish SOOT = Finish(1.0, 1.0, 2.0, vec4(1.0, 1.0, 1.0, 8.0));
const Finish PEARL = Finish(1.0, 0.6, 1.0, vec4(0.8, 0.85, 1.10, 3.0));
const Finish NEW_PEARL = Finish(1.0, 0.6, 1.0, vec4(1.0, 1.0, 1.0, 8.0));
// The highlight of these three comes from elsewhere, and their reflection is clear.
const Finish CHITIN = Finish(2.0, 1.0, 0.0, vec4(0.0));
const Finish STEEL = Finish(1.0, 1.0, 0.0, vec4(0.0));

// UEF sites flash up in blue between ticks, less and less as they are done.
vec3 welded(vec3 finished, vec3 sparks, float blue, float done) {
    vec3 flash = mix(finished + sparks, vec3(0.0, 0.0, 1.0), blue);
    return mix(flash, finished, done);
}

vec4 painted() {
    vec2 at = fragUV, atNormal = fragUV2;
    if (family() == AeonBuildPuddle)
        at = atNormal = slid(fragUV, vec2(-0.002, 0.0042));
    vec4 paint = texture(texAlbedo, at);
    vec4 maps = texture(texSpecTeam, at);
    Facet f = facet(bumped(texture(texNormal, atNormal)));
    vec3 sky = maps.r * skyMirrored(f);

    float done = clamp(fragMaterialParameter, 0.0, 1.0);
    // On a site the team colour comes in with the last tenth.
    vec3 team = fragColor.rgb;
    vec3 siteTeam = team * max(10.0 * done - 9.0, 0.0);

    Finish finish = ENAMEL;
    vec3 coat = mix(paint.rgb, team, maps.a);
    vec3 clear = vec3(0.0); // what lies over the paint
    float opacity = alphaOr(maps.b + 0.01);

    switch (family()) {
    case NormalMappedAlpha:
    case UndulatingNormalMappedAlpha:
    case BloatingNormalMappedAlpha:
        // A tree thins out as it is reclaimed and goes when half is left.
        opacity = alphaOr(fragMaterialParameter * paint.a);
        keepAbove(128.0, opacity);
        coat = paint.rgb * team;
        break;
    case BlackenedNormalMappedAlpha:
        opacity = alphaOr(fragMaterialParameter * paint.a);
        keepAbove(128.0, opacity);
        coat = 0.1 * (paint.r + paint.g + paint.b) * team;
        finish = SOOT;
        break;
    case NormalMappedGlow:
        coat = paint.rgb * team;
        break;
    case Aeon:
    case AeonPhaseShield:
        finish = PEARL;
        break;
    case AeonCZAR:
        finish = NEW_PEARL;
        break;
    case AeonBuild:
    case AeonBuildNoAnimation:
        coat = mix(paint.rgb, siteTeam, maps.a);
        finish = NEW_PEARL;
        break;
    case AeonBuildPuddle:
        coat = paint.rgb;
        finish = NEW_PEARL;
        break;
    case Insect:
        clear = (maps.g * glintPicture(f) + 0.5 * sky) * (1.0 - maps.a);
        finish = CHITIN;
        break;
    case CybranBuild:
        clear = (maps.g * glintPicture(f) + 0.5 * sky) * (1.0 - maps.a);
        coat = mix(paint.rgb, siteTeam, maps.a);
        finish = CHITIN;
        opacity = 0.4 + 1.998 * max(done - 0.7, 0.0);
        break;
    case Metal:
        clear = maps.g * glintPicture(f) + 0.5 * sky;
        finish = STEEL;
        break;
    case GlassAlpha:
        clear = (maps.g + 0.5 * sky) * (1.0 - maps.a);
        finish = CHITIN;
        opacity = paint.a;
        if (!forWater()) opacity += maps.b + maps.g * (1.0 - maps.a);
        break;
    case UEFBuild:
        coat = mix(paint.rgb, siteTeam, maps.a);
        finish = SOOT;
        opacity = max(done, 0.5);
        break;
    case Unit:
    case PhaseShield:
        break;
    default: // a technique we do not know: our own look, and see-through
        opacity = paint.a * fragColor.a;
        if (opacity < 0.1) discard;
        break;
    }

    // Glass takes the plain shadow of vanilla's older programs.
    // Where the sun is behind the surface nobody asks for its shadow, but for our own look.
    float open = f.toSun > 0.0 || family() == 0u
        ? sunReaching(fragWorldPos, family() != GlassAlpha && pc.hardShadows == 0u) : 0.0;
    float sun = finish.sun * clamp(f.toSun, 0.0, 1.0) * open;
    vec3 light = returned(scene.sunAmbience.rgb + sun * scene.sunColor.rgb,
                          finish.multiplier * scene.sun.w);
    if (finish.glint.a > 0.0)
        clear = maps.g * pow(sunMirrored(f), finish.glint.a) * finish.glint.rgb;
    if (family() == 0u) clear *= open;
    vec3 seen = coat * (light + 2.0 * maps.b + finish.sky * sky) + clear;

    if (family() == UEFBuild) {
        vec3 sparks = texture(texSecondary,
                              50.0 * fragUV + vec2(0.0, 0.62 * fragMaterialAge)).rgb;
        seen = welded(seen, sparks,
                      clamp(fract(0.02 * scene.eye.w), 0.35, 0.7), done);
    } else if (family() == AeonCZAR) {
        // Light runs behind the holes in the hull.
        float inside = texture(texSecondary,
                               slid(60.0 * fragUV, vec2(-0.16, -0.01))).b
                     + texture(texSecondary,
                               slid(30.0 * fragUV, vec2(0.08, -0.005))).g;
        inside *= 1.0 - paint.a;
        seen += inside * vec3(0.2, 0.7, 1.0);
        if (!forWater()) opacity += inside;
    }
    return vec4(seen, opacity);
}

// The Seraphim have no sun on them, only what is around: a ramp by the angle to the eye lays
// its colour over the holes in the paint, and its alpha tells how much of the sky shows.
vec3 rimLit(vec4 paint, float mirror, float gloss, Facet f) {
    // By the texel, whatever the sampler does. Vanilla's direction is not a unit vector.
    float angle = clamp(f.toEye * inversesqrt(dot(f.eye, f.eye)), 0.0, 1.0);
    ivec2 size = textureSize(texLookup, 0);
    vec2 at = vec2(pow(1.0 - angle, 0.6), clamp(fragColorLookup, 0.0, 1.0));
    vec4 rim = texelFetch(texLookup, min(ivec2(at * vec2(size)), size - 1), 0);

    return paint.rgb * returned(scene.sunAmbience.rgb, 1.0)
         + mirror * rim.a * skyMirrored(f)
         + gloss * pow(sunMirrored(f), 9.0) * vec3(0.5, 0.6, 0.7)
         + paint.a * rim.rgb;
}
vec4 seraphim() {
    vec4 maps = texture(texSpecTeam, fragUV);
    Facet f = facet(bumped(texture(texNormal, fragUV2)));
    return vec4(rimLit(texture(texAlbedo, fragUV), maps.r, maps.g, f),
                alphaOr(maps.b + 0.01));
}
// A site: the pictures are bent by a sliding one, less and less until it is done.
vec4 seraphimSite() {
    float done = clamp(fragMaterialParameter, 0.0, 1.0);
    vec2 bend = 0.3 * (1.0 - done)
              * texture(texSecondary, 0.5 * slid(fragUV, vec2(0.0, 0.005))).rb;
    Facet f = facet(bumped(texture(texNormal, fragUV2 + bend)));
    return vec4(rimLit(texture(texAlbedo, fragUV + bend),
                       texture(texSpecTeam, fragUV + bend).r, 0.0, f),
                max(done, 0.25));
}

// The second pass of an Aeon site: a skin of two sliding waves under its own small light.
vec4 aeonSiteSkin() {
    vec4 one = texture(texSecondary, 2.0 * slid(fragUV, vec2(-0.001, 0.00162)));
    vec4 two = texture(texSecondary, 2.0 * slid(fragUV, vec2(0.0, -0.00162)));
    float wave = 0.375 + 0.25 * (one.r - two.g + one.g * two.r);
    // Half of the bumps are the wave's own, a quarter each those of the hull and of the skin.
    vec2 lean = 0.5 * (texture(texNormal, fragUV2).ga
                       + texture(texSecondary, 7.0 * fragUV).ba) + wave - 1.0;
    Facet f = facet(onBasis(overBumped(lean)));
    f.toSun = clamp(f.toSun, 0.0, 1.0);
    float glow = wave * f.toSun + pow(sunMirrored(f), 8.0);
    return vec4(vec3(glow), 2.0 * glow * unfinished(fragMaterialParameter));
}

// The second pass of the other two sites.
vec4 cybranSiteSkin() {
    float grid = texture(texSecondary, 14.0 * fragUV).a;
    float light = texture(texSecondary, slid(4.0 * fragUV, vec2(-0.008, 0.008))).r;
    return vec4(0.75 * grid, 0.0, 0.0,
                grid * light * unfinished(clamp(fragMaterialParameter, 0.0, 1.0)));
}
vec4 uefSiteSkin() {
    float done = clamp(fragMaterialParameter, 0.0, 1.0);
    vec4 haze = texture(texSecondary, slid(16.0 * fragUV, vec2(0.0192, 0.0176)))
              + texture(texSecondary, slid(8.0 * fragUV2, vec2(-0.0244)));
    haze.a = max(haze.a * (1.0 - done), 0.25) * unfinished(done);
    return haze;
}
// The box in which a UEF building appears.
vec4 uefSiteBox() {
    float done = clamp(fragMaterialParameter, 0.0, 1.0);
    vec4 wall = texture(texAlbedo, 0.025 * slid(fragUV, vec2(0.012, 0.062)));
    vec3 sparks = texture(texSecondary, 50.0 * slid(fragUV, vec2(0.012, 0.124))).rgb;
    return vec4(welded(wall.rgb, sparks, max(fract(0.05 * scene.eye.w), 0.35), done),
                wall.a * max(done, 0.5));
}

)glsl" R"glsl(// ---- Surfaces with less to them ----------------------------------------------------

vec4 unlitProp() {
    vec4 paint = texture(texAlbedo, fragUV) * vec4(fragColor.rgb, 1.0);
    paint.a = alphaOr(paint.a * fragMaterialParameter * fragColor.a);
    keepAbove(127.0, paint.a);
    return paint;
}
vec4 rock() {
    vec4 paint = texture(texAlbedo, fragUV);
    paint.a = alphaOr(paint.a * fragMaterialParameter);
    keepAbove(35.0, paint.a);
    float sun = shadowedSun(normalize(fragNormal));
    return vec4(paint.rgb * fragColor.rgb * daylight(sun), paint.a);
}
vec4 fadingProp() {
    vec4 paint = texture(texAlbedo, fragUV);
    paint.a *= fragMaterialParameter * leftOf(2.0, 0.145);
    keepAbove(35.0, paint.a);
    float sun = shadowedSun(normalize(fragNormal));
    return vec4(paint.rgb * daylight(sun), paint.a);
}
// Bumps in the plain sun, which no shadow reaches.
vec3 openLight() {
    return daylight(sunOn(bumped(texture(texNormal, fragUV2))));
}
// Small plants. An engine picture dissolves them; one that is whole reads 1 there.
vec4 clutter() {
    vec4 paint = texture(texAlbedo, fragUV);
    paint.a *= 0.5 + 0.5 * texture(texSecondary, fragUV).a;
    vec3 light = openLight();
    keepAbove(112.0, paint.a);
    return vec4(paint.rgb * light, paint.a);
}
// A wreck is burnt by a picture of noise that lies differently on each.
vec4 wreck() {
    vec3 paint = texture(texAlbedo, fragUV).rgb;
    float lies = fract(0.01 * fragMaterialBirth);
    vec4 noise = texture(texSpecTeam, 5.15 * (fragUV + vec2(lies, -lies)));
    vec3 burnt = noise.g < 0.22 ? 2.5 * (paint + noise.r + noise.a) : vec3(2.0);
    return vec4(paint * openLight() * noise.b * burnt, 0.01);
}
// The frame round the map: its picture in the first pass, its glow in the second.
vec4 mapFrame() {
    float glow = texture(texSpecTeam, fragUV).b;
    if (pc.materialPass == 1u) return vec4(0.0, 0.0, 0.0, glow + 0.01);
    vec4 paint = texture(texAlbedo, fragUV);
    float light = mix(sunOn(bumped(texture(texNormal, fragUV2))), 1.0, glow);
    return vec4(light * (paint.rgb + paint.a) + 0.02, 0.0);
}

// ---- Shields -------------------------------------------------------------------------

// A skin of light round a unit: two sliding readings of one picture multiplied, and a slow
// third that dims it all.
vec4 lightSkin(sampler2D picture, vec4 tint, float strength,
               vec2 near, vec4 nearSpeed, vec2 dimming) {
    float spark = strength
        * texture(picture, slid(near.x * fragUV, nearSpeed.xy)).r
        * texture(picture, slid(near.y * fragUV, nearSpeed.zw)).b;
    float dim = texture(picture, slid(dimming.x * fragUV, vec2(dimming.y, 0.0))).g;
    return (tint + spark) * vec4(vec3(dim), min(dim, 0.65) + spark);
}
const vec4 VIOLET = vec4(0.5, 0.5, 1.0, 1.0), JADE = vec4(0.4, 1.0, 0.6, 0.8);
const vec4 SKIN_SPEED = vec4(0.005, 0.02, -0.008, 0.008);
const vec2 SKIN_SCALE = vec2(0.5, 4.0), SKIN_DIM = vec2(0.01, -0.0018);

// The domes read all their pictures at the first set of coordinates. The model of FAF 3841 has nothing in
// the second one; the game's own and that of 3836 have the same in both.
vec4 uefDome() {
    vec4 frame = texture(texAlbedo, fragUV);
    vec2 cloud = texture(texAlbedo, slid(3.0 * fragUV, vec2(0.0003, 0.005))).rg;
    vec3 grain = texture(texSpecTeam, slid(6.0 * fragUV, vec2(-0.0003, -0.0008))).rgb;
    vec3 bump = overBumped(
        2.0 * texture(texSecondary, slid(32.0 * fragUV, vec2(-0.001, -0.005))).ga - 1.0);
    float body = dot(bump, cloud.rgr);

    // Three comparisons sort the noise into eight opacities. Four of them swing.
    const vec2 HAZE[8] = vec2[8](
        vec2(0.37, 0.09), vec2(0.02, 0.0), vec2(0.1, 0.0), vec2(0.025, 0.0),
        vec2(0.01, 0.09), vec2(0.2, 0.0), vec2(0.05, -0.05), vec2(0.12, 0.0));
    bool thin = grain.g <= cloud.r;
    bool second = thin ? grain.b >= cloud.g : grain.r >= cloud.r;
    bool third = thin ? (second ? body + 0.25 >= bump.z : bump.z >= cloud.r)
                      : (second ? grain.b >= cloud.r : grain.g >= cloud.g);
    vec2 haze = HAZE[(thin ? 4 : 0) + (second ? 2 : 0) + (third ? 1 : 0)];

    vec4 dome = vec4(body, body, body + 0.4,
                     haze.x + haze.y * swell(0.01, scene.eye.w));
    // Hurt, it beats in red.
    float beat = (1.0 - fragMaterialParameter) * swell(0.06, scene.eye.w);
    dome += beat * (0.5 * dome + vec4(0.25, 0.0, 0.0, 0.025));
    dome += 0.95 * frame.b;
    dome.a *= frame.a;
    return dome; // below zero in places, which the target clamps before it blends
}

vec4 cybranDome() {
    bool outer = pc.materialPass == 1u;
    vec4 ring = texture(texAlbedo, slid(fragUV, vec2(outer ? 0.01 : -0.01, 0.0)));
    vec3 cells = texture(texAlbedo, slid(fragUV, vec2(-0.002, 0.0))).rgb;
    float speck = texture(texSpecTeam,
                          slid((outer ? 4.0 : 2.0) * fragUV, vec2(0.0, 0.0012))).b;
    vec2 veil = texture(texSpecTeam,
                        slid(fragUV, vec2(0.001, outer ? -0.003 : -0.0015))).gb;

    float shine = (cells.g - veil.y) * speck * ring.a;
    vec3 dome = vec3(0.05, 0.0, 0.3)
              + shine - 3.0 * cells.b * ring.a * veil.x * veil.x;
    // Hurt, it beats in red.
    dome = mix(dome, vec3(shine + 0.2, shine, shine),
               (1.0 - clamp(fragMaterialParameter, 0.0, 1.0))
                   * swell(0.06, fragMaterialAge));
    float lines = ring.r + cells.r;
    dome += 0.1 * lines + ring.a - 1.0;
    // Where it is nearly black it gets a colour of its own.
    float total = dot(dome, vec3(1.0));
    if (total < 0.1) dome = vec3(0.15, 0.15, 0.3);
    else if (total < 0.2) dome = vec3(speck);
    dome.b += 0.3 * lines;
    return vec4(dome, 0.17 + 0.2 * lines);
}

vec4 aeonDome() {
    vec4 bands = texture(texAlbedo, fragUV);
    float ripple = texture(texSpecTeam, slid(12.0 * fragUV, vec2(0.0, 0.032))).r
                 * texture(texSpecTeam, slid(8.0 * fragUV, vec2(0.012, -0.032))).r;
    Facet f = facet(bumped(
        texture(texNormal, slid(12.0 * fragUV, vec2(0.0, 0.0048)))));
    vec3 sky = skyMirrored(f);
    // The eye in its own mirror: bright where the dome faces it.
    float facing = clamp(2.0 * f.toEye * f.toEye - dot(f.eye, f.eye), 0.0, 1.0);

    ripple *= (0.6 + 0.7 * swell(0.015, scene.eye.w))
            * (2.0 + 0.2 * swell(0.0045, scene.eye.w));
    vec3 dome = (sky + 0.6 * facing - bands.g) * ripple
              * (1.0 + 0.65 * f.normal) * sky * bands.a;
    // It reddens by the square of its health, a tenth of the way at most.
    float health = fragMaterialParameter;
    dome = mix(dome, vec3(0.7, 0.3, 0.3), 0.1 - 0.1 * health * health);
    return vec4(dome, dot(sky, vec3(0.17675)) + 0.5 * bands.b);
}

vec4 seraphimDome() {
    vec3 normal = bumped(texture(texNormal, slid(11.0 * fragUV, vec2(-0.005, -0.045))));
    vec2 bend = 0.1 * texture(texNormal, slid(fragUV, vec2(0.003, -0.0045))).rb;
    vec3 pattern = texture(texSpecTeam,
        slid(5.0 * fragUV, vec2(-0.00153, -0.0159)) + bend).rgb;
    float level = abs(cos(normal.y));
    // It thins out toward its top.
    float height = abs(normalize(fragNormal).y);
    float thin = 1.0 - max(height - 0.753, 0.0) * (0.7 / 0.247);
    float opacity = 0.3 * abs(facet(normal).toEye) + max(level - 0.547, 0.0);
    return vec4(level * level * pattern * vec3(0.425, 0.76274, 1.0),
                1.75 * thin * opacity);
}

vec4 uefHit() {
    float age = fragMaterialAge;
    vec2 at = fragUV - vec2(0.003 * age, 0.15 + age * (0.1 - 0.0075 * age));
    vec2 ring = texture(texSpecTeam, 0.25 * fragUV).rg;
    float opacity = texture(texAlbedo, at).g * texture(texSpecTeam, fragUV).a
                  * (ring.r + ring.g) * leftOf(2.0, 0.2);
    return vec4(ring.rr, ring.r + 0.5, opacity);
}
vec4 cybranHit() {
    vec4 fixedOne = texture(texSpecTeam, fragUV);
    vec4 sliding = texture(texSpecTeam, slid(fragUV, vec2(-0.003, -0.06)));
    float spots = texture(texSpecTeam,
        vec2(fragUV.x + fract(-0.01 * fragMaterialBirth), fragUV.y)).r;
    return vec4(vec3(sliding.r + fixedOne.g),
                4.5 * sliding.b * spots * fixedOne.a * leftOf(6.0, 0.15));
}

// ---- Explosions and other effects -----------------------------------------------------

// Two pictures cross over while they slide, then dissolve through the holes of a third.
vec4 explosion() {
    vec2 first = slid(fragUV, vec2(0.0, 0.0036));
    vec2 later = slid(fragUV, vec2(0.0, 0.0216));
    vec4 fire = texture(texSpecTeam, later);
    vec4 ash = texture(texNormal, later);
    vec4 seen = vec4(mix(texture(texAlbedo, first).rgb, fire.rgb, fire.a), 1.0);
    seen.rgb *= leftOf(0.375, 0.035);
    float past = fragMaterialAge - 10.0;
    if (past >= 0.0) {
        float left = leftOf(10.0, 0.12);
        seen.rgb += ash.rgb * min(0.035 * past, 1.0);
        seen.a = ash.a > left ? 0.0 : ash.a + left;
    }
    keepAbove(64.0, seen.a);
    return seen;
}
// The head of a UEF nuke: smoke from three sizes of one picture, burning in the smallest.
vec4 nukeHead() {
    float rise = 0.0225 * fragMaterialAge;
    vec4 base = texture(texAlbedo, fragUV);
    vec4 small = texture(texNormal, vec2(6.0 * fragUV.x, 6.0 * fragUV.y + rise));
    vec4 middle = texture(texNormal, vec2(4.0 * fragUV.x, 4.0 * fragUV.y + rise));
    vec4 large = texture(texNormal, vec2(0.25 * fragUV.x, 0.25 * fragUV.y + 0.08 * rise));
    float smoke = 0.125 * middle.g + 0.425 * small.b + 0.25 * (large.r + large.b);
    vec4 seen = vec4((0.5 * base.rgb + smoke) * middle.g + small.b,
                     base.a * leftOf(50.0, 0.015));
    // From tick 20 it is eaten away where the smoke is thick.
    if (fragMaterialAge >= 20.0 && small.a * middle.b * small.g >= base.a)
        seen.a = 0.0;
    seen.a *= small.g;
    keepAbove(15.0, seen.a);
    return seen;
}
// Its clouds: one sliding picture behind the holes of a still one.
vec4 nukeCloud(float scale, float speed, float lasts) {
    vec4 cloud = texture(texAlbedo, slid(scale * fragUV, vec2(0.0, speed)));
    cloud.a *= texture(texNormal, fragUV).g * leftOf(lasts, 0.025);
    return cloud;
}
// The shipped clouds are given an opacity of zero, and have no normal to be lit by.
vec4 cloud() {
    vec4 paint = texture(texAlbedo, fragUV);
    return vec4(paint.rgb * daylight(0.0),
                paint.a * fragMaterialParameter * leftOf(180.0, 0.025));
}
vec4 plainEffect() {
    vec2 at = vec2(fragUV.x, 3.0 * (fragUV.y + 0.0008 * fragMaterialAge));
    return vec4(texture(texAlbedo, at).rgb,
                (1.0 - texture(texAlbedo, fragUV).a) * leftOf(180.0, 0.025));
}
vec4 phalanx() {
    vec4 one = texture(texAlbedo, slid(fragUV, vec2(-0.05, 0.0)));
    vec3 two = texture(texNormal, slid(fragUV, vec2(-0.05, -0.025))).rgb;
    return vec4(0.2 * one.a * (one.rgb + two), 0.2);
}
vec4 quantumGate() {
    vec3 one = texture(texAlbedo, slid(fragUV, vec2(0.0, 0.025))).rgb;
    vec3 two = texture(texNormal, slid(4.0 * fragUV, vec2(0.025))).rgb;
    return vec4(one - two, 0.4 * texture(texAlbedo, fragUV).a);
}
// A glow that is added to what is behind it. How far it has come up is in the instance.
vec4 mote() {
    vec4 glow = texture(texAlbedo, fragUV);
    return vec4(3.0 * fragColor.a * glow.rgb, glow.a);
}
// The marks of an order and of a rally point. How much is left of one is in the instance.
vec4 orderMark() {
    vec4 mark = texture(texAlbedo, fragUV);
    mark.a *= fragColor.a;
    keepAbove(35.0, mark.a);
    return mark;
}

// Nothing of the textures or of their holes, only the tint of the instance in the light.
vec4 tinted(float opacity) {
    return vec4(fragColor.rgb * daylight(sunOn(normalize(fragNormal))), opacity);
}

vec4 seen() {
    // A building in hand, or a unit of a formation.
    if (fragGhost > 0.5) return tinted(0.2);

    bool over = pc.materialPass == 1u;
    switch (family()) {
    case VertexNormal: return rock();
    case Flat: return unlitProp();
    case AlphaFade: return fadingProp();
    case Clutter:
    case UndulatingClutter: return clutter();
    case Wreckage: return wreck();
    case MapImager: return mapFrame();
    case EditorMarker: return tinted(1.0);
    case NormalMappedTerrain:
        return vec4(texture(texAlbedo, fragUV).rgb * fragColor.rgb * openLight(),
                    alphaOr(0.01));

    case Seraphim: return seraphim();
    case SeraphimBuild: return seraphimSite();
    case UEFBuildCube: return uefSiteBox();
    case CybranBuild: if (over) return cybranSiteSkin(); break;
    case UEFBuild: if (over) return uefSiteSkin(); break;
    case AeonBuild:
    case AeonBuildNoAnimation: if (over) return aeonSiteSkin(); break;

    case ShieldFill: return vec4(0.0); // for its depth alone, no colour is written
    case ShieldUEF: return uefDome();
    case ShieldCybran: return cybranDome();
    case ShieldAeon: return aeonDome();
    case ShieldSeraphim: return seraphimDome();
    case ShieldImpact: return uefHit();
    case CybranShieldImpact: return cybranHit();
    case PhaseShield:
        if (over)
            return lightSkin(texLookup, VIOLET, 1.0, SKIN_SCALE, SKIN_SPEED, SKIN_DIM);
        break;
    case SeraphimPersonalShield:
        if (over)
            return lightSkin(texSecondary, VIOLET, 1.0, SKIN_SCALE, SKIN_SPEED, SKIN_DIM);
        return seraphim();
    case AeonPhaseShield:
        if (over)
            return lightSkin(texLookup, JADE, 0.75, vec2(2.0, 8.0),
                             vec4(0.005, 0.02, -0.02, 0.02), vec2(0.03, -0.001));
        break;

    case Explosion: return explosion();
    case NukeUEF: return nukeHead();
    case OuterCloud:
    case NukeEMP: return nukeCloud(1.0, -0.008, 180.0);
    case NukeQuantum: return nukeCloud(0.5, -0.006, 150.0);
    case Cloud: return cloud();
    case Effect: return plainEffect();
    case PhalanxEffect: return phalanx();
    case UEFQuantumGate: return quantumGate();
    case CommandFeedbackStill: return texture(texAlbedo, fragUV);
    case CommandFeedback: return orderMark();
    case SonanceFade: return mote();
    }
    return painted();
}

void main() {
    // The picture for the water has nothing in it that is below the surface.
    if (forWater() && fragWorldPos.y < scene.waterParams.x) discard;
    outColor = seen();
    outColor.rgb = distanceFog(outColor.rgb);
}
)glsl";

const char* decal_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(5) OSC_GROUND(6) R"glsl(
layout(push_constant) uniform PushConstants {
    uint decalType;
    float decalAlpha;
    vec2 mapSize;
)glsl" OSC_MARK R"glsl(
} pc;

layout(location = 0) out vec2 fragUV;
layout(location = 1) out vec3 fragWorldPos;
)glsl" OSC_MARK_PLACE R"glsl(
void main() {
    vec3 worldPos = groundPoint();
    // Type 4 floats: where the ground is under water, its mark lies on the water.
    if (pc.decalType == 4u && worldPos.y < scene.waterParams.x)
        worldPos.y = scene.waterParams.x + 0.01;
    gl_Position = scene.viewProj * vec4(worldPos, 1.0);
    fragUV = markPlace(worldPos);
    fragWorldPos = worldPos;
}
)glsl";

// What the fragment programs of the marks begin with.
#define OSC_MARK_PICTURE \
"layout(push_constant) uniform PushConstants {\n" \
"    uint decalType;\n" \
"    float decalAlpha;\n" \
"    vec2 mapSize;\n" \
"} pc;\n" \
"layout(set = 0, binding = 0) uniform sampler2D texAlbedo;\n" \
"layout(set = 1, binding = 0) uniform sampler2D texDecalMask;\n" \
"layout(location = 0) in vec2 fragUV;\n" \
"layout(location = 1) in vec3 fragWorldPos;\n" \
"layout(location = 0) out vec4 outColor;\n"

const char* decal_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(5) OSC_MARK_PICTURE R"glsl(
layout(set = 2, binding = 0) uniform sampler2D texSpecular;
)glsl" OSC_LIT_GROUND(3) OSC_SUN_MASK(4) OSC_DISTANCE_FOG R"glsl(
void main() {
    vec4 paint = texture(texAlbedo, fragUV);
    // Of the second picture only alpha counts, how much the mark shines, even
    // where the file is named after normals.
    float shine = texture(texSpecular, fragUV).a * scene.specularColor.a;
    float alpha = paint.a * texture(texDecalMask, fragUV).a * pc.decalAlpha;
    if (alpha < 0.01) discard;

    vec3 normal = normalize(normalUnderPixel());
    float facing = dot(scene.sun.xyz, normal);
    paint.rgb += sunGlint(fragWorldPos, normal, facing) * shine * scene.specularColor.rgb;
    paint.rgb *= groundLight(clamp(facing, 0.0, 1.0) * sunReaches(fragWorldPos), 0.0);
    paint.rgb = underWater(paint.rgb, fragWorldPos.xz / max(pc.mapSize, vec2(1.0)));
    outColor = vec4(distanceFog(paint.rgb), alpha);
}
)glsl";

// The marks on the water have the light of an open place, without shadows.
const char* decal_water_albedo_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(5) OSC_MARK_PICTURE OSC_DISTANCE_FOG R"glsl(
void main() {
    vec4 paint = texture(texAlbedo, fragUV);
    float alpha = paint.a * texture(texDecalMask, fragUV).r * pc.decalAlpha;
    if (alpha < 0.01) discard;
    outColor = vec4(distanceFog(paint.rgb * scene.sun.w), alpha);
}
)glsl";

// Adds to the picture's alpha only, which is what the bloom goes by.
const char* decal_glow_frag = R"glsl(
#version 450
)glsl" OSC_MARK_PICTURE R"glsl(
void main() {
    float glow = texture(texAlbedo, fragUV).a * texture(texDecalMask, fragUV).r;
    outColor = vec4(0.25 * glow * pc.decalAlpha);
}
)glsl";

// Covers what glows with ground that does not, so it has no soft edge. It is
// lit as the older maps' ground is, but always as if nothing stood in the light.
const char* decal_glow_mask_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(5) OSC_MARK_PICTURE R"glsl(
layout(set = 2, binding = 0) uniform sampler2D texSpecular;
)glsl" OSC_LIT_GROUND(3) OSC_DISTANCE_FOG R"glsl(
void main() {
    vec4 paint = texture(texAlbedo, fragUV);
    float shine = texture(texSpecular, fragUV).r * scene.specularColor.x;
    float alpha = paint.a * texture(texDecalMask, fragUV).r * pc.decalAlpha;
    if (alpha < 0.90) discard;

    vec3 normal = normalUnderPixel();
    float facing = dot(scene.sun.xyz, normal);
    float glint = sunGlint(fragWorldPos, normal, facing) * shine;
    vec3 lit = groundLight(clamp(facing, 0.0, 1.0), glint) * paint.rgb;
    lit = underWater(lit, fragWorldPos.xz / max(pc.mapSize, vec2(1.0)));
    outColor = vec4(distanceFog(lit), 0.01);
}
)glsl";

// -- Shadows --

const char* shadow_vert = R"glsl(
#version 450
)glsl" OSC_GROUND(0) R"glsl(
layout(push_constant) uniform PushConstants {
    mat4 lightViewProj;
} pc;

void main() {
    gl_Position = pc.lightViewProj * vec4(groundPoint(), 1.0);
}
)glsl";

const char* shadow_mesh_vert = R"glsl(
#version 450
)glsl" OSC_MESH_FAMILIES R"glsl(
layout(push_constant) uniform PushConstants {
    mat4 lightViewProj;
    uint boneBase;
    uint bonesPerInst;
    uint materialFamily;
    float time;
    uint depthClip;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 8) in uvec4 inBoneIndices;
layout(location = 9) in vec3 inBinormal;
layout(location = 10) in vec3 inTangent;

layout(location = 3) in mat4 inModel;
layout(location = 14) in float inMaterialParameter;

layout(location = 0) out vec2 fragUV;

)glsl" OSC_MESH_POSE(0) R"glsl(
void main() {
    // Of the shapes that mesh_vert changes the game's shadows follow two: the growing site
    // and the tree in the wind.
    vec4 own = vec4(inPosition, 1.0);
    if (pc.materialFamily == SeraphimBuild) own.xyz *= seraphimSize(inMaterialParameter);

    vec4 world = inModel * own;
    if (pc.bonesPerInst > 0u)
        world = inModel * (boneOf(pc.boneBase, pc.bonesPerInst, inBoneIndices.x) * own);
    vec3 root = inModel[3].xyz;
    if (pc.materialFamily == UndulatingNormalMappedAlpha
        || pc.materialFamily == BloatingNormalMappedAlpha)
        world.xz += gust(inPosition.y, 0.003, 0.05 * pc.time, root);
    if (astray(world.xyz, root)) world = inModel * own;

    fragUV = inUV;
    gl_Position = pc.lightViewProj * world;
}
)glsl";

const char* shadow_mesh_frag = R"glsl(
#version 450

layout(push_constant) uniform PushConstants {
    mat4 lightViewProj;
    uint boneBase;
    uint bonesPerInst;
    uint materialFamily;
    float time;
    uint depthClip; // 1 for the techniques DepthClip and UndulatingDepthClip
} pc;

layout(set = 1, binding = 0) uniform sampler2D texAlbedo;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out float outMask;

void main() {
    // The holes of the texture and nothing else: a half-reclaimed tree casts its whole shadow.
    outMask = 0.0;
    if (pc.depthClip != 0u && texture(texAlbedo, fragUV).a < 0.5) discard;
}
)glsl";

const char* shadow_unit_vert = R"glsl(
#version 450

layout(push_constant) uniform PushConstants {
    mat4 lightViewProj;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;  // unused, as is the colour: the layout is the cube's

layout(location = 2) in vec3 inInstancePos;
layout(location = 3) in float inScale;
layout(location = 4) in vec4 inColor;

void main() {
    gl_Position = pc.lightViewProj * vec4(inPosition * inScale + inInstancePos, 1.0);
}
)glsl";

const char* shadow_frag = R"glsl(
#version 450
layout(location = 0) out float outMask;
void main() { outMask = 1.0; }
)glsl";

const char* shadow_occluder_frag = R"glsl(
#version 450
layout(location = 0) out float outMask;
void main() { outMask = 0.0; }
)glsl";

const char* shadow_blur_vert = R"glsl(
#version 450
layout(location = 0) out vec2 fragUV;
void main() {
    // One triangle twice the size of the target.
    fragUV = vec2(gl_VertexIndex == 1 ? 2.0 : 0.0, gl_VertexIndex == 2 ? 2.0 : 0.0);
    gl_Position = vec4(2.0 * fragUV - 1.0, 0.0, 1.0);
}
)glsl";

const char* shadow_blur_frag = R"glsl(
#version 450
layout(set = 0, binding = 0) uniform sampler2D sourceMask;
layout(push_constant) uniform PushConstants {
    uint vertical;
} pc;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out float outMask;

// The mask on both sides of this texel.
float pairAt(vec2 side) {
    return texture(sourceMask, fragUV - side).r + texture(sourceMask, fragUV + side).r;
}

void main() {
    // Sixteenths. Across, 1 4 6 4 1 from whole texels. Down, 2 6 6 2 from between two texels,
    // where the linear sampler of that pass gives their mean.
    vec2 texel = 1.0 / vec2(textureSize(sourceMask, 0));
    if (pc.vertical == 0u) {
        vec2 right = vec2(texel.x, 0.0);
        outMask = 0.375 * texture(sourceMask, fragUV).r + 0.25 * pairAt(right)
                + 0.0625 * pairAt(2.0 * right);
    } else {
        vec2 down = vec2(0.0, 0.5 * texel.y);
        outMask = 0.375 * pairAt(down) + 0.125 * pairAt(3.0 * down);
    }
}
)glsl";

// -- The interface --

// The corner of a quad that a vertex is: two triangles, six vertices, no buffer.
// The bits of 0x16 are the vertices on the right, those of 0x34 the ones below.
#define OSC_QUAD \
"vec2 quadCorner() {\n" \
"    return vec2((uvec2(0x16u, 0x34u) >> uint(gl_VertexIndex)) & 1u);\n" \
"}\n"

// A quad per instance, in pixels. The program says in pc how large its view is.
#define OSC_SCREEN_QUAD \
"layout(location = 0) in vec4 inRect;    // x, y, w, h\n" \
"layout(location = 1) in vec4 inUVRect;  // u0, v0, u1, v1\n" \
"layout(location = 2) in vec4 inColor;\n" \
OSC_QUAD \
"vec4 onScreen(vec2 pixel) {\n" \
"    return vec4(pixel / vec2(pc.viewportWidth, pc.viewportHeight) * 2.0 - 1.0, 0.0, 1.0);\n" \
"}\n"

const char* ui_vert = R"glsl(
#version 450

layout(push_constant) uniform PushConstants {
    float viewportWidth;
    float viewportHeight;
} pc;
)glsl" OSC_SCREEN_QUAD R"glsl(
layout(location = 0) out vec2 fragUV;
layout(location = 1) out vec4 fragColor;

void main() {
    vec2 corner = quadCorner();
    gl_Position = onScreen(inRect.xy + corner * inRect.zw);
    fragUV = mix(inUVRect.xy, inUVRect.zw, corner);
    fragColor = inColor;
}
)glsl";

const char* ui_frag = R"glsl(
#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(texSampler, fragUV) * fragColor;
    if (outColor.a < 0.01) discard;
}
)glsl";

// The colours of an icon are a key: what is nearer to mid-grey than one half is
// the plate and takes the team's colour. The black glyph and the white pin are
// farther away and stay. StrategicIconRenderer::texel_takes_team_colour() says
// the same on the CPU.
const char* strategic_icon_frag = R"glsl(
#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(texSampler, fragUV);
    if (outColor.a <= 0.0) discard;
    vec3 fromGrey = outColor.rgb - 0.5;
    if (dot(fromGrey, fromGrey) < 0.25) outColor.rgb = fragColor.rgb;
}
)glsl";

// The bloom's share of a mark, into alpha and without blending: a clear texel
// writes a zero over what was there.
const char* command_glow_frag = R"glsl(
#version 450
layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec4 fragColor;
layout(location = 0) out vec4 outColor;
void main() {
    bool drawn = texture(texSampler, fragUV).a > 0.0;
    outColor = vec4(0.0, 0.0, 0.0, drawn ? fragColor.a : 0.0);
}
)glsl";

// The marks of mass and hydrocarbon. They are drawn once in colour and once more
// for the bloom, whose waves run out from the corner of the screen. The wave is
// worked out at the corners of the mark, as in the original, and not per pixel.
const char* resource_icon_vert = R"glsl(
#version 450

layout(push_constant) uniform PushConstants {
    float viewportWidth;
    float viewportHeight;
    float time;
} pc;
)glsl" OSC_SCREEN_QUAD R"glsl(
layout(location = 0) out vec2 fragUV;
layout(location = 1) out float fragWave;

void main() {
    vec2 corner = quadCorner();
    vec2 pixel = inRect.xy + corner * inRect.zw;
    gl_Position = onScreen(pixel);
    fragUV = mix(inUVRect.xy, inUVRect.zw, corner);
    fragWave = pc.time - 0.0277 * length(pixel);
}
)glsl";

const char* resource_icon_frag = R"glsl(
#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(texSampler, fragUV);
    if (outColor.a <= 0.0) discard;
}
)glsl";

const char* resource_icon_glow_frag = R"glsl(
#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(location = 0) in vec2 fragUV;
layout(location = 1) in float fragWave;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(texSampler, fragUV);
    if (outColor.a <= 0.0) discard;
    float height = sin(fragWave);
    outColor.a *= 0.6 * height * height;
}
)glsl";

// -- Lines on the screen --
// An instance has x0, y0, x1, y1; width, r, g, b; alpha. A thin quad along the line, never the
// box around it.

const char* line_vert = R"glsl(
#version 450

layout(push_constant) uniform PushConstants {
    float viewportWidth;
    float viewportHeight;
    float uOffset;       // how far the dashes have run, in pictures
} pc;

layout(location = 0) in vec4 inLine;    // x0, y0, x1, y1 (pixels)
layout(location = 1) in vec4 inParams;  // thickness (px), r, g, b
layout(location = 2) in vec2 inOpts;    // alpha, pixels per picture (0 = solid)

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec2 fragUV;
)glsl" OSC_QUAD R"glsl(
void main() {
    vec2 corner = quadCorner(); // x along the line, y across it
    vec2 way = inLine.zw - inLine.xy;
    float len = length(way);
    vec2 across = len > 1e-4 ? vec2(-way.y, way.x) / len : vec2(0.0, 1.0);
    vec2 at = mix(inLine.xy, inLine.zw, corner.x)
            + across * (inParams.x * (corner.y - 0.5));

    gl_Position = vec4(at / vec2(pc.viewportWidth, pc.viewportHeight) * 2.0 - 1.0, 0.0, 1.0);
    fragColor = vec4(inParams.yzw, inOpts.x);
    // Dashes run towards the end of the line. A solid line reads the middle of a
    // white picture.
    fragUV = inOpts.y > 0.0 ? vec2(corner.x * len / inOpts.y - pc.uOffset, corner.y)
                            : vec2(0.5);
}
)glsl";

const char* line_frag = R"glsl(
#version 450

layout(set = 0, binding = 0) uniform sampler2D texSampler;

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragUV;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = texture(texSampler, fragUV) * fragColor;
    if (outColor.a < 0.01) discard;
}
)glsl";

// -- Particles --

// The unit vector in the plane of the picture that is square to a direction, for
// what is as wide as it looks from here. A direction that points at the eye has
// none, and what lies along it no width.
#define OSC_ACROSS_SIGHT \
"vec3 acrossSight(vec3 way) {\n" \
"    vec2 seen = vec2(dot(way, scene.camRight.xyz), dot(way, scene.camUp.xyz));\n" \
"    float size = length(seen);\n" \
"    seen = size > 0.000001 ? seen / size : vec2(0.0);\n" \
"    return scene.camUp.xyz * seen.x - scene.camRight.xyz * seen.y;\n" \
"}\n"

#define OSC_PARTICLE \
OSC_SCENE_UBO(2) \
"// The view is in the scene's block (set 2). One of these for each particle.\n" \
"layout(location = 0) in vec3 inPos;       // world position\n" \
"layout(location = 1) in float inSize;     // billboard half-extent\n" \
"layout(location = 2) in float inRotation; // rotation in radians\n" \
"layout(location = 3) in float inLifeFraction;\n" \
"layout(location = 4) in float inRampSelection;\n" \
"layout(location = 5) in float inFacing;   // ParticleFacing\n" \
"layout(location = 6) in vec2 inUVOffset;  // texture frame offset\n" \
"layout(location = 7) in vec2 inUVSize;    // texture frame size\n" \
"layout(location = 8) in vec3 inAxis;      // what an aligned quad points along\n" \
"\n" \
"layout(location = 0) out vec2 fragUV;\n" \
"layout(location = 1) out vec2 rampUV;\n" \
OSC_QUAD OSC_ACROSS_SIGHT \
"void placeParticle() {\n" \
"    vec2 corner = quadCorner();\n" \
"    vec2 arm = corner * 2.0 - 1.0;\n" \
"    vec3 right = scene.camRight.xyz;\n" \
"    vec3 up = scene.camUp.xyz;\n" \
"    if (inFacing > 1.5) {\n" \
"        // Along the way it flies, and shorter when that is towards the eye. It\n" \
"        // does not turn.\n" \
"        float way = length(inAxis);\n" \
"        if (way > 0.000001) up = inAxis / way;\n" \
"        right = acrossSight(up);\n" \
"    } else {\n" \
"        bool inFlat = inFacing > 0.5;\n" \
"        if (inFlat) {\n" \
"            right = vec3(1.0, 0.0, 0.0);\n" \
"            up = vec3(0.0, 0.0, 1.0);\n" \
"        }\n" \
"        float c = cos(inRotation), s = sin(inRotation);\n" \
"        arm = mat2(c, s, -s, c) * arm;\n" \
"    }\n" \
"    arm *= inSize;\n" \
"    gl_Position = scene.viewProj * vec4(inPos + right * arm.x + up * arm.y, 1.0);\n" \
"\n" \
"    fragUV = inUVOffset + corner * inUVSize;\n" \
"    rampUV = vec2(inLifeFraction, inRampSelection);\n" \
"}\n"

const char* particle_vert = R"glsl(
#version 450
)glsl" OSC_PARTICLE R"glsl(
void main() { placeParticle(); }
)glsl";

// For a particle that bends what is behind it, also where on the screen its corner is.
// Between the corners that goes by the depth, as in the original, so a ring that lies on
// the ground bends the picture more than one that faces the camera.
const char* particle_bend_vert = R"glsl(
#version 450
)glsl" OSC_PARTICLE R"glsl(
layout(location = 2) out vec2 onScreen;
void main() {
    placeParticle();
    onScreen = 0.5 + 0.5 * gl_Position.xy / gl_Position.w;
}
)glsl";

// There is no alpha test here: half of the blend modes add or multiply the colour
// whatever alpha says.
const char* particle_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) R"glsl(

layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 0) uniform sampler2D rampSampler;

layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec2 rampUV;

layout(location = 0) out vec4 outColor;

)glsl" OSC_DISTANCE_FOG R"glsl(
void main() {
    // The picture repeats sideways only, for its frames, and the ramp not at all.
    // The sampler repeats both, so the coordinates are clamped here.
    vec4 texColor = texture(texSampler, vec2(fragUV.x, clamp(fragUV.y, 0.0, 1.0)));
    vec4 rampColor = texture(rampSampler, clamp(rampUV, 0.0, 1.0));
    outColor = texColor * rampColor;
    outColor.rgb = distanceFog(outColor.rgb);
}
)glsl";

// It has no colour of its own. Red and green of its picture say from where beside it the
// scene is seen, half being straight on and the ends half a hundredth of the screen away.
// It comes after the fog, so it has none.
const char* particle_bend_frag = R"glsl(
#version 450
layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(set = 1, binding = 0) uniform sampler2D rampSampler;
layout(set = 3, binding = 0) uniform sampler2D sceneBehind;
layout(location = 0) in vec2 fragUV;
layout(location = 1) in vec2 rampUV;
layout(location = 2) in vec2 onScreen;
layout(location = 0) out vec4 outColor;

void main() {
    vec4 lens = texture(texSampler, vec2(fragUV.x, clamp(fragUV.y, 0.0, 1.0)));
    outColor.a = lens.a * texture(rampSampler, clamp(rampUV, 0.0, 1.0)).a;
    outColor.rgb = texture(sceneBehind, onScreen + (lens.xy - 0.5) / 100.0).rgb;
}
)glsl";

const char* beam_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) R"glsl(
layout(location=0) in vec3 inPos;
layout(location=1) in vec3 inDirection;
layout(location=2) in float inHalfWidth;
layout(location=3) in vec4 inColor;
layout(location=4) in vec4 inUVScroll; // where it begins, and how far it runs in a tick
layout(location=0) out vec2 uv;
layout(location=1) out vec4 color;
)glsl" OSC_ACROSS_SIGHT R"glsl(
void main() {
    gl_Position=scene.viewProj*vec4(inPos+acrossSight(inDirection)*inHalfWidth,1.0);
    uv=inUVScroll.xy+inUVScroll.zw*scene.eye.w;
    color=inColor;
}
)glsl";
const char* beam_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) R"glsl(
layout(set=0,binding=0) uniform sampler2D beamTexture;
layout(location=0) in vec2 uv;
layout(location=1) in vec4 color;
layout(location=0) out vec4 outColor;
)glsl" OSC_DISTANCE_FOG R"glsl(
void main() {
    outColor=texture(beamTexture,uv)*color;
    outColor.rgb = distanceFog(outColor.rgb);
    // A beam is added to the picture: with no alpha at all it is still seen.
}
)glsl";

// A ribbon is one strip of triangles with two vertices for each place it has
// passed. Its width is square to the line from the eye to that place.
const char* particle_trail_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) R"glsl(
layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inDirection;
layout(location = 2) in float inAgeFraction;
layout(location = 3) in float inRepeatV;
layout(location = 4) in float inHalfWidth;
layout(location = 5) in float inSide;

layout(location = 0) out vec2 repeatUV;
layout(location = 1) out vec2 rampUV;

void main() {
    vec3 toEye = scene.eye.xyz - inPos;
    float eyeLength = length(toEye);
    toEye = eyeLength > 0.000001 ? toEye / eyeLength : vec3(0.0, 1.0, 0.0);
    vec3 sideDirection = cross(toEye, inDirection);
    float sideLength = length(sideDirection);
    if (sideLength <= 0.000001) {
        sideDirection = cross(scene.camUp.xyz, inDirection);
        sideLength = length(sideDirection);
    }
    sideDirection = sideLength > 0.000001
        ? sideDirection / sideLength : scene.camRight.xyz;
    float sideSign = inSide * 2.0 - 1.0;
    vec3 worldPos = inPos + sideDirection * sideSign * inHalfWidth;
    gl_Position = scene.viewProj * vec4(worldPos, 1.0);

    repeatUV = vec2(inSide, inRepeatV);
    rampUV = vec2(inAgeFraction, inSide);
}
)glsl";

const char* particle_trail_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(2) R"glsl(
layout(set = 0, binding = 0) uniform sampler2D repeatTexture;
layout(set = 1, binding = 0) uniform sampler2D rampTexture;

layout(location = 0) in vec2 repeatUV;
layout(location = 1) in vec2 rampUV;
layout(location = 0) out vec4 outColor;

)glsl" OSC_DISTANCE_FOG R"glsl(
void main() {
    outColor = texture(repeatTexture, repeatUV) * texture(rampTexture, rampUV);
    outColor.rgb = distanceFog(outColor.rgb);
}
)glsl";

// A ring round a unit is the space between two upright tubes. How far apart they are is worked
// out here from the ring and the widths of its lines (exe 0x007f3820), because the widths
// depend on the zoom of each view.
#define OSC_RANGE_RING \
"layout(location = 1) in vec4 inRing; // x, z, inner radius, outer radius\n" \
"layout(push_constant) uniform Push {\n" \
"    vec4 color;\n" \
"    float innerWidth;\n" \
"    float outerWidth;\n" \
"    uint part; // 0 what the ring encloses, 1 its inner line, 2 its outer line\n" \
"    uint pad;\n" \
"} pc;\n" \
"vec2 ringRadii() {\n" \
"    return pc.part == 0u   ? vec2(inRing.z, inRing.w - pc.outerWidth)\n" \
"           : pc.part == 1u ? vec2(inRing.z, inRing.z + pc.innerWidth)\n" \
"                           : vec2(inRing.w - pc.outerWidth, inRing.w);\n" \
"}\n"

const char* range_tube_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) OSC_RANGE_RING R"glsl(
layout(location = 0) in vec4 inVertex; // w: 0 on the inner circle, 1 on the outer
void main() {
    vec2 radii = ringRadii();
    vec2 at = inVertex.xz * mix(radii.x, radii.y, inVertex.w) + inRing.xy;
    gl_Position = scene.viewProj * vec4(at.x, inVertex.y, at.y, 1.0);
}
)glsl";

// A piece of a tube, which has to meet the ground at the same pixels as the whole one.
const char* range_piece_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) OSC_RANGE_RING R"glsl(
layout(location = 0) in vec3 inVertex; // at the second end, y, on the outer circle
layout(location = 2) in vec4 inEnds;   // the directions of the two ends
void main() {
    vec2 radii = ringRadii();
    vec2 end = inVertex.x < 0.5 ? inEnds.xy : inEnds.zw;
    vec2 at = end * mix(radii.x, radii.y, inVertex.z) + inRing.xy;
    gl_Position = scene.viewProj * vec4(at.x, inVertex.y, at.y, 1.0);
}
)glsl";

const char* range_screen_vert = R"glsl(
#version 450
void main() {
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

const char* range_color_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { vec4 color; } pc;
layout(location = 0) out vec4 outColor;
void main() { outColor = pc.color; }
)glsl";

const char* square_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 tint;
void main() {
    gl_Position = scene.viewProj * vec4(position, 1.0);
    tint = colour;
}
)glsl";

const char* square_frag = R"glsl(
#version 450
layout(location = 0) in vec4 tint;
layout(location = 0) out vec4 outColor;
void main() { outColor = tint; }
)glsl";

// The corners of a box, two triangles a side, that turn the way VisionRenderer's
// cylinder does: outwards.
const char* boundary_box_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(push_constant) uniform Push { vec4 from; vec4 to; } pc;

void main() {
    // Each side as the corner it begins at and its two edges, whose cross product
    // points out.
    const vec3 origin[6] = vec3[](vec3(0, 0, 0), vec3(1, 0, 0), vec3(0, 0, 0),
                                  vec3(0, 1, 0), vec3(0, 0, 0), vec3(0, 0, 1));
    const vec3 first[6] = vec3[](vec3(0, 0, 1), vec3(0, 1, 0), vec3(1, 0, 0),
                                 vec3(0, 0, 1), vec3(0, 1, 0), vec3(1, 0, 0));
    const vec3 second[6] = vec3[](vec3(0, 1, 0), vec3(0, 0, 1), vec3(0, 0, 1),
                                  vec3(1, 0, 0), vec3(1, 0, 0), vec3(0, 1, 0));
    const vec2 corner[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1),
                                  vec2(0, 0), vec2(1, 1), vec2(0, 1));
    int side = gl_VertexIndex / 6;
    vec2 c = corner[gl_VertexIndex % 6];
    vec3 at = origin[side] + c.x * first[side] + c.y * second[side];
    gl_Position = scene.viewProj * vec4(mix(pc.from.xyz, pc.to.xyz, at), 1.0);
    gl_Position.z += pc.from.w * gl_Position.w;
}
)glsl";

const char* boundary_frag = R"glsl(
#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.0, 0.0, 0.0, 1.0); }
)glsl";

// The sky (effects/sky.fx). SkyRenderer has the push constants and says what is what.
const char* sky_dome_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(location = 0) in vec4 inPoint; // w: how far round
layout(location = 0) out vec2 outPlace;
void main() {
    outPlace = inPoint.wy;
    gl_Position = scene.viewProj * vec4(inPoint.xyz, 1.0);
}
)glsl";

// The colour of the horizon turns into the zenith's by a curve, a picture of four rows: the
// second one says how much of the horizon there is all the way round, the last one how much
// upwards.
const char* sky_air_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { vec4 horizon; vec4 zenith; } pc; // w: a height
layout(set = 1, binding = 0) uniform sampler2D curve;
layout(location = 0) in vec2 inPlace;
layout(location = 0) out vec4 outColor;
void main() {
    float up = clamp((inPlace.y - pc.horizon.w) / (pc.zenith.w - pc.horizon.w), 0.0, 1.0);
    float haze = texture(curve, vec2(inPlace.x, 0.25)).a * texture(curve, vec2(up, 0.75)).a;
    outColor = vec4(mix(pc.zenith.rgb, pc.horizon.rgb, haze), 0.0);
}
)glsl";

// A square that faces the viewer, turned by its own angle.
const char* sky_planet_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(location = 0) in vec4 inPlace; // w: its turn
layout(location = 1) in vec2 inSize;
layout(location = 2) in vec4 inPart;  // of the picture, from its lower left
layout(location = 0) out vec2 outUV;
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1),
                                   vec2(0, 0), vec2(1, 1), vec2(0, 1));
    vec2 corner = corners[gl_VertexIndex];
    outUV = inPart.xy + inPart.zw * corner;
    outUV.y = 1.0 - outUV.y;
    vec2 out_from_middle = inSize * (corner * 2.0 - 1.0);
    float s = sin(inPlace.w), c = cos(inPlace.w);
    vec2 turned = vec2(out_from_middle.x * c - out_from_middle.y * s,
                       out_from_middle.x * s + out_from_middle.y * c);
    vec3 world = inPlace.xyz + turned.x * scene.camRight.xyz + turned.y * scene.camUp.xyz;
    gl_Position = scene.viewProj * vec4(world, 1.0);
}
)glsl";

const char* sky_planet_frag = R"glsl(
#version 450
layout(set = 1, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
void main() { outColor = texture(picture, inUV); }
)glsl";

const char* sky_planet_glow_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { float glow; } pc;
layout(set = 1, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.0, 0.0, 0.0, pc.glow * texture(picture, inUV).a); }
)glsl";

// Each layer lies over the ground plan of the dome, turned into its own direction, and moves
// along it with the match's clock.
const char* sky_cloud_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(push_constant) uniform Push { vec4 color; vec4 layers[4]; vec4 speeds; } pc;
layout(location = 0) in vec4 inPoint;
layout(location = 0) out vec2 outUV[4];
void main() {
    for (int i = 0; i < 4; ++i) {
        vec2 way = pc.layers[i].zw;
        vec2 at = vec2(dot(inPoint.xz, way), inPoint.x * way.y - inPoint.z * way.x);
        outUV[i] = pc.layers[i].xy * (at - scene.eye.w * pc.speeds[i] * way);
    }
    gl_Position = scene.viewProj * vec4(inPoint.xyz, 1.0);
}
)glsl";

const char* sky_cloud_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { vec4 color; } pc; // w: strength
layout(set = 1, binding = 0) uniform sampler2D picture;
layout(location = 0) in vec2 inUV[4];
layout(location = 0) out vec4 outColor;
void main() {
    float dense = texture(picture, inUV[0]).r * texture(picture, inUV[1]).g *
                  texture(picture, inUV[2]).b * texture(picture, inUV[3]).a;
    outColor = clamp(vec4(pc.color.rgb, pc.color.w * dense), 0.0, 1.0);
}
)glsl";

// What an army sees is an upright cylinder per unit. The buffer has one of them;
// an instance says where it stands and how wide it is.
const char* vision_volume_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(0) R"glsl(
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inWorldXZ;
layout(location = 2) in float inRadius;

void main() {
    vec3 world = inPosition;
    world.xz = inWorldXZ + inPosition.xz * inRadius;
    gl_Position = scene.viewProj * vec4(world, 1.0);
}
)glsl";

const char* vision_null_frag = R"glsl(
#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.0); }
)glsl";

const char* vision_overlay_vert = R"glsl(
#version 450
void main() {
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

// Takes a third of the light from what no army of the player's sees. The pipeline
// blends it where the stencil is zero, after the water, and leaves alpha alone.
const char* vision_overlay_frag = R"glsl(
#version 450
layout(location = 0) out vec4 outColor;
void main() { outColor = vec4(0.0, 0.0, 0.0, 0.33); }
)glsl";

// The map of the ground is one flat quad.
const char* cartographic_map_vert = R"glsl(
#version 450
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 map; // width, depth, height of the quad, FAF's effect file
} pc;
layout(location = 0) out vec2 world;
)glsl" OSC_QUAD R"glsl(
void main() {
    world = quadCorner() * pc.map.xy;
    gl_Position = pc.viewProj * vec4(world.x, pc.map.z, world.y, 1.0);
}
)glsl";

// The height at a point, blended from the four samples round it, is looked up in
// a row of 256 colours, whose alpha is the height of the contour line below.
const char* cartographic_map_frag = R"glsl(
#version 450
layout(push_constant) uniform Push {
    mat4 viewProj;
    vec4 map;
} pc;
layout(set = 0, binding = 0) uniform sampler2D elevation;
layout(set = 1, binding = 0) uniform sampler2D lookup;
layout(location = 0) in vec2 world;
layout(location = 0) out vec4 outColor;

float heightAt(ivec2 p) {
    vec2 bytes = texelFetch(
        elevation, clamp(p, ivec2(0), textureSize(elevation, 0) - 1), 0).rg;
    return dot(bytes, vec2(256.0, 1.0)) * (255.0 / 65535.0);
}

void main() {
    vec2 sampled = 0.5 * world; // a sample every second ogrid
    vec2 part = fract(sampled);
    ivec2 p = ivec2(floor(sampled));
    vec2 left = vec2(heightAt(p), heightAt(p + ivec2(0, 1)));
    vec2 right = vec2(heightAt(p + ivec2(1, 0)), heightAt(p + ivec2(1, 1)));
    vec2 rows = mix(left, right, part.x);
    float height = clamp(mix(rows.x, rows.y, part.y) - 0.0001, 0.0, 1.0);
    outColor = texelFetch(lookup, ivec2(min(int(height * 256.0), 255), 0), 0);
    // FAF's file: a map that brings no colours goes from dark to light in ten steps.
    if (pc.map.w > 0.5 && outColor.rgb == vec3(0.0))
        outColor = vec4(mix(vec3(0.45, 0.38, 0.41), vec3(0.80, 0.80, 0.68), height),
                        floor(height * 10.0) * 0.1);
}
)glsl";

// Draws the contour lines: a pixel is darker by as much as it is above the mean of
// its eight neighbours, which is on the upper side of each line.
const char* cartographic_edge_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { ivec4 rect; } pc;
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(location = 0) out vec4 outColor;

vec4 frameAt(ivec2 p) { return texelFetch(frame, clamp(p, ivec2(0), pc.rect.zw - 1), 0); }

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) - pc.rect.xy;
    vec4 color = frameAt(p);
    float nine = 0.0;
    for (int i = 0; i < 9; ++i) nine += frameAt(p + ivec2(i % 3, i / 3) - 1).a;
    // 16 * (own - (nine - own) / 8)
    float ink = clamp(18.0 * color.a - 2.0 * nine, 0.0, 1.0);
    outColor = vec4(color.rgb - ink, 1.0);
}
)glsl";

const char* cartographic_line_vert = R"glsl(
#version 450
layout(push_constant) uniform Push {
    vec4 ends;  // 0..1 in the view
    vec4 color;
    vec4 size;  // of the view and, in z, of the line, in pixels
} pc;

void main() {
    const vec2 corner[6] = vec2[](vec2(0, -1), vec2(1, -1), vec2(1, 1),
                                  vec2(0, -1), vec2(1, 1), vec2(0, 1));
    vec2 a = pc.ends.xy * pc.size.xy;
    vec2 b = pc.ends.zw * pc.size.xy;
    vec2 along = b - a;
    along /= max(length(along), 1e-4);
    vec2 c = corner[gl_VertexIndex];
    vec2 p = mix(a, b, c.x) + vec2(-along.y, along.x) * c.y * 0.5 * pc.size.z;
    gl_Position = vec4(p / pc.size.xy * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

const char* cartographic_line_frag = R"glsl(
#version 450
layout(push_constant) uniform Push { vec4 ends; vec4 color; vec4 size; } pc;
layout(location = 0) out vec4 outColor;
void main() { outColor = pc.color; }
)glsl";

const char* selection_vert = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) R"glsl(
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec2 inUV;
layout(location = 0) out vec2 fragUV;

void main() {
    gl_Position = scene.viewProj * vec4(inPosition, 1.0);
    fragUV = inUV;
}
)glsl";

const char* selection_frag = R"glsl(
#version 450
)glsl" OSC_SCENE_UBO(1) R"glsl(
layout(set = 0, binding = 0) uniform sampler2D brackets;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;
)glsl" OSC_DISTANCE_FOG R"glsl(
void main() {
    outColor = texture(brackets, fragUV);
    if (outColor.a <= 0.0) discard;
    outColor.rgb = distanceFog(outColor.rgb);
}
)glsl";

const char* bloom_bright_vert = R"glsl(
#version 450

layout(location = 0) out vec2 fragUV;

void main() {
    fragUV = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(fragUV * 2.0 - 1.0, 0.0, 1.0);
}
)glsl";

const char* bloom_bright_frag = R"glsl(
#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D sceneTex;

layout(push_constant) uniform PC {
    float glowCopyScale;
    float glowCopyAdd;
} pc;

void main() {
    vec4 scene = texture(sceneTex, fragUV);
    // frame.fx, TCopyGlowingStuff. The lowest part of the alpha belongs to the water's mask.
    float glow = clamp((scene.a - 0.02) * pc.glowCopyScale
                       + pc.glowCopyAdd, 0.0, 1.0);
    outColor = scene * glow;
}
)glsl";

const char* bloom_blur_frag = R"glsl(
#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D inputTex;

layout(push_constant) uniform PC {
    vec2 direction; // (1/w, 0) for horizontal, (0, 1/h) for vertical
    float blurScale;
} pc;

// frame.fx BlurHorizontalPS / BlurVerticalPS: seven taps, and the sum (which is
// close to one) times BlurScale. The target clamps, so a bright spot grows a
// saturated core and a wide halo with every pass.
void main() {
    const float weights[7] = float[](0.102734, 0.120985, 0.176033, 0.199471,
                                     0.176033, 0.120985, 0.102734);
    vec4 result = vec4(0.0);
    for (int i = 0; i < 7; i++)
        result += weights[i] *
                  texture(inputTex, fragUV + pc.direction * float(i - 3));
    outColor = result * pc.blurScale;
}
)glsl";

const char* bloom_composite_frag = R"glsl(
#version 450

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D sceneTex;
layout(set = 1, binding = 0) uniform sampler2D bloomTex;

layout(push_constant) uniform PC {
    float bloomOn; // TFrameAdd is an unscaled one/one add, or it does not run
} pc;

void main() {
    vec3 scene = texture(sceneTex, fragUV).rgb;
    vec3 bloom = texture(bloomTex, fragUV).rgb;
    outColor = vec4(scene + bloom * pc.bloomOn, 1.0);
}
)glsl";

} // namespace shaders

} // namespace osc::renderer
