#pragma once

#include "core/types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

struct lua_State;

namespace osc::blueprints {

/// The bits of `renderStage` in mesh.fx. A mesh is drawn in a pass whose water and effect bits
/// both match.
enum RenderStage : u8 {
    STAGE_DEPTH       = 0x01, // D  — shadow/depth pass
    STAGE_REFLECTION  = 0x02, // R  — water reflection pass
    STAGE_PRE_EFFECT  = 0x04, // PE
    STAGE_POST_EFFECT = 0x08, // TE
    STAGE_PRE_WATER   = 0x10, // PW
    STAGE_POST_WATER  = 0x20, // TW
};

/// The four groups in which retail draws meshes: 0x14 = PW|PE opaque, 0x18 = PW|TE underwater,
/// 0x24 = TW|PE transparent, 0x28 = TW|TE shields, clouds, glass.
enum class MeshBucket : u8 {
    None = 0,
    Opaque,      // PREWATER | PREEFFECT
    Underwater,  // PREWATER | POSTEFFECT
    Transparent, // POSTWATER | PREEFFECT
    Shields,     // POSTWATER | POSTEFFECT (shields, clouds, glass)
};

/// What the technique's one parameter is, mostly how much of the unit is built. Not used for
/// the ground.
enum class ParamRouting : i32 {
    Default = 0,
    FractionComplete = 1,
    Health = 2,
    Lifetime = 3,
    Auxiliary = 4,
};

/// AlphaBlendEnable / SrcBlend / DestBlend of a mesh.fx pass, for all four channels.
enum class PassBlend : u8 {
    Off = 0,
    Over,   // SrcAlpha, InvSrcAlpha
    Add,    // SrcAlpha, One
    Premul, // One, InvSrcAlpha
};

/// ZEnable / ZFunc / ZWriteEnable of a mesh.fx pass.
enum class PassDepth : u8 {
    ZOn = 0,   // LessEqual, writes
    ZLess,     // Less, writes
    ZTest,     // LessEqual, no write
    ZLessTest, // Less, no write
    ZOff,
};

/// CullMode of a mesh.fx pass. Cw keeps the outside of an outward-wound mesh.
enum class PassCull : u8 { NoCull = 0, Cw };

/// ColorWriteEnable bits. Alpha is the bloom channel.
enum ColorWrite : u8 { WRITE_R = 1, WRITE_G = 2, WRITE_B = 4, WRITE_A = 8 };

/// One `pass` of a mesh.fx technique: the two programs it compiles and the device state it asks
/// for. A state the pass leaves out has the value the engine sets before every technique (exe
/// 0x0092de80): no blend, no alpha test, depth test LessEqual with writes, no culling. Alpha
/// tests are always `Greater`.
struct TechniquePass {
    const char* vertex = "";
    const char* pixel = "";
    PassBlend blend = PassBlend::Off;
    u8 color_write = WRITE_R | WRITE_G | WRITE_B | WRITE_A;
    PassDepth depth = PassDepth::ZOn;
    PassCull cull = PassCull::NoCull;
    i16 alpha_ref = -1; // -1 = no alpha test
    f32 depth_bias = 0.0f;
};

/// The programs of mesh.fx that ours can draw. Generic is a plain shader of our own for all
/// others; is_implemented says which is which.
enum class MeshMaterial : u32 {
    Generic = 0,
    Unit = 1,
    VertexNormal = 2,
    NormalMappedAlpha = 3,
    UndulatingNormalMappedAlpha = 4,
    NormalMappedTerrain = 5,
    Aeon = 6,
    Insect = 7,
    Seraphim = 8,
    Flat = 9,
    NormalMappedGlow = 10,
    BlackenedNormalMappedAlpha = 11,
    Wreckage = 12,
    AlphaFade = 13,
    OuterCloud = 14,
    NukeEMP = 15,
    NukeUEF = 16,
    CybranBuild = 17,
    UEFBuild = 18,
    UEFBuildCube = 19,
    ShieldCybran = 20,
    SeraphimBuild = 21,
    PhaseShield = 22,
    ShieldUEF = 23,
    ShieldFill = 24,
    ShieldImpact = 25,
    MapImager = 26,
    ShieldAeon = 27,
    ShieldSeraphim = 28,
    AeonBuild = 29,
    SeraphimPersonalShield = 30,
    AeonCZAR = 31,
    AeonBuildPuddle = 32,
    CybranShieldImpact = 33,
    GlassAlpha = 34,
    Metal = 35,
    Clutter = 36,
    UndulatingClutter = 37,
    BloatingNormalMappedAlpha = 38,
    Cloud = 39,
    Explosion = 40,
    Effect = 41,
    NukeQuantum = 42,
    PhalanxEffect = 43,
    UEFQuantumGate = 44,
    EditorMarker = 45,
    AeonPhaseShield = 46,      // FAF
    AeonBuildNoAnimation = 47, // FAF
    CommandFeedbackStill = 48, // CommandFeedback3 and 4
    CommandFeedback = 49,      // and CommandFeedback2 and RallyPoint
    SonanceFade = 50,          // FAF since 3841
};

/// One technique-table row: what one technique of the shipped mesh.fx says, at
/// the highest fidelity it is written for, and which of our programs draws it.
/// tests/test_mesh_effect_file.cpp compares the rows with the mounted file.
struct TechniqueRecord {
    const char* name;            // abstractTechnique (ShaderName key)
    u8 render_stage;             // RenderStage mask
    const char* environment;     // env cube name annotation
    ParamRouting parameter;      // uniform routing annotation
    // The technique for the shadow. "None" casts nothing, whatever render_stage says (exe
    // 0x007e6222).
    const char* depth_technique;
    MeshMaterial material;       // retail material program, Generic if pending
    u8 pass_count;
    std::array<TechniquePass, 2> passes;

