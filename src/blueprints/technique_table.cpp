#include "blueprints/technique_table.hpp"

#include "core/game_profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

extern "C" {
#include <lua.h>
}

namespace osc::blueprints {

MeshBucket bucket_for_stage_mask(u8 mask) {
    const u8 water = mask & 0x30;
    const u8 effect = mask & 0x0c;
    if (water == STAGE_PRE_WATER && effect == STAGE_PRE_EFFECT)
        return MeshBucket::Opaque;
    if (water == STAGE_PRE_WATER && effect == STAGE_POST_EFFECT)
        return MeshBucket::Underwater;
    if (water == STAGE_POST_WATER && effect == STAGE_PRE_EFFECT)
        return MeshBucket::Transparent;
    if (water == STAGE_POST_WATER && effect == STAGE_POST_EFFECT)
        return MeshBucket::Shields;
    return MeshBucket::None;
}

MeshBucket TechniqueRecord::bucket() const {
    return bucket_for_stage_mask(render_stage);
}

bool TechniqueRecord::casts_shadow() const {
    return (render_stage & STAGE_DEPTH) &&
           std::strcmp(depth_technique, "None") != 0;
}

bool TechniqueRecord::shadow_alpha_clip() const {
    return std::strcmp(depth_technique, "DepthClip") == 0 ||
           std::strcmp(depth_technique, "UndulatingDepthClip") == 0;
}

f32 normal_offset(const TechniquePass& pass) {
    constexpr std::string_view kProgram = "PositionNormalOffsetVS(";
    const std::string_view vertex = pass.vertex;
    const auto at = vertex.find(kProgram);
    return at == std::string_view::npos
               ? 0.0f
               : std::strtof(pass.vertex + at + kProgram.size(), nullptr);
}

CommandMarkLook command_mark_look(const TechniquePass& pass, ParamRouting parameter, f32 away, f32 age,
                                  f32 lifetime) {
    constexpr std::string_view kProgram = "CommandFeedbackVS(";
    const auto at = std::string_view(pass.vertex).find(kProgram);
    if (at == std::string_view::npos) return {};
    const f32 goes_to = std::strtof(pass.vertex + at + kProgram.size(), nullptr);
    const bool fades = std::string_view(pass.pixel).find("(true)") != std::string_view::npos;
    const f32 t = parameter == ParamRouting::Lifetime && lifetime > 0 ? std::clamp(age / lifetime, 0.0f, 1.0f) : 1.0f;
    return {(1.0f + 14.0f * (away - 10.5f) * 0.001f) * (1.0f + (goes_to - 1.0f) * t), fades ? 1.0f - t : 1.0f};
}

CommandMarkLook mote_look(f32 scale) {
    const f32 size = scale - std::floor(scale);
    return {size, std::clamp(1.0f - 0.1f * (scale - size), 0.0f, 1.0f)};
}

bool scrolls_texture(const TechniquePass& pass) {
    constexpr std::string_view kPrograms[] = {
        "FlatVS",        "VertexNormalVS",         "NormalMappedVS",
        "UnitFalloffVS", "BloatingVertexNormalVS", "EffectVertexNormalHiFiVS",
        "EffectVertexNormalLoFiVS", "AeonBuildLoFiVS", "SeraphimBuildLofiVS",
        "AeonBuildNoAnimationLoFiVS", "CommandFeedbackVS"};
    // "vs_1_1 NormalMappedVS()"
    const std::string_view vertex = pass.vertex;
    const auto call = vertex.substr(0, vertex.find('('));
    const auto name = call.substr(call.find(' ') + 1);
    return std::find(std::begin(kPrograms), std::end(kPrograms), name) !=
           std::end(kPrograms);
}

namespace {

constexpr u8 D = STAGE_DEPTH;
constexpr u8 R = STAGE_REFLECTION;
constexpr u8 PE = STAGE_PRE_EFFECT;
constexpr u8 TE = STAGE_POST_EFFECT;
constexpr u8 PW = STAGE_PRE_WATER;
constexpr u8 TW = STAGE_POST_WATER;

constexpr ParamRouting Unused = ParamRouting::Default;
constexpr ParamRouting Complete = ParamRouting::FractionComplete;
constexpr ParamRouting Health = ParamRouting::Health;
constexpr ParamRouting Lifetime = ParamRouting::Lifetime;

using enum PassBlend;
using enum PassDepth;
using enum PassCull;
constexpr u8 NONE = 0;
constexpr u8 A = WRITE_A;
constexpr u8 RGB = WRITE_R | WRITE_G | WRITE_B;
constexpr u8 RGBA = RGB | WRITE_A;
constexpr u8 RBA = WRITE_R | WRITE_B | WRITE_A;

constexpr MeshMaterial MG = MeshMaterial::Generic;
constexpr MeshMaterial MF = MeshMaterial::Flat;
constexpr MeshMaterial MU = MeshMaterial::Unit;
constexpr MeshMaterial MV = MeshMaterial::VertexNormal;
constexpr MeshMaterial MA = MeshMaterial::NormalMappedAlpha;
constexpr MeshMaterial MW = MeshMaterial::UndulatingNormalMappedAlpha;
constexpr MeshMaterial MT = MeshMaterial::NormalMappedTerrain;
constexpr MeshMaterial ME = MeshMaterial::Aeon;
constexpr MeshMaterial MI = MeshMaterial::Insect;
constexpr MeshMaterial MS = MeshMaterial::Seraphim;
constexpr MeshMaterial MGLOW = MeshMaterial::NormalMappedGlow;
constexpr MeshMaterial MB = MeshMaterial::BlackenedNormalMappedAlpha;
constexpr MeshMaterial MWR = MeshMaterial::Wreckage;
constexpr MeshMaterial MAF = MeshMaterial::AlphaFade;
constexpr MeshMaterial MOC = MeshMaterial::OuterCloud;
constexpr MeshMaterial MEMP = MeshMaterial::NukeEMP;
constexpr MeshMaterial MNK = MeshMaterial::NukeUEF;
constexpr MeshMaterial MCB = MeshMaterial::CybranBuild;
constexpr MeshMaterial MUB = MeshMaterial::UEFBuild;
constexpr MeshMaterial MUC = MeshMaterial::UEFBuildCube;
constexpr MeshMaterial MSC = MeshMaterial::ShieldCybran;
constexpr MeshMaterial MSB = MeshMaterial::SeraphimBuild;
constexpr MeshMaterial MPS = MeshMaterial::PhaseShield;
constexpr MeshMaterial MSU = MeshMaterial::ShieldUEF;
constexpr MeshMaterial MSF = MeshMaterial::ShieldFill;
constexpr MeshMaterial MSI = MeshMaterial::ShieldImpact;
constexpr MeshMaterial MMI = MeshMaterial::MapImager;
constexpr MeshMaterial MSA = MeshMaterial::ShieldAeon;
constexpr MeshMaterial MSS = MeshMaterial::ShieldSeraphim;
constexpr MeshMaterial MAB = MeshMaterial::AeonBuild;
constexpr MeshMaterial MSP = MeshMaterial::SeraphimPersonalShield;
constexpr MeshMaterial MCZ = MeshMaterial::AeonCZAR;
constexpr MeshMaterial MAP = MeshMaterial::AeonBuildPuddle;
constexpr MeshMaterial MCI = MeshMaterial::CybranShieldImpact;
constexpr MeshMaterial MGL = MeshMaterial::GlassAlpha;
constexpr MeshMaterial MM = MeshMaterial::Metal;
constexpr MeshMaterial MCT = MeshMaterial::Clutter;
constexpr MeshMaterial MCU = MeshMaterial::UndulatingClutter;
constexpr MeshMaterial MBL = MeshMaterial::BloatingNormalMappedAlpha;
constexpr MeshMaterial MCL = MeshMaterial::Cloud;
constexpr MeshMaterial MEX = MeshMaterial::Explosion;
constexpr MeshMaterial MEF = MeshMaterial::Effect;
constexpr MeshMaterial MQN = MeshMaterial::NukeQuantum;
constexpr MeshMaterial MPX = MeshMaterial::PhalanxEffect;
constexpr MeshMaterial MQG = MeshMaterial::UEFQuantumGate;
constexpr MeshMaterial MED = MeshMaterial::EditorMarker;
constexpr MeshMaterial MCS = MeshMaterial::CommandFeedbackStill;
constexpr MeshMaterial MCF = MeshMaterial::CommandFeedback;
constexpr MeshMaterial MAS = MeshMaterial::AeonPhaseShield;
constexpr MeshMaterial MAN = MeshMaterial::AeonBuildNoAnimation;
constexpr MeshMaterial MSD = MeshMaterial::SonanceFade;

// clang-format off
// name, renderStage, environment, parameter, depthTechnique, program, passes,
//   {{vertex, pixel, blend, colour write, depth, cull, alpha ref}, ...}
const TechniqueRecord kTechniques[] = {
    {"Flat", D|R|PW|PE, "<default>", Complete, "DepthClip", MF, 1,
     {{{"vs_1_1 FlatVS()",
       "ps_2_0 FlatPS(true,d3d_Greater,0x7F)", Off, RGB, ZOn, Cw, 0x7F}}}},
    {"VertexNormal", D|R|TW|PE, "<default>", Complete, "DepthClip", MV, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_a VertexNormalPS_HighFidelity(true,true,d3d_Greater,0x23)",
       Over, RGB, ZOn, Cw, 0x23}}}},
    {"NormalMappedAlpha", D|R|PW|PE, "<default>", Complete, "DepthClip", MA, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"NormalMappedAlphaNoShadow", R|TW|PE, "<default>", Complete,
     "DepthClip", MA, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"UndulatingNormalMappedAlpha", D|R|TW|PE, "<default>", Complete,
     "UndulatingDepthClip", MW, 1,
     {{{"vs_1_1 UndulatingNormalMappedVS()",
       "ps_2_a NormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"BloatingNormalMappedAlpha", D|R|TW|PE, "<default>", Complete,
     "UndulatingDepthClip", MBL, 1,
     {{{"vs_1_1 BloatingNormalMappedVS()",
       "ps_2_a NormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"BlackenedNormalMappedAlpha", D|R|TW|PE, "<default>", Complete,
     "DepthClip", MB, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a BlackenedNormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"NormalMappedGlow", D|R|PW|PE, "<default>", Complete, "Depth", MGLOW, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(false,true,true,false,0,0)",
       Off, RGBA, ZOn, Cw}}}},
    {"MapImager", PW|PE, "<default>", Complete, "None", MMI, 2,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 MapImagerPS0()", Off, RGBA, ZOn, Cw},
      {"vs_1_1 NormalMappedVS()", "ps_2_0 MapImagerPS1()", Off, A, ZOn, Cw}}}},
    {"Clutter", TW|TE, "<default>", Unused, "None", MCT, 1,
     {{{"vs_1_1 ClutterVS()",
       "ps_2_0 ClutterPS(true,d3d_Greater,0x03)", Off, RGB, ZLess, Cw, 0x70}}}},
    {"UnderwaterClutter", PW|TE, "<default>", Unused, "None", MCT, 1,
     {{{"vs_1_1 ClutterVS()",
       "ps_2_0 ClutterPS(true,d3d_Greater,0x70)", Off, RGB, ZLess, Cw, 0x70}}}},
    {"UndulatingClutter", TW|TE, "<default>", Unused, "None", MCU, 1,
     {{{"vs_1_1 UndulatingClutterVS()",
       "ps_2_0 ClutterPS(true,d3d_Greater,0x70)", Off, RGB, ZLess, Cw, 0x70}}}},
    {"UnderwaterUndulatingClutter", PW|TE, "<default>", Unused, "None", MCU, 1,
     {{{"vs_1_1 UndulatingClutterVS()",
       "ps_2_0 ClutterPS(true,d3d_Greater,0x70)", Off, RGB, ZLess, Cw, 0x70}}}},
    {"NormalMappedTerrain", D|R|PW|PE, "<default>", Unused, "Depth", MT, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 NormalMappedTerrainPS()", Off, RGBA, ZLess, Cw}}}},
    {"Unit", D|R|PW|PE, "<default>", Complete, "Depth", MU, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(true,true,true,false,0,0)",
       Off, RGBA, ZOn, Cw}}}},
    {"AlphaFade", TW|PE, "<default>", Complete, "None", MAF, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_a AlphaFadePS(2.0,0.145,true,true,d3d_Greater,0x23)",
       Over, RGBA, ZLess, Cw, 0x23}}}},
    {"CommandFeedback", TW|PE, "<default>", Lifetime, "None", MCF, 1,
     {{{"vs_1_1 CommandFeedbackVS(0.7)",
       "ps_2_0 CommandFeedbackPS0(true)", Over, RGB, ZOff, Cw, 0x23}}}},
    {"RallyPoint", TW|PE, "<default>", Lifetime, "None", MCF, 1,
     {{{"vs_1_1 CommandFeedbackVS(0.7)",
       "ps_2_0 CommandFeedbackPS0(false)", Over, RGB, ZOff, Cw, 0x23}}}},
    {"CommandFeedback2", TW|PE, "<default>", Lifetime, "None", MCF, 1,
     {{{"vs_1_1 CommandFeedbackVS(1.1)",
       "ps_2_0 CommandFeedbackPS0(true)", Over, RGB, ZOff, Cw, 0x23}}}},
    {"CommandFeedback3", TW|PE, "<default>", Unused, "None", MCS, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_0 CommandFeedbackPS0(false)", Over, RGB, ZOff, Cw}}}},
    {"CommandFeedback4", TW|PE, "<default>", Unused, "None", MCS, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_0 CommandFeedbackPS0(false)",
       Over, RGB, ZTest, Cw, -1, -0.0001f}}}},
    {"UnitPlace", TW|TE, "<default>", Complete, "None", MG, 1,
     {{{"vs_1_1 PositionNormalOffsetVS(0.05)",
       "ps_2_0 UnitPlacePS()", Over, RGBA, ZLess, Cw}}}},
    {"UnitFormationPreview", TW|TE, "<default>", Complete, "None", MG, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_0 UnitPlacePS()", Over, RGBA, ZLess, Cw}}}},
    {"Metal", D|R|PW|PE, "<default>", Complete, "Depth", MM, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedMetalPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"Insect", D|R|PW|PE, "<default>", Complete, "Depth", MI, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedInsectPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"Aeon", D|R|PW|PE, "<aeon>", Complete, "Depth", ME, 1,
     {{{"vs_1_1 NormalMappedVS()", "ps_2_a AeonPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"Seraphim", D|R|PW|PE, "<seraphim>", Complete, "Depth", MS, 1,
     {{{"vs_1_1 UnitFalloffVS()",
       "ps_2_a UnitFalloffPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"AeonCZAR", D|R|PW|PE, "<default>", Complete, "Depth", MCZ, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a AeonCZARPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"AeonBuild", R|PW|PE, "<default>", Complete, "None", MAB, 2,
     {{{"vs_1_1 AeonBuildVS()",
       "ps_2_a AeonBuildPS(true)", Off, RGB, ZOn, Cw},
      {"vs_1_1 AeonBuildVS()",
       "ps_2_0 AeonBuildOverlayPS()", Over, RGB, ZOn, Cw}}}},
    {"AeonBuildPuddle", D|R|PW|PE, "<default>", Complete, "Depth", MAP, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a AeonBuildPuddlePS(true)", Off, RGBA, ZOn, Cw}}}},
    {"CybranBuild", D|PW|PE, "<default>", Complete, "Depth", MCB, 2,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a CybranBuildPS(true)", Over, RGB, ZOn, Cw},
      {"vs_1_1 EffectVertexNormalLoFiVS(14,4,0,0,-0.008,0.008)",
       "ps_2_0 CybranBuildOverlayPS()", Over, RGBA, ZOn, Cw}}}},
    {"SeraphimBuild", D|R|PW|PE, "<default>", Complete,
     "SeraphimBuildDepth", MSB, 1,
     {{{"vs_1_1 SeraphimBuildVS()",
       "ps_2_0 SeraphimBuildPS(false)", Over, RGB, ZOn, Cw}}}},
    {"UEFBuild", D|PW|PE, "<default>", Complete, "Depth", MUB, 2,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a UEFBuildHiFiPS(true)", Over, RGB, ZOn, Cw},
      {"vs_1_1 EffectVertexNormalHiFiVS(16.0,8.0,0.0192,0.0176,-0.0122,-0.0122)",
       "ps_2_0 UEFBuildOverlayHiFiPS()", Over, RGBA, ZOn, Cw}}}},
    {"UEFBuildCube", D|PW|PE, "<default>", Complete, "Depth", MUC, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 UEFBuildCubePS()", Over, RGB, ZTest, Cw}}}},
    {"Wreckage", D|PW|PE, "<default>", Unused, "Depth", MWR, 1,
     {{{"vs_2_0 WreckageVS_HighFidelity()",
       "ps_2_0 WreckagePS()", Off, RGBA, ZOn, Cw}}}},
    {"PhaseShield", D|R|PW|PE, "<default>", Unused, "Depth", MPS, 2,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(true,true,true,false,0,0)",
       Off, RGBA, ZOn, Cw},
      {"vs_1_1 PositionNormalOffsetVS(0.05)",
       "ps_2_0 PhaseShieldPS()", Over, RGBA, ZOn, Cw}}}},
    {"SeraphimPersonalShield", D|R|PW|PE, "<seraphim>", Lifetime,
     "Depth", MSP, 2,
     {{{"vs_1_1 UnitFalloffVS()",
       "ps_2_a UnitFalloffPS(true)", Off, RGBA, ZOn, Cw},
      {"vs_1_1 PositionNormalOffsetVS(0.05)",
       "ps_2_0 SeraphimPhaseShieldPS()", Over, RGBA, ZOn, Cw}}}},
    {"ShieldUEF", TW|TE, "<default>", Health, "None", MSU, 1,
     {{{"vs_1_1 FourUVTexShiftScaleVS(1,3,32,6,0,0,0.0003,0.005,-0.001,-0.005,-0.0003,-0.0008)",
       "ps_2_0 ShieldPS()",
       Over, RGBA, ZTest, NoCull}}}},
    {"ShieldCybran", TW|TE, "<default>", Health, "None", MSC, 2,
     {{{"vs_1_1 FourUVTexShiftScaleVS(1,1,2,1,-0.01,0,-0.002,0,0,0.0012,0.001,-0.0015)",
       "ps_2_0 ShieldCybranPS(0.17)",
       Over, RGBA, ZTest, Cw},
      {"vs_1_1 ShieldPositionNormalOffsetVS(0.01,1,1,4,1,0.01,0,-0.002,0,0,0.0012,0.001,-0.003)",
       "ps_2_0 ShieldCybranPS(0.17)",
       Over, RGBA, ZTest, Cw}}}},
    {"ShieldAeon", R|TW|TE, "<default>", Health, "None", MSA, 1,
     {{{"vs_1_1 ShieldNormalVS(1,12,8,3,0,0,0,0.032,0.012,-0.032,0,0.0012)",
       "ps_2_0 ShieldAeonPS()", Over, RGBA, ZTest, Cw}}}},
    {"ShieldSeraphim", R|TW|TE, "<seraphim>", Health, "None", MSS, 1,
     {{{"vs_1_1 ShieldNormalVS(5,1,1,11,-0.00153,-0.0159,0,0,0.003,-0.0045,-0.005,-0.045)",
       "ps_2_0 ShieldSeraphimPS()",
       Add, RGB, ZTest, Cw}}}},
    {"ShieldFill", TW|TE, "<default>", Health, "None", MSF, 1,
     {{{"vs_1_1 FlatVS()", "ps_2_0 ShieldFillPS()", Off, NONE, ZOn, Cw}}}},
    {"ShieldImpact", TW|TE, "<default>", Unused, "None", MSI, 1,
     {{{"vs_1_1 ShieldImpactVS(-0.003,-0.1,-0.085,-0.15,0.25,0,0,0.0,2.0)",
       "ps_2_0 ShieldImpactPS(2.0,0.2)", Add, RGBA, ZTest, Cw}}}},
    {"CybranShieldImpact", TW|TE, "<default>", Unused, "None", MCI, 1,
     {{{"vs_1_1 ShieldImpactVS(0,0,0,0,1,-0.003,-0.06,-0.01,1)",
       "ps_2_0 CybranShieldImpactPS(6.0,0.15,4.5)",
       Over, RGBA, ZTest, NoCull}}}},
    {"Effect", TW|TE, "<default>", Unused, "DepthClip", MEF, 1,
     {{{"vs_1_1 EffectVS()", "ps_2_0 EffectPS()", Off, RGBA, ZOn, Cw}}}},
    {"Explosion", TW|TE, "<default>", Unused, "None", MEX, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_0 ExplosionPS(true,d3d_Greater,0x40)",
       Over, RGB, ZLess, Cw, 0x40}}}},
    {"Cloud", TW|TE, "<default>", Unused, "None", MCL, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_a EffectFadePS(180.0,0.025,true)", Over, RGB, ZOn, Cw}}}},
    {"OuterCloud", TW|PE, "<default>", Unused, "None", MOC, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_0 AlphaFadeTexShiftScalePS(1.0,-0.008,180.0,0.025)",
       Over, RGB, ZLessTest, Cw}}}},
    {"NukeUEF", TW|PE, "<default>", Unused, "None", MNK, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_0 NukeHeadPS(1.0,0.018,50.0,0.015,true,d3d_Greater,0x0F)",
       Over, RGB, ZOn, Cw, 0x0F}}}},
    {"NukeEMP", TW|PE, "<default>", Unused, "None", MEMP, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_0 AlphaFadeTexShiftScalePS(1.0,-0.008,180.0,0.025)",
       Over, RGBA, ZLessTest, Cw}}}},
    {"NukeQuantum", TW|TE, "<default>", Unused, "None", MQN, 1,
     {{{"vs_1_1 EffectVS()",
       "ps_2_0 AlphaFadeTexShiftScalePS(0.5,-0.006,150.0,0.025)",
       Over, RBA, ZLessTest, Cw}}}},
    {"PhalanxEffect", TW|PE, "<default>", Unused, "None", MPX, 1,
     {{{"vs_1_1 EffectVertexNormalLoFiVS(1,1,-0.05,0,-0.05,-0.025)",
       "ps_2_0 TwoTexShiftScalePS(0.2,0.2)", Premul, RGBA, ZLessTest, Cw}}}},
    {"UEFQuantumGate", TW|PE, "<default>", Unused, "None", MQG, 1,
     {{{"vs_1_1 ThreeUVTexShiftScaleLoFiVS(1,4,1,0,0.025,0.025,0.025,0,0)",
       "ps_2_0 TexSubAlphaMaskStaticLoFiPS(1,0.4)",
       Over, RGBA, ZLessTest, NoCull}}}},
    {"EditorMarker", TW|PE, "<default>", Unused, "None", MED, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_0 EditorMarkerPS()", Off, RGB, ZOn, Cw}}}},
    {"GlassAlpha", TW|TE, "<default>", Health, "None", MGL, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 GlassAlphaPS(false)", Over, RGB, ZTest, Cw}}}},
};

// FAF's effects/mesh.fx where it differs. It also replaces the pixel programs of the unit,
// naval and build techniques with its own (PBR_*): those rows name the vanilla program that
// stands in, with the cube it was written for. The four *Navy techniques are the faction
// techniques of the same units before FAF split them off.
const TechniqueRecord kFafTechniques[] = {
    {"NormalMappedTerrain", D|R|PW|PE, "<default>", Unused, "Depth", MT, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedTerrainPS()", Off, RGBA, ZLess, Cw}}}},
    {"VertexNormal", D|R|PW|PE, "<default>", Complete, "DepthClip", MV, 1,
     {{{"vs_1_1 VertexNormalVS()",
       "ps_2_a VertexNormalPS_HighFidelity(true,true,d3d_Greater,0x23)",
       Over, RGB, ZOn, Cw, 0x23}}}},
    {"UndulatingNormalMappedAlpha", D|R|PW|PE, "<default>", Complete,
     "UndulatingDepthClip", MW, 1,
     {{{"vs_1_1 UndulatingNormalMappedVS()",
       "ps_2_a NormalMappedPS(false,false,true,true,d3d_Greater,0x80)",
       Off, RGB, ZOn, Cw, 0x80}}}},
    {"FakeRingsNoDepth", PW|PE, "<default>", Complete, "None", MG, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 FakeRingsPS(false)", Over, RGB, ZOff, Cw, 0x23}}}},
    {"FakeRings", PW|PE, "<default>", Complete, "None", MG, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_0 FakeRingsPS(false)", Over, RGB, ZOn, Cw, 0x23}}}},
    {"CommandFeedback2", TW|PE, "<default>", Unused, "None", MCF, 1,
     {{{"vs_1_1 CommandFeedbackVS(1.1)",
       "ps_2_0 CommandFeedbackPS0(true)", Over, RGB, ZOff, Cw, 0x23}}}},
    {"UEFNavy", D|R|PW|PE, "<default>", Complete, "Depth", MU, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(true,true,true,false,0,0)",
       Off, RGBA, ZOn, Cw}}}},
    {"CybranNavy", D|R|PW|PE, "<default>", Complete, "Depth", MI, 1,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedInsectPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"AeonNavy", D|R|PW|PE, "<aeon>", Complete, "Depth", ME, 1,
     {{{"vs_1_1 NormalMappedVS()", "ps_2_a AeonPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"SeraphimNavy", D|R|PW|PE, "<seraphim>", Complete, "Depth", MS, 1,
     {{{"vs_1_1 UnitFalloffVS()",
       "ps_2_a UnitFalloffPS(true)", Off, RGBA, ZOn, Cw}}}},
    {"AeonBuild", D|R|PW|PE, "<default>", Complete, "None", MAB, 2,
     {{{"vs_1_1 AeonBuildVS()",
       "ps_2_a AeonBuildPS(true)", Off, RGB, ZOn, Cw},
      {"vs_1_1 AeonBuildVS()",
       "ps_2_0 AeonBuildOverlayPS()", Over, RGB, ZOn, Cw}}}},
    {"AeonBuildNoAnimation", R|PW|PE, "<default>", Complete, "None", MAN, 2,
     {{{"vs_1_1 AeonBuildNoAnimationVS()",
       "ps_2_a AeonBuildPS(true)", Off, RGB, ZOn, Cw},
      {"vs_1_1 AeonBuildNoAnimationVS()",
       "ps_2_0 AeonBuildOverlayPS()", Over, RGB, ZOn, Cw}}}},
    {"PhaseShield", D|R|PW|PE, "<default>", Unused, "Depth", MPS, 2,
     {{{"vs_1_1 NormalMappedVS()",
       "ps_2_a NormalMappedPS(true,true,true,false,0,0)",
       Off, RGBA, ZOn, Cw},
      {"vs_1_1 PositionNormalOffsetVS(0.02)",
       "ps_2_0 PhaseShieldPS()", Over, RGBA, ZOn, Cw}}}},
    {"AeonPhaseShield", D|R|PW|PE, "<aeon>", Unused, "Depth", MAS, 2,
     {{{"vs_1_1 NormalMappedVS()", "ps_2_a AeonPS(true)", Off, RGBA, ZOn, Cw},
      {"vs_1_1 PositionNormalOffsetVS(0.02)",
       "ps_2_0 AeonPhaseShieldPS()", Over, RGBA, ZOn, Cw}}}},
    {"SeraphimPersonalShield", D|R|PW|PE, "<seraphim>", Lifetime,
     "Depth", MSP, 2,
     {{{"vs_1_1 UnitFalloffVS()",
       "ps_2_a UnitFalloffPS(true)", Off, RGBA, ZOn, Cw},
      {"vs_1_1 PositionNormalOffsetVS(0.02)",
       "ps_2_0 SeraphimPhaseShieldPS()", Over, RGBA, ZOn, Cw}}}},
    {"ShieldCybran", TW|TE, "<default>", Health, "None", MSC, 2,
     {{{"vs_1_1 FourUVTexShiftScaleVS(1,1,2,1,-0.01,0,-0.002,0,0,0.0012,0.001,-0.0015)",
       "ps_2_0 ShieldCybranPS(0.17)",
       Over, RGBA, ZTest, NoCull},
      {"vs_1_1 ShieldPositionNormalOffsetVS(0.01,1,1,4,1,0.01,0,-0.002,0,0,0.0012,0.001,-0.003)",
       "ps_2_0 ShieldCybranPS(0.17)",
       Over, RGBA, ZTest, NoCull}}}},
    {"ShieldAeon", R|TW|TE, "<default>", Health, "None", MSA, 1,
     {{{"vs_1_1 ShieldNormalVS(1,12,8,3,0,0,0,0.032,0.012,-0.032,0,0.0012)",
       "ps_2_0 ShieldAeonPS()", Over, RGBA, ZTest, NoCull}}}},
    {"ShieldSeraphim", R|TW|TE, "<seraphim>", Health, "None", MSS, 1,
     {{{"vs_1_1 ShieldNormalVS(5,1,1,11,-0.00153,-0.0159,0,0,0.003,-0.0045,-0.005,-0.045)",
       "ps_2_0 ShieldSeraphimPS()",
       Add, RGB, ZTest, NoCull}}}},
    {"SonanceFade", TW|TE, "<default>", Unused, "None", MSD, 1,
     {{{"vs_1_1 SonanceFadeVS()",
       "ps_2_0 SonanceFadePS(3.0)", Add, RGB, ZTest, NoCull}}}},
};
// clang-format on

// The names of the first game, `Shader = '...'`.
const struct {
    const char* legacy;
    const char* modern;
} kLegacyAliases[] = {
    {"TMeshAlpha", "NormalMappedAlpha"},
    {"TMesh", "Unit"},
    // The rest is the engine's own list (exe 0x007e0f40, Moho 0x103a4080). It also sends
    // TMeshAlphaGlowFade, TMeshShield and TMeshTemporalBubble to techniques mesh.fx does not
    // have.
    {"Simple", "Unit"},
    {"Team", "Unit"},
    {"TMeshTerrain", "NormalMappedTerrain"},
    {"TMeshMetalBuild", "AeonBuild"},
    {"TMeshZFill", "ShieldFill"},
    {"TMeshAdd", "Effect"},
    {"TMeshExplosion", "Explosion"},
    {"TMeshCloud", "Cloud"},
    {"TMeshEMPNuke", "NukeEMP"},
    {"TMeshQuantumNuke", "NukeQuantum"},
    {"TMeshNoLighting", "Flat"},
    {"TMeshNoNormals", "VertexNormal"},
    {"TMeshGlow", "NormalMappedGlow"},
    {"TMeshOuterCloud", "OuterCloud"},
};

bool name_eq(std::string_view a, const char* b) {
    if (a.size() != std::strlen(b)) return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

} // namespace

const TechniqueRecord* find_technique(std::string_view shader_name) {
    if (shader_name.empty()) return nullptr;

    // The old way first (Shader = 'TMeshAlpha')
    for (const auto& alias : kLegacyAliases) {
        if (name_eq(shader_name, alias.legacy)) {
            shader_name = alias.modern;
            break;
        }
    }

    if (faf_mesh_effect_file()) {
        for (const auto& rec : kFafTechniques)
            if (name_eq(shader_name, rec.name)) return &rec;
    }
    for (const auto& rec : kTechniques) {
        if (name_eq(shader_name, rec.name)) return &rec;
    }
    return nullptr;
}

bool soft_shadows_at_medium(std::string_view shader_name, bool faf) {
    constexpr const char* kSoft[] = {"Unit", "Insect", "Aeon", "UEFNavy", "CybranNavy", "AeonNavy",
                                     "SeraphimBuild", "SeraphimPersonalShield"};
    return faf && std::ranges::any_of(kSoft, [&](const char* name) { return name_eq(shader_name, name); });
}

std::vector<const TechniqueRecord*> technique_rows(bool faf) {
    std::vector<const TechniqueRecord*> rows;
    for (const auto& rec : kTechniques) rows.push_back(&rec);
    if (!faf) return rows;
    for (const auto& rec : kFafTechniques) {
        const auto same = std::find_if(
            rows.begin(), rows.end(),
            [&](const auto* row) { return name_eq(rec.name, row->name); });
        if (same == rows.end())
            rows.push_back(&rec);
        else
            *same = &rec;
    }
    return rows;
}

const char* material_family_name(MeshMaterial material) {
    switch (material) {
    case MeshMaterial::Flat: return "Flat";
    case MeshMaterial::Unit: return "Unit";
    case MeshMaterial::VertexNormal: return "VertexNormal";
    case MeshMaterial::NormalMappedAlpha: return "NormalMappedAlpha";
    case MeshMaterial::UndulatingNormalMappedAlpha:
        return "UndulatingNormalMappedAlpha";
    case MeshMaterial::NormalMappedTerrain: return "NormalMappedTerrain";
    case MeshMaterial::Aeon: return "Aeon";
    case MeshMaterial::Insect: return "Insect";
    case MeshMaterial::Seraphim: return "Seraphim";
    case MeshMaterial::NormalMappedGlow: return "NormalMappedGlow";
    case MeshMaterial::BlackenedNormalMappedAlpha:
        return "BlackenedNormalMappedAlpha";
    case MeshMaterial::Wreckage: return "Wreckage";
    case MeshMaterial::AlphaFade: return "AlphaFade";
    case MeshMaterial::OuterCloud: return "OuterCloud";
    case MeshMaterial::NukeEMP: return "NukeEMP";
    case MeshMaterial::NukeUEF: return "NukeUEF";
    case MeshMaterial::CybranBuild: return "CybranBuild";
    case MeshMaterial::UEFBuild: return "UEFBuild";
    case MeshMaterial::UEFBuildCube: return "UEFBuildCube";
    case MeshMaterial::ShieldCybran: return "ShieldCybran";
    case MeshMaterial::SeraphimBuild: return "SeraphimBuild";
    case MeshMaterial::PhaseShield: return "PhaseShield";
    case MeshMaterial::ShieldUEF: return "ShieldUEF";
    case MeshMaterial::ShieldFill: return "ShieldFill";
    case MeshMaterial::ShieldImpact: return "ShieldImpact";
    case MeshMaterial::MapImager: return "MapImager";
    case MeshMaterial::ShieldAeon: return "ShieldAeon";
    case MeshMaterial::ShieldSeraphim: return "ShieldSeraphim";
    case MeshMaterial::AeonBuild: return "AeonBuild";
    case MeshMaterial::SeraphimPersonalShield:
        return "SeraphimPersonalShield";
    case MeshMaterial::AeonCZAR: return "AeonCZAR";
    case MeshMaterial::AeonBuildPuddle: return "AeonBuildPuddle";
    case MeshMaterial::CybranShieldImpact: return "CybranShieldImpact";
    case MeshMaterial::GlassAlpha: return "GlassAlpha";
    case MeshMaterial::Metal: return "Metal";
    case MeshMaterial::Clutter: return "Clutter";
    case MeshMaterial::UndulatingClutter: return "UndulatingClutter";
    case MeshMaterial::BloatingNormalMappedAlpha:
        return "BloatingNormalMappedAlpha";
    case MeshMaterial::Cloud: return "Cloud";
    case MeshMaterial::Explosion: return "Explosion";
    case MeshMaterial::Effect: return "Effect";
    case MeshMaterial::NukeQuantum: return "NukeQuantum";
    case MeshMaterial::PhalanxEffect: return "PhalanxEffect";
    case MeshMaterial::UEFQuantumGate: return "UEFQuantumGate";
    case MeshMaterial::EditorMarker: return "EditorMarker";
    case MeshMaterial::AeonPhaseShield: return "AeonPhaseShield";
    case MeshMaterial::AeonBuildNoAnimation:
        return "AeonBuildNoAnimation";
    case MeshMaterial::CommandFeedbackStill:
        return "CommandFeedbackStill";
    case MeshMaterial::CommandFeedback: return "CommandFeedback";
    case MeshMaterial::SonanceFade: return "SonanceFade";
    case MeshMaterial::Generic: break;
    }
    return "generic fallback (unimplemented)";
}

bool material_family_is_implemented(MeshMaterial material) {
    return material != MeshMaterial::Generic;
}

std::string read_lod_shader_name(const std::string& mesh_bp_id,
                                 i32 lod_index, lua_State* L) {
    if (!L) return {};

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bps = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int mbp = lua_gettop(L);

    lua_pushstring(L, "LODs");
    lua_rawget(L, mbp);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return {}; }
    int lods = lua_gettop(L);

    std::string result;
    for (i32 idx : {lod_index, 1}) {
        lua_rawgeti(L, lods, idx);
        if (lua_istable(L, -1)) {
            int lod = lua_gettop(L);
            // The usual way
            lua_pushstring(L, "ShaderName");
            lua_rawget(L, lod);
            if (lua_type(L, -1) == LUA_TSTRING) result = lua_tostring(L, -1);
            lua_pop(L, 1);
            // The old way (Shader = 'TMeshAlpha')
            if (result.empty()) {
                lua_pushstring(L, "Shader");
                lua_rawget(L, lod);
                if (lua_type(L, -1) == LUA_TSTRING)
                    result = lua_tostring(L, -1);
                lua_pop(L, 1);
            }
        }
        lua_pop(L, 1); // lod
        if (!result.empty()) break;
    }

    lua_pop(L, 3); // lods, mbp, bps
    return result;
}

std::string read_lod_lookup_name(const std::string& mesh_bp_id,
                                 i32 lod_index, lua_State* L) {
    if (!L) return {};

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return {}; }
    int bps = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return {}; }
    int mbp = lua_gettop(L);

    lua_pushstring(L, "LODs");
    lua_rawget(L, mbp);
    if (!lua_istable(L, -1)) { lua_pop(L, 3); return {}; }
    int lods = lua_gettop(L);

    std::string result;
    for (i32 idx : {lod_index, 1}) {
        lua_rawgeti(L, lods, idx);
        if (lua_istable(L, -1)) {
            lua_pushstring(L, "LookupName");
            lua_rawget(L, -2);
            if (lua_type(L, -1) == LUA_TSTRING)
                result = lua_tostring(L, -1);
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
        if (!result.empty()) break;
    }

    lua_pop(L, 3);
    return result;
}

f32 read_mesh_sort_order(const std::string& mesh_bp_id, lua_State* L) {
    if (!L) return 0.0f;

    lua_pushstring(L, "__blueprints");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_istable(L, -1)) { lua_pop(L, 1); return 0.0f; }
    const int bps = lua_gettop(L);

    lua_pushstring(L, mesh_bp_id.c_str());
    lua_rawget(L, bps);
    if (!lua_istable(L, -1)) { lua_pop(L, 2); return 0.0f; }

    lua_pushstring(L, "SortOrder");
    lua_rawget(L, -2);
    const f32 candidate = lua_isnumber(L, -1)
        ? static_cast<f32>(lua_tonumber(L, -1))
        : 0.0f;
    const f32 result = std::isfinite(candidate) ? candidate : 0.0f;
    lua_pop(L, 3); // SortOrder, mesh blueprint, __blueprints
    return result;
}

const TechniqueRecord* resolve_lod_technique(const std::string& mesh_bp_id,
                                             i32 lod_index, lua_State* L) {
    return find_technique(read_lod_shader_name(mesh_bp_id, lod_index, L));
}

} // namespace osc::blueprints
