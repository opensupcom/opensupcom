#include "platform/directory_picker.hpp"

#include <utility>

namespace osc::platform {

#if !defined(__APPLE__) // directory_picker_mac.mm
std::unique_ptr<DirectoryPicker> make_native_picker() {
    return std::make_unique<NoPicker>();
}
#endif

bool NoPicker::open(std::string_view, const std::filesystem::path&) {
    return !std::exchange(asked_, true);
}

DirectoryPicker::Result NoPicker::poll() {
    if (!std::exchange(asked_, false)) return {};
    return {Status::Failed, {}, "There is no folder chooser on this system yet. Type the folder into the field."};
}

void ScriptedPicker::queue(Result result) {
    queued_.push_back(std::move(result));
}

bool ScriptedPicker::open(std::string_view title,
                          const std::filesystem::path& start) {
    if (pending_) return false;  // one dialog at a time
    pending_ = true;
    last_title_ = std::string(title);
    last_start_ = start;
    ++open_count_;
    return true;
}

void ScriptedPicker::hold(int polls) { hold_ = polls; }

ScriptedPicker::Result ScriptedPicker::poll() {
    if (!pending_) return Result{};  // Idle

    // Still open.
    if (hold_ > 0) {
        --hold_;
        return Result{Status::Pending, {}, {}};
    }

    // With nothing left it fails and does not wait for ever.
    if (next_ >= queued_.size()) {
        pending_ = false;
        return Result{Status::Failed, {}, "scripted picker: no queued result"};
    }

    pending_ = false;
    return queued_[next_++];
}

}  // namespace osc::platform
