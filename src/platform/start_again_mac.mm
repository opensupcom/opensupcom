// The bundle is opened by NSWorkspace, as the Finder does it: a program that is only spawned from inside
// of a bundle is no app of its own for the Dock, and does not come to the front.

#include "platform/start_again.hpp"

#import <AppKit/AppKit.h>

namespace osc::platform {

bool spawn(const char* program, const std::vector<std::string>& options); // start_again.cpp

namespace {

bool open_app(NSURL* app, const std::vector<std::string>& options) {
    NSWorkspaceOpenConfiguration* how = [NSWorkspaceOpenConfiguration configuration];
    how.createsNewApplicationInstance = YES; // or this one would only be told to come to the front
    how.addsToRecentItems = NO;
    NSMutableArray<NSString*>* arguments = [NSMutableArray array];
    for (const auto& option : options)
        if (NSString* text = [NSString stringWithUTF8String:option.c_str()]) [arguments addObject:text];
    how.arguments = arguments;
    // The system hands on nothing of our environment, and a developer has the game's folders there.
    NSMutableDictionary<NSString*, NSString*>* environment = [NSMutableDictionary dictionary];
    NSDictionary<NSString*, NSString*>* ours = NSProcessInfo.processInfo.environment;
    for (NSString* name in ours)
        if ([name hasPrefix:@"OSC_"]) environment[name] = ours[name];
    how.environment = environment;

    __block bool started = false;
    dispatch_semaphore_t answered = dispatch_semaphore_create(0);
    // The answer comes on a queue of its own, so it can be waited for here.
    [NSWorkspace.sharedWorkspace openApplicationAtURL:app
                                        configuration:how
                                    completionHandler:^(NSRunningApplication* other, NSError*) {
                                        started = other != nil;
                                        dispatch_semaphore_signal(answered);
                                    }];
    dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC));
    return started;
}

} // namespace

bool start_again(const std::vector<std::string>& options) {
    @autoreleasepool {
        NSBundle* bundle = NSBundle.mainBundle;
        if ([bundle.bundleURL.pathExtension isEqualToString:@"app"]) return open_app(bundle.bundleURL, options);
        return bundle.executablePath != nil && spawn(bundle.executablePath.fileSystemRepresentation, options);
    }
}

} // namespace osc::platform
