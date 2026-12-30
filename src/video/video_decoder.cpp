// PLM_NO_STDIO also takes away the include that pl_mpeg gets size_t from.
#include <stddef.h>
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

#include "video/video_decoder.hpp"

#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace osc::video {

VideoDecoder::~VideoDecoder() { close(); }

void VideoDecoder::close() {
    if (plm_) {
        plm_destroy(plm_);
        plm_ = nullptr;
    }
    mpeg_data_.clear();
    rgba_buf_.clear();
    width_ = height_ = 0;
    framerate_ = 0;
    frames_decoded_ = 0;
    time_accum_ = 0.0;
    first_frame_ready_ = false;
    ended_ = false;
}

bool VideoDecoder::open(const u8* data, size_t size) {
    close();
    if (!data || size == 0) return false;

    mpeg_data_.assign(data, data + size);
    plm_ = plm_create_with_memory(mpeg_data_.data(),
                                   static_cast<int>(mpeg_data_.size()), 0);
    if (!plm_) {
        spdlog::warn("VideoDecoder: pl_mpeg failed to open stream");
        mpeg_data_.clear();
        return false;
    }

    plm_set_audio_enabled(plm_, 0);
    width_ = static_cast<u32>(plm_get_width(plm_));
    height_ = static_cast<u32>(plm_get_height(plm_));
    framerate_ = plm_get_framerate(plm_);

    if (width_ == 0 || height_ == 0) {
        spdlog::warn("VideoDecoder: zero dimensions");
        close();
        return false;
    }

    // Black, in case somebody draws it before there is a picture.
    rgba_buf_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
    for (size_t i = 3; i < rgba_buf_.size(); i += 4) rgba_buf_[i] = 255;

    // The first picture now, so that there is one from the start.
    prime_first_frame();

    spdlog::info("VideoDecoder: opened {}x{} @ {:.1f} fps", width_, height_, framerate_);
    return true;
}

void VideoDecoder::prime_first_frame() {
    if (!plm_) return;

    // A film may begin in the middle of a group of pictures, and then the first ones are green.
    // So this goes on until there has been a whole picture, and one more, because pl_mpeg is
    // one behind. Only so far.
    const int kMaxPrime = 300; // generous vs any sane GOP length, still finite
    for (int i = 0; i < kMaxPrime; ++i) {
        if (!decode_next_frame()) return; // no (more) frames available; buffer stays black
        plm_video_t* vd = plm_->video_decoder; // created on the first decode
        if (vd && vd->has_decoded_intra) {
            decode_next_frame();
            first_frame_ready_ = true; // buffer now holds an intra-derived frame
            return;
        }
    }
    // Then whatever there is.
    first_frame_ready_ = (frames_decoded_ > 0);
    spdlog::warn("VideoDecoder: no intra frame within {} frames; "
                 "displaying first decoded frame as-is", kMaxPrime);
}

bool VideoDecoder::open_file(const u8* file_data, size_t file_size) {
    if (!file_data || file_size < 4) return false;

    if (file_size >= 4 &&
        file_data[0] == 0x00 && file_data[1] == 0x00 &&
        file_data[2] == 0x01 && file_data[3] == 0xB3) {
        return open(file_data, file_size);
    }

    auto mpeg = demux_sfd(file_data, file_size);
    if (!mpeg.empty()) {
        return open(mpeg.data(), mpeg.size());
    }

    // As plain MPEG-1.
    return open(file_data, file_size);
}

bool VideoDecoder::decode_next_frame() {
    if (!plm_) return false;

    plm_frame_t* frame = plm_decode_video(plm_);
    if (!frame) {
        if (loop_) {
            plm_rewind(plm_);
            frame = plm_decode_video(plm_);
        }
        ended_ = !frame;
        if (!frame) return false;
    }

    plm_frame_to_rgba(frame, rgba_buf_.data(),
                      static_cast<int>(width_) * 4);
    frames_decoded_++;
    return true;
}

f64 VideoDecoder::duration() const {
    return plm_ ? plm_get_duration(plm_) : 0.0;
}

i32 VideoDecoder::total_frames() const {
    if (!plm_ || framerate_ <= 0.0) return 0;
    return static_cast<i32>(duration() * framerate_ + 0.5);
}

