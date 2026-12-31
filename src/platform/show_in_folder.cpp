#include "platform/show_in_folder.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#elif !defined(__APPLE__)
#include <spawn.h>
extern char** environ;
#endif

namespace osc::platform {

#if defined(_WIN32)

bool show_in_folder(const std::filesystem::path& file) {
    const HRESULT ready = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto native = file;
    PIDLIST_ABSOLUTE item = nullptr;
    HRESULT shown = SHParseDisplayName(native.make_preferred().c_str(), nullptr, &item, 0, nullptr);
    if (SUCCEEDED(shown)) {
        shown = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
        CoTaskMemFree(item);
    }
    if (SUCCEEDED(ready)) CoUninitialize();
    return SUCCEEDED(shown);
}

#elif !defined(__APPLE__) // show_in_folder_mac.mm

bool show_in_folder(const std::filesystem::path& file) {
    const std::string folder = file.parent_path().string();
    char program[] = "xdg-open";
    char* const arguments[] = {program, const_cast<char*>(folder.c_str()), nullptr};
    pid_t other = 0;
    return posix_spawnp(&other, program, nullptr, nullptr, arguments, environ) == 0;
}

#endif

} // namespace osc::platform
