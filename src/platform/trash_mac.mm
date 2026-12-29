#include "platform/notice.hpp"

#import <Foundation/Foundation.h>

namespace osc::platform {

bool move_to_trash(const std::filesystem::path& folder) {
    @autoreleasepool {
        NSString* path = [NSString stringWithUTF8String:folder.c_str()];
        if (path == nil) return false;
        return [[NSFileManager defaultManager] trashItemAtURL:[NSURL fileURLWithPath:path
                                                                        isDirectory:YES]
                                             resultingItemURL:nil
                                                        error:nil] == YES;
    }
}

} // namespace osc::platform
