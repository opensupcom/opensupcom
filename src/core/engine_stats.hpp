#pragma once

#include "core/types.hpp"

#include <functional>
#include <string>
#include <variant>
#include <vector>

namespace osc {

/// A node of the engine statistics, as the scripts find them in __EngineStats: a name, a
/// number or a text or neither, and more nodes below. The original writes a path for each
/// ("Frame_FPS", "Camera_Cursor_Position") and makes the tree of it (EXE 0x41b390).
struct EngineStat {
    std::string name;
    std::variant<std::monostate, i64, f64, std::string> value{};
    std::vector<EngineStat> children{};
};

/// One of the nodes at the top. The original builds the whole tree for the scripts in
/// every frame (0x852de0); ours works a group out when a script reads it, and else never.
struct EngineStatGroup {
    std::string name;
    std::function<EngineStat()> read;
};

} // namespace osc
