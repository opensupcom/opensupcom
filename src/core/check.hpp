#pragma once

namespace osc {

/// Logs what does not hold and where, and ends the program.
[[noreturn]] void check_failed(const char* condition, const char* message,
                               const char* file, int line);

} // namespace osc

/// assert() for the build people play, which has NDEBUG and so has no
/// assert(): a condition that only a mistake in this program can break, where
/// going on would use memory that is not there. Not for what a file, a map or a
/// script can cause; that is an error to report.
#define OSC_CHECK(condition, message) \
    ((condition) ? (void)0            \
                 : ::osc::check_failed(#condition, message, __FILE__, __LINE__))
