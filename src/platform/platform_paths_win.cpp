// The folders on Windows. Compiled everywhere, but not tried on a real system yet. The
// program's own files are beside the program.

#include "platform/platform_paths.hpp"

#if defined(_WIN32)

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <knownfolders.h>

#include <string>
#include <utility>
#include <vector>

namespace osc::platform {
namespace {

std::filesystem::path local_app_data_dir() {
    PWSTR raw = nullptr;
    const HRESULT hr =
        SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr,
                             &raw);
    if (FAILED(hr) || raw == nullptr) return std::filesystem::path{};
    std::filesystem::path result(raw);
    CoTaskMemFree(raw);
    return result;
}

std::filesystem::path executable_dir() {
    std::vector<wchar_t> buffer(MAX_PATH);
    DWORD size = GetModuleFileNameW(nullptr, buffer.data(),
                                    static_cast<DWORD>(buffer.size()));
    while (size == buffer.size() && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        buffer.resize(buffer.size() * 2);
        size = GetModuleFileNameW(nullptr, buffer.data(),
                                  static_cast<DWORD>(buffer.size()));
    }
    if (size == 0) return std::filesystem::path{};
    return std::filesystem::path(std::wstring(buffer.data(), size))
        .parent_path();
}

class NativePaths : public PlatformPaths {
public:
    NativePaths(std::filesystem::path config_dir,
                std::filesystem::path resource_dir)
        : config_dir_(std::move(config_dir)),
          resource_dir_(std::move(resource_dir)) {}

    std::filesystem::path user_config_dir() const override {
        return config_dir_;
    }
    // Beside the settings.
    std::filesystem::path user_log_dir() const override {
        return config_dir_ / L"logs";
    }
    std::filesystem::path resource_dir() const override {
        return resource_dir_;
    }

private:
    std::filesystem::path config_dir_;
    std::filesystem::path resource_dir_;
};

}  // namespace

bool keep_no_windows() { return false; }

std::unique_ptr<PlatformPaths> make_native_paths() {
    return std::make_unique<NativePaths>(local_app_data_dir() / L"OpenSupcom",
                                         executable_dir());
}

}  // namespace osc::platform

#endif  // defined(_WIN32)