    MeshBucket bucket() const;   // derived from render_stage
    bool casts_shadow() const;
    /// The shadow is cut out by the albedo's alpha (DepthPS(true)).
    bool shadow_alpha_clip() const;
};

/// The distance, in world units, by which the pass pushes the mesh out along
/// its normals: the first argument of the *PositionNormalOffsetVS programs.
f32 normal_offset(const TechniquePass& pass);

/// Whether the pass's vertex program calls ComputeScrolledTexcoord, which
/// moves the two strips at the bottom of the texture: treads and panels.
bool scrolls_texture(const TechniquePass& pass);

/// What CommandFeedbackVS and CommandFeedbackPS0 make of a mark on the ground: its size,
/// which grows with the distance so that it is seen from high up, and how much of it is
/// left, 0 to 1. `away` is by the camera's measure for levels of detail, `age` and
/// `lifetime` are ticks. The size it goes to and whether it fades stand in the pass. A
/// technique the lifetime is not routed to (FAF's CommandFeedback2) is at its end at once.
struct CommandMarkLook {
    f32 size = 1, opacity = 1;
};
CommandMarkLook command_mark_look(const TechniquePass& pass, ParamRouting parameter, f32 away, f32 age,
                                  f32 lifetime);

/// What SonanceFadeVS makes of the scale of a mote: the whole part is how far it is still faded out,
/// in tenths, and only the rest is its size. FAF's shell of the Aeon's heavy artillery draws in some
/// hundreds of them, which would be ten ogrids large otherwise.
CommandMarkLook mote_look(f32 scale);

/// The rows for one game. FAF ships its own mesh.fx; its rows are the vanilla
/// ones except where that file says something else.
std::vector<const TechniqueRecord*> technique_rows(bool faf);

/// For the log, and whether we have it. Generic does not count.
const char* material_family_name(MeshMaterial material);
bool material_family_is_implemented(MeshMaterial material);

/// By its ShaderName, in any case, in the rows of the running game. Takes the names of the
/// first game too (`Shader = 'TMeshAlpha'`). Null for a name that is not there.
const TechniqueRecord* find_technique(std::string_view shader_name);

/// Does the technique have the soft edge of shadows at graphics_Fidelity 1 too? At 2 all have it
/// whose program looks for shadows. A few of FAF's do, none of vanilla's.
bool soft_shadows_at_medium(std::string_view shader_name, bool faf);

/// By both kinds of bits.
MeshBucket bucket_for_stage_mask(u8 mask);

/// LODs[lod_index].ShaderName, else that of LODs[1], else the old `Shader` field. Empty if
/// there is none.
std::string read_lod_shader_name(const std::string& mesh_bp_id,
                                 i32 lod_index, lua_State* L);

/// The texture `LookupName` of that level of detail, else that of the first.
std::string read_lod_lookup_name(const std::string& mesh_bp_id,
                                 i32 lod_index, lua_State* L);

/// The mesh blueprint's `SortOrder`, 0 if not stated: which of two meshes in one place is drawn
/// first, such as the two of a shield.
f32 read_mesh_sort_order(const std::string& mesh_bp_id, lua_State* L);

/// Null if there is none.
const TechniqueRecord* resolve_lod_technique(const std::string& mesh_bp_id,
                                             i32 lod_index, lua_State* L);

} // namespace osc::blueprints
