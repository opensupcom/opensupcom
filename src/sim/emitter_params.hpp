#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <string_view>

namespace osc::sim {

/// The scalar parameters of a running emitter, in the engine's own order (exe 0x00777de0).
/// SetEmitterParam writes one of them, and ScaleEmitter is the same with SCALE (0x00674605). A
/// flag is on above zero; LIFETIME, REPEATTIME and TICKCOUNT count ticks.
enum class EmitterParam : u8 {
    PositionX, PositionY, PositionZ, // OffsetEmitter
    TickCount,
    Lifetime,
    RepeatTime,
    TickIncrement,
    BlendMode,
    FrameCount,
    UseLocalVelocity,
    UseLocalAcceleration,
    UseGravity,
    AlignRotation,
    InterpolateEmission,
    TextureStripCount,
    AlignToBone,
    SortOrder,
    Flat,
    Scale,
    LodCutoff,
    EmitIfVisible,
    CatchupEmit, // stored by the engine, read by nothing in it
    CreateIfVisible,
    SnapToWaterline,
    OnlyEmitOnWater,
    ParticleResistance,
    Count
};

/// The curves of a running emitter (exe 0x00777b30, Moho 0x1033bd43).
enum class EmitterCurveId : u8 {
    DirectionX, DirectionY, DirectionZ,
    EmitRate,
    Lifetime,
    Velocity,
    AccelX, AccelY, AccelZ,
    Resistance,
    Size, // spawn radius
    PositionX, PositionY, PositionZ,
    BeginSize, EndSize,
    Rotation, RotationRate,
    FrameRate,
    TextureSelection,
    RampSelection,
    Count
};

/// What a script has put in place of a curve of the blueprint.
struct EmitterCurveChange {
    EmitterCurveId curve{};
    f32 height = 0; ///< one value for all time,
    f32 size = 0;   ///< and the full random range around it
    /// Or the blueprint's own curve, stretched so that it ends after so many ticks.
    std::optional<f32> ticks{};
    bool operator==(const EmitterCurveChange&) const = default;
};

inline constexpr size_t kEmitterParamCount =
    static_cast<size_t>(EmitterParam::Count);
inline constexpr size_t kEmitterCurveCount =
    static_cast<size_t>(EmitterCurveId::Count);

using EmitterParams = std::array<f32, kEmitterParamCount>;

namespace detail {

// Names as Lua passes them: the registry strips "EFFECT_" / "EMITTER_".
inline constexpr std::array<std::string_view, kEmitterParamCount>
    kEmitterParamNames{
        "POSITION_X", "POSITION_Y", "POSITION_Z", "TICKCOUNT", "LIFETIME",
        "REPEATTIME", "TICKINCREMENT", "BLENDMODE", "FRAMECOUNT",
        "USE_LOCAL_VELOCITY", "USE_LOCAL_ACCELERATION", "USE_GRAVITY",
        "ALIGN_ROTATION", "INTERPOLATE_EMISSION", "TEXTURE_STRIPCOUNT",
        "ALIGN_TO_BONE", "SORTORDER", "FLAT", "SCALE", "LODCUTOFF",
        "EMITIFVISIBLE", "CATCHUPEMIT", "CREATEIFVISIBLE", "SNAPTOWATERLINE",
        "ONLYEMITONWATER", "PARTICLERESISTANCE"};

inline constexpr std::array<std::string_view, kEmitterCurveCount>
    kEmitterCurveNames{
        "XDIR_CURVE", "YDIR_CURVE", "ZDIR_CURVE", "EMITRATE_CURVE",
        "LIFETIME_CURVE", "VELOCITY_CURVE", "X_ACCEL_CURVE", "Y_ACCEL_CURVE",
        "Z_ACCEL_CURVE", "RESISTANCE_CURVE", "SIZE_CURVE", "X_POSITION_CURVE",
        "Y_POSITION_CURVE", "Z_POSITION_CURVE", "BEGINSIZE_CURVE",
        "ENDSIZE_CURVE", "ROTATION_CURVE", "ROTATION_RATE_CURVE",
        "FRAMERATE_CURVE", "TEXTURESELECTION_CURVE", "RAMPSELECTION_CURVE"};

template <size_t N>
std::optional<size_t> find_name(const std::array<std::string_view, N>& names,
                                std::string_view name) {
    // The registry compares with _stricmp (exe 0x009488e6 -> 0x00ae3ad5), and
    // shipped Lua uses it: FAF sets 'Lifetime' beside 'LIFETIME'.
    const auto same = [](char a, char b) {
        return std::toupper(static_cast<unsigned char>(a)) ==
               std::toupper(static_cast<unsigned char>(b));
    };
    for (size_t i = 0; i < N; ++i)
        if (std::equal(names[i].begin(), names[i].end(), name.begin(),
                       name.end(), same))
            return i;
    return std::nullopt;
}

} // namespace detail

inline std::optional<EmitterParam> emitter_param_by_name(std::string_view name) {
    // "POSITION" is registered too, as an alias of its first component.
    if (const auto position = detail::find_name(
            std::array<std::string_view, 1>{"POSITION"}, name))
        return EmitterParam::PositionX;
    if (const auto i = detail::find_name(detail::kEmitterParamNames, name))
        return static_cast<EmitterParam>(*i);
    return std::nullopt;
}

inline std::optional<EmitterCurveId>
emitter_curve_by_name(std::string_view name) {
    if (const auto i = detail::find_name(detail::kEmitterCurveNames, name))
        return static_cast<EmitterCurveId>(*i);
    return std::nullopt;
}

} // namespace osc::sim
