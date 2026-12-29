// The folder dialog of macOS (NSOpenPanel), without waiting for it. Its handler may still be
// called when the picker is gone, so it holds on to the State and not to the picker. Without
// ARC: the panel is retained in open() and released once, by whoever comes first, the handler
// or the destructor.

#include "platform/directory_picker.hpp"

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace osc::platform {
namespace {

// Shared with the handler, which may outlive the picker.
struct State {
    std::mutex lock;
    DirectoryPicker::Status status = DirectoryPicker::Status::Idle;
    DirectoryPicker::Result result;
    NSOpenPanel* panel = nil;  // strong under MRC: retained on open,
                               // Released by complete() or ~NativePicker, whichever comes
                               // first.
};

std::string failure_reason(NSException* e) {
    if (e == nil) return "native picker: could not present panel";
    NSString* name = [e name];
    NSString* reason = [e reason];
    std::string out = "native picker: ";
    if (name != nil) out += std::string([name UTF8String]);
    if (reason != nil) {
        if (!out.empty()) out += ": ";
        out += std::string([reason UTF8String]);
    }
    return out;
}

class NativePicker : public DirectoryPicker {
public:
    NativePicker() : state_(std::make_shared<State>()) {}

    ~NativePicker() override {
        // Not cancelled, because that would call the handler at once and wait for the lock for
        // ever.
        std::lock_guard<std::mutex> g(state_->lock);
        if (state_->panel != nil) {
            [state_->panel release];
            state_->panel = nil;
        }
    }

    NativePicker(const NativePicker&) = delete;
    NativePicker& operator=(const NativePicker&) = delete;

    bool open(std::string_view title,
              const std::filesystem::path& start) override {
        @autoreleasepool {
            NSOpenPanel* panel = [[NSOpenPanel openPanel] retain];

            [panel setCanChooseFiles:NO];
            [panel setCanChooseDirectories:YES];
            [panel setAllowsMultipleSelection:NO];
            [panel setCanCreateDirectories:YES];
            [panel setResolvesAliases:YES];
            // FAF's client keeps its data in ~/.faforever, which one could not choose.
            [panel setShowsHiddenFiles:YES];

            if (!title.empty()) {
                NSString* t = [NSString stringWithUTF8String:
                    std::string(title).c_str()];
                if (t != nil) [panel setMessage:t];
            }
            if (!start.empty()) {
                NSString* s = [NSString stringWithUTF8String:
                    start.string().c_str()];
                if (s != nil) {
                    [panel setDirectoryURL:[NSURL fileURLWithPath:s]];
                }
            }

            std::lock_guard<std::mutex> g(state_->lock);
            // Only when the last answer has been fetched.
            if (state_->status != Status::Idle) {
                [panel release];
                return false;
            }

            state_->status = Status::Pending;
            state_->result = Result{Status::Pending, {}, {}};
            state_->panel = panel;

            // The State is copied into the handler, never `this`.
            std::shared_ptr<State> state = state_;
            NSOpenPanel* p = panel;
            void (^handler)(NSModalResponse) = ^(NSModalResponse response) {
                std::lock_guard<std::mutex> g(state->lock);

                // Unless the destructor has done it already.
                if (state->panel == p) {
                    [state->panel release];
                    state->panel = nil;
                }

                // This should not happen, so it is noted.
                if (state->status != Status::Pending) {
                    state->status = Status::Failed;
                    state->result = Result{Status::Failed, {},
                        "native picker: completion without an open request"};
                    return;
                }

                if (response == NSModalResponseOK) {
                    NSURL* url = [[p URLs] firstObject];
                    if (url != nil) {
                        NSString* path = [url path];
                        state->result = Result{Status::Chosen,
                            std::filesystem::path([path UTF8String]), {}};
                    } else {
                        // OK without a folder is a failure, not a cancel.
                        state->result = Result{Status::Failed, {},
                            "native picker: OK with no selection"};
                    }
                } else {
                    // No error.
                    state->result = Result{Status::Cancelled, {}, {}};
                }
                state->status = state->result.status;
            };

            @try {
                // Returns at once.
                [panel beginWithCompletionHandler:handler];
            } @catch (NSException* e) {
                // Without a desktop this can throw. The handler is never called then.
                [state_->panel release];
                state_->panel = nil;
                state_->status = Status::Failed;
                state_->result = Result{Status::Failed, {},
                    failure_reason(e)};
            }
            return true;
        }
    }

    Result poll() override {
        std::lock_guard<std::mutex> g(state_->lock);
        if (state_->status == Status::Idle) {
            return Result{};  // Idle: nothing has been requested.
        }
        if (state_->status == Status::Pending) {
            return Result{Status::Pending, {}, {}};
        }
        // The answer is given once, and then the next one may begin.
        Result out = std::move(state_->result);
        state_->status = Status::Idle;
        state_->result = Result{};
        return out;
    }

private:
    std::shared_ptr<State> state_;
};

}  // namespace

std::unique_ptr<DirectoryPicker> make_native_picker() {
    return std::unique_ptr<DirectoryPicker>(new NativePicker());
}

}  // namespace osc::platform
