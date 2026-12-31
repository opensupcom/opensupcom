#pragma once
#include "picture/picture.hpp"

#include <string>

namespace osc::picture {

/// Where two pictures of the same moment say something else, or "". By what is said and not by which
/// objects say it. For tests: one that was carried on from the last has to equal one that was made anew.
/// Left out is what goes by the pictures before: found and heights.
std::string first_difference(const Picture& a, const Picture& b);

} // namespace osc::picture
