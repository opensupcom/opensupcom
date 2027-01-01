#pragma once
/// For the makers of the picture alone.

#include "picture/name.hpp"

#include <string>
#include <unordered_set>

namespace osc::picture {

/// Each string once. What is in it stays where it is, so a picture may be read while this grows.
class Names {
public:
    /// `before` is what the same thing was called in the last picture; mostly it still is.
    Name keep(const std::string& text, const Name& before = {}) {
        if (before.str() == text) return before;
        return text.empty() ? Name{} : Name{*kept_.insert(text).first};
    }

private:
    std::unordered_set<std::string> kept_;
};

} // namespace osc::picture
