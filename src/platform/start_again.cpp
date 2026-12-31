#include "platform/start_again.hpp"

#include <cstddef>

#if defined(_WIN32)
#include <filesystem>
#include <windows.h>
#else
#include <spawn.h>
#include <unistd.h>
extern char** environ;
#endif

namespace osc::platform {

std::wstring windows_command_line(const std::vector<std::wstring>& arguments) {
    std::wstring line;
    for (const auto& argument : arguments) {
        if (!line.empty()) line += L' ';
        line += L'"';
        std::size_t backslashes = 0;
        for (const wchar_t c : argument) {
            // A backslash counts as itself, unless a quotation mark follows: then each needs a second one.
            if (c == L'"') line.append(backslashes + 1, L'\\');
            backslashes = c == L'\\' ? backslashes + 1 : 0;
            line += c;
        }
        line.append(backslashes, L'\\');
        line += L'"';
    }
    return line;
}

#if defined(_WIN32)

bool start_again(const std::vector<std::string>& options) {
    std::wstring program(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, program.data(), static_cast<DWORD>(program.size()));
        if (length == 0) return false;
        if (length < program.size()) {
            program.resize(length);
            break;
        }
        program.resize(program.size() * 2); // it was cut off
    }
    std::vector<std::wstring> arguments = {program};
    // path reads them in the code page in which main() got them.
    for (const auto& option : options) arguments.push_back(std::filesystem::path(option).wstring());
    std::wstring line = windows_command_line(arguments);

    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION other{};
    // No handle of ours goes along. Without a flag for it, a console stays the one that we have.
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &other))
        return false;
    AllowSetForegroundWindow(other.dwProcessId); // or its window may open behind the others
    CloseHandle(other.hThread);
    CloseHandle(other.hProcess);
    return true;
}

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
