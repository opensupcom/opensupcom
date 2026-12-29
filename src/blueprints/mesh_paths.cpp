#include "blueprints/mesh_paths.hpp"

namespace osc::blueprints {

std::string derive_mesh_base_path(const std::string& mesh_bp_id,
                                  const std::string& source) {
    // The Source without everything from the last underscore on, as in retail:
    // "/units/uab0101/uab0101_unit.bp" -> "/units/uab0101/uab0101". Without an underscore it
    // stays as it is.
    if (!source.empty()) {
        auto us = source.rfind('_');
        return us == std::string::npos ? source : source.substr(0, us);
    }

    // Without a Source, by the name: a "_mesh" or "_build" at the end goes, in any order and
    // number. Not "_wreck" and "_cloak", because those are always copies that have a Source. ""
    // if there is neither.
    std::string id = mesh_bp_id;
    auto strip = [&id](const char* suf, size_t n) -> bool {
        if (id.size() > n && id.compare(id.size() - n, n, suf) == 0) {
            id.resize(id.size() - n);
            return true;
        }
        return false;
    };
    bool stripped = false;
    for (;;) {
        if (strip("_build", 6)) { stripped = true; continue; }
        if (strip("_mesh", 5))  { stripped = true; continue; }
        break;
    }
    return stripped ? id : std::string{};
}

} // namespace osc::blueprints