bool VideoDecoder::advance(f64 dt) {
    if (!plm_ || framerate_ <= 0.0 || dt <= 0.0) return false;

    time_accum_ += dt;
    const f64 frame_dur = 1.0 / framerate_;
    bool decoded = false;
    int steps = 0;
    // Not more than four, or it would never catch up.
    while (time_accum_ >= frame_dur && steps < 4) {
        if (!decode_next_frame()) {
            time_accum_ = 0.0;
            return decoded;
        }
        decoded = true;
        time_accum_ -= frame_dur;
        steps++;
    }
    if (steps == 4) time_accum_ = 0.0; // drop backlog
    return decoded;
}

void VideoDecoder::set_loop(bool loop) {
    loop_ = loop;
    if (plm_) plm_set_loop(plm_, loop ? 1 : 0);
}

void VideoDecoder::rewind() {
    if (plm_) plm_rewind(plm_);
    ended_ = false;
}

f64 sfd_seconds(const u8* data, size_t size) {
    // The packet that begins with this name comes before the picture. At 0x9c in it are the
    // milliseconds, and behind them the number of pictures.
    static constexpr std::string_view kName = "SofdecStream";
    constexpr size_t kLength = 0x9c;
    if (!data) return 0.0;
    const u8* end = data + std::min<size_t>(size, 0x10000);
    const u8* head = std::search(data, end, kName.begin(), kName.end());
    if (end - head < static_cast<std::ptrdiff_t>(kLength + 4)) return 0.0;
    const u8* at = head + kLength;
    const u32 ms = u32{at[0]} | u32{at[1]} << 8 | u32{at[2]} << 16 | u32{at[3]} << 24;
    return ms / 1000.0;
}

std::vector<u8> demux_sfd(const u8* data, size_t size) {
    if (size < 8) return {};

    // "CRID" or "SFD\x00"
    bool is_crid = (data[0] == 'C' && data[1] == 'R' &&
                    data[2] == 'I' && data[3] == 'D');
    bool is_sfd = (data[0] == 'S' && data[1] == 'F' &&
                   data[2] == 'D' && data[3] == '\0');

    if (!is_crid && !is_sfd) return {};

    spdlog::debug("SFD demuxer: detected CRI Sofdec container");

    // Puts together the packets of the picture (0x000001E0 to 0x000001EF), without their heads.
    std::vector<u8> video;
    video.reserve(size);

    size_t pos = 0;
    while (pos + 4 <= size) {
        if (data[pos] == 0x00 && data[pos + 1] == 0x00 &&
            data[pos + 2] == 0x01) {

            u8 stream_id = data[pos + 3];

            // 0xE0 to 0xEF
            if (stream_id >= 0xE0 && stream_id <= 0xEF && pos + 6 <= size) {
                u16 packet_len = static_cast<u16>(data[pos + 4]) << 8 |
                                 static_cast<u16>(data[pos + 5]);

                // The header is part of the packet, so it is only read up to
                // the packet's own end.
                const size_t packet_end = pos + 6 + packet_len;
                if (packet_end > size) break; // cut off
                size_t payload = pos + 6;
                while (payload < packet_end && data[payload] == 0xFF) payload++;
                // The buffer flag (01xxxxxx) and the times
                if (payload < packet_end && (data[payload] & 0xC0) == 0x40)
                    payload += 2;
                if (payload < packet_end) {
                    const u8 flags = data[payload];
                    if ((flags & 0xF0) == 0x20) payload += 5;
                    else if ((flags & 0xF0) == 0x30) payload += 10;
                    else if (flags == 0x0F) payload += 1;
                }
                if (payload < packet_end)
                    video.insert(video.end(), data + payload, data + packet_end);
                pos = packet_end;
                continue;
            }
            // 0x000001BA, 12 bytes
            else if (stream_id == 0xBA) {
                pos += 12;
                continue;
            }
            else if (stream_id == 0xBB || stream_id == 0xBD ||
                     stream_id == 0xBE || stream_id == 0xBF ||
                     (stream_id >= 0xC0 && stream_id <= 0xDF)) {
                if (pos + 6 <= size) {
                    u16 plen = static_cast<u16>(data[pos + 4]) << 8 |
                               static_cast<u16>(data[pos + 5]);
                    pos = pos + 6 + plen;
                    continue;
                }
            }
        }
        pos++;
    }

    if (video.size() < 16) {
        spdlog::debug("SFD demuxer: insufficient video data extracted");
        return {};
    }

    spdlog::info("SFD demuxer: extracted {} bytes of MPEG-1 video", video.size());
    return video;
}

} // namespace osc::video
