// The folders on macOS, by Foundation, so that it works in a sandbox as well. The settings are
// under the fixed name "OpenSupcom" and not the bundle's identifier, which a program from the
// build folder has not. The program's own files are in the bundle's Resources, or beside the
// program when there is no bundle.

#include "platform/platform_paths.hpp"

#import <Foundation/Foundation.h>

#include <string>
#include <utility>

namespace osc::platform {
namespace {

std::filesystem::path application_support_dir() {
    @autoreleasepool {
        NSArray<NSString*>* directories =
            NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory,
                                                NSUserDomainMask, YES);
        if (directories.count == 0) return std::filesystem::path{};

        NSString* base = [directories firstObject];
        return std::filesystem::path(base.UTF8String) / "OpenSupcom";
    }
}

// ~/Library/Logs/OpenSupcom, where Console.app looks. Foundation has no name for that folder,
// so it is Library and "Logs".
std::filesystem::path user_logs_dir() {
    @autoreleasepool {
        NSArray<NSString*>* directories = NSSearchPathForDirectoriesInDomains(
            NSLibraryDirectory, NSUserDomainMask, YES);
        if (directories.count == 0) return std::filesystem::path{};
        return std::filesystem::path([[directories firstObject] UTF8String]) /
               "Logs" / "OpenSupcom";
    }
}

std::filesystem::path bundled_resource_dir() {
    @autoreleasepool {
        NSString* resources = [[NSBundle mainBundle] resourcePath];
        if (resources.length == 0) return std::filesystem::path{};
        return std::filesystem::path(resources.UTF8String);
    }
}

class NativePaths : public PlatformPaths {
public:
    NativePaths(std::filesystem::path config_dir,
                std::filesystem::path resource_dir,
                std::filesystem::path log_dir)
        : config_dir_(std::move(config_dir)),
          resource_dir_(std::move(resource_dir)),
          log_dir_(std::move(log_dir)) {}

    std::filesystem::path user_config_dir() const override {
        return config_dir_;
    }
    std::filesystem::path user_log_dir() const override { return log_dir_; }
    std::filesystem::path resource_dir() const override {
        return resource_dir_;
    }

private:
    std::filesystem::path config_dir_;
    std::filesystem::path resource_dir_;
    std::filesystem::path log_dir_;
};

}  // namespace

bool keep_no_windows() {
    @autoreleasepool {
        // The registration domain: nothing is written to the user's preferences, and
        // `defaults write ... ApplePersistenceIgnoreState` still has the last word.
        NSString* const ignore = @"ApplePersistenceIgnoreState";
        [[NSUserDefaults standardUserDefaults] registerDefaults:@{ignore : @YES}];
        return [[NSUserDefaults standardUserDefaults] boolForKey:ignore];
    }
}

std::unique_ptr<PlatformPaths> make_native_paths() {
    return std::make_unique<NativePaths>(application_support_dir(),
                                         bundled_resource_dir(),
                                         user_logs_dir());
}

}  // namespace osc::platform
