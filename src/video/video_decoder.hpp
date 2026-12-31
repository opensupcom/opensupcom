#pragma once

#include "core/types.hpp"

#include <vector>

struct plm_t;

namespace osc::video {

/// Plays MPEG-1 films by pl_mpeg. Has a copy of the file.
class VideoDecoder {
public:
    VideoDecoder() = default;
    ~VideoDecoder();

    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    /// Plain MPEG-1.
    bool open(const u8* data, size_t size);

    /// An SFD file, or plain MPEG-1.
    bool open_file(const u8* file_data, size_t file_size);

    /// False when there are no more, unless it repeats.
    bool decode_next_frame();
    /// Whether it has run out of frames.
    bool ended() const { return ended_; }

    const u8* rgba_data() const { return rgba_buf_.data(); }
    u32 width() const { return width_; }
    u32 height() const { return height_; }
    f64 framerate() const { return framerate_; }
    bool is_open() const { return plm_ != nullptr; }

    /// There is a picture. Before that it is black, and nobody should draw it.
    bool first_frame_ready() const { return first_frame_ready_; }

    /// In seconds, 0 if not known.
    f64 duration() const;
    i32 total_frames() const;
    i32 frames_decoded() const { return frames_decoded_; }

    /// Goes on by `dt` seconds. True if there is a new picture.
    bool advance(f64 dt);

    void set_loop(bool loop);
    void rewind();
    void close();

private:
    /// See the definition.
    void prime_first_frame();

    plm_t* plm_ = nullptr;
    std::vector<u8> mpeg_data_;
    std::vector<u8> rgba_buf_;
    u32 width_ = 0;
    u32 height_ = 0;
    f64 framerate_ = 0;
    bool loop_ = false;
    bool ended_ = false;
    f64 time_accum_ = 0.0;
    i32 frames_decoded_ = 0;
    bool first_frame_ready_ = false;
};

/// How long an SFD film is in seconds, by its own head. 0 for anything else.
f64 sfd_seconds(const u8* data, size_t size);

/// The MPEG-1 out of a CRI Sofdec file. Empty if it is none.
std::vector<u8> demux_sfd(const u8* data, size_t size);

} // namespace osc::video
