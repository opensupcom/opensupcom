#pragma once
/// Compares two words without regard to upper and lower case. Visual C++ has no strcasecmp.

#include <cstring>
#ifndef _WIN32
#include <strings.h>
#endif

namespace osc {

inline bool same_word(const char* a, const char* b) {
#ifdef _WIN32
    return _stricmp(a, b) == 0;
#else
    return strcasecmp(a, b) == 0;
#endif
}

} // namespace osc
