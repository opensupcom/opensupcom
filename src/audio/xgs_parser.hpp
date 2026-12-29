#pragma once

#include "core/result.hpp"
#include "core/types.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace osc::audio {

/// Straight lines between the points, and the last value beyond them.
struct RpcPoint {
    f32 x = 0.0f;
    f32 y = 0.0f; ///< Hundredths of dB for volume RPCs (param 0)
};

/// One curve. The sound banks name it by its place in the file (CueMapping::rpc_codes).
struct RpcCurve {
    u32 code = 0;        ///< Byte offset of this record within the .xgs
    u16 variable = 0;    ///< Index into variables_ (e.g. the "Distance" var)
    u16 parameter = 0;   ///< 0 = volume, 1 = pitch, ...
    std::vector<RpcPoint> points;
};

/// SupCom.xgs, the rules for all sound banks (XACT3 global settings, "XGSF", version 43):
/// * categories, with how many voices each may have at once;
/// * variables, by name, among them the LodCutoffs;
/// * curves of a variable. A cue names some, and what they give, in hundredths of a dB, is
/// multiplied. Most cues of the world have three: the distance to the listener, the angle
/// between straight down and the way to the sound, and Duck.
class XgsParser {
public:
    Result<void> parse(const fs::path& xgs_path);

    struct Category {
        std::string name;
        u8 instance_limit = 0xFF; ///< 0xFF = unlimited
        u16 fade_in_ms = 0;
        u16 fade_out_ms = 0;
        u8 max_instance_behavior = 0; ///< 0 fail, 2 replace oldest, ...
        u16 parent = 0xFFFF;
        f32 volume = 1.0f; ///< Amplitude. The game's own SetVolume multiplies it.
    };

    struct Variable {
        std::string name;
        f32 initial = 0.0f;
        f32 min = 0.0f;
        f32 max = 0.0f;
    };

    const Category* category(u16 index) const {
        return index < categories_.size() ? &categories_[index] : nullptr;
    }
    const Variable* variable(u16 index) const {
        return index < variables_.size() ? &variables_[index] : nullptr;
    }
    const Variable* variable_by_name(const std::string& name) const;
    /// 0xFFFF if there is none.
    u16 variable_index(const std::string& name) const;

    /// Null if there is none at that place.
    const RpcCurve* rpc_by_code(u32 code) const;

    const std::vector<Category>& categories() const { return categories_; }
    const std::vector<Variable>& variables() const { return variables_; }
    const std::vector<RpcCurve>& rpcs() const { return rpcs_; }

    /// The value at x.
    static f32 evaluate(const RpcCurve& curve, f32 x);

private:
    std::vector<Category> categories_;
    std::vector<Variable> variables_;
    std::vector<RpcCurve> rpcs_;
    std::unordered_map<u32, size_t> rpc_by_code_;
};

} // namespace osc::audio
