#include "platform/show_in_folder.hpp"

#import <AppKit/AppKit.h>

namespace osc::platform {

bool show_in_folder(const std::filesystem::path& file) {
    @autoreleasepool {
        std::error_code ec;
        NSString* path = [NSString stringWithUTF8String:file.c_str()];
        if (path == nil || !std::filesystem::exists(file, ec)) return false;
        [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:path] ]];
        return true;
    }
}

} // namespace osc::platform
