#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The system's dialog for choosing a folder. macOS has its own (directory_picker_mac.mm); the
// others have none yet. It does not wait, because the screen goes on being drawn: open()
// begins, and poll() is asked in every frame.

namespace osc::platform {

class DirectoryPicker {
public:
    enum class Status {
        Idle,       // Nothing requested since the last result was taken.
        Pending,    // The host dialog is open.
        Chosen,     // `path` holds the selection.
        Cancelled,  // The user dismissed the dialog. Not an error.
        Failed,     // The host could not present a dialog. `error` says why.
    };

    struct Result {
        Status status = Status::Idle;
        std::filesystem::path path;
        std::string error;
    };

    virtual ~DirectoryPicker() = default;

    // False while one is open.
    virtual bool open(std::string_view title,
                      const std::filesystem::path& start) = 0;

    // Once a frame. Pending while it is open, then Chosen, Cancelled or Failed once, then Idle
    // again.
    virtual Result poll() = 0;
};

// The system's own.
std::unique_ptr<DirectoryPicker> make_native_picker();

// For a system that has none yet: open() works and poll() answers Failed, so the
// screen tells the player to type the folder instead of a button that does nothing.
class NoPicker : public DirectoryPicker {
public:
    bool open(std::string_view title,
              const std::filesystem::path& start) override;
    Result poll() override;

private:
    bool asked_ = false;
};

// For tests: gives the answers that were put in, one after the other.
class ScriptedPicker : public DirectoryPicker {
public:
    void queue(Result result);

    /// Stays open for that many polls, as a real one does.
    void hold(int polls);

    bool open(std::string_view title,
              const std::filesystem::path& start) override;
    Result poll() override;

    // What open() was called with.
    const std::string& last_title() const { return last_title_; }
    const std::filesystem::path& last_start() const { return last_start_; }
    int open_count() const { return open_count_; }

private:
    std::vector<Result> queued_;
    std::size_t next_ = 0;
    bool pending_ = false;
    int hold_ = 0;
    std::string last_title_;
    std::filesystem::path last_start_;
    int open_count_ = 0;
};

}  // namespace osc::platform
