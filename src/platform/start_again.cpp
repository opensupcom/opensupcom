#include "platform/start_again.hpp"

#if !defined(_WIN32)
#include <spawn.h>
#include <unistd.h>
extern char** environ;
#endif

namespace osc::platform {

#if defined(_WIN32)

bool start_again(const std::vector<std::string>&) { return false; }

#else

/// Not declared in the header: for start_again_mac.mm, when there is no bundle.
bool spawn(const char* program, const std::vector<std::string>& options) {
    std::vector<char*> argv = {const_cast<char*>(program)};
    for (const auto& option : options) argv.push_back(const_cast<char*>(option.c_str()));
    argv.push_back(nullptr);
    pid_t other = 0;
    return posix_spawn(&other, program, nullptr, nullptr, argv.data(), environ) == 0;
}

#if !defined(__APPLE__)
bool start_again(const std::vector<std::string>& options) { return spawn("/proc/self/exe", options); }
#endif

#endif

} // namespace osc::platform
