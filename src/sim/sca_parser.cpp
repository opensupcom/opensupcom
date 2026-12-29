#include "sim/sca_parser.hpp"

#include "core/byte_reader.hpp"

#include <spdlog/spdlog.h>

#include <cmath>

namespace osc::sim {

std::optional<SCAData> parse_sca(const std::vector<char>& file_data,
                                 std::string_view name) {
    ByteReader reader(file_data);

    if (file_data.size() < 36)
        return reject_file("SCA", name, "too small for a header ({} bytes)",
                           file_data.size());
    if (reader.read_text(4) != "ANIM")
        return reject_file("SCA", name, "invalid magic");

    u32 version = reader.read_u32();
    if (version != 5)
        return reject_file("SCA", name, "unsupported version {}", version);

    u32 num_frames = reader.read_u32();
    f32 duration = reader.read_f32();
    u32 num_bones = reader.read_u32();
    u32 name_offset = reader.read_u32();
    u32 link_offset = reader.read_u32();
    u32 anim_offset = reader.read_u32();
    u32 frame_size = reader.read_u32();

    if (num_frames == 0 || num_bones == 0)
        return reject_file("SCA", name, "no frames ({}) or bones ({})",
                           num_frames, num_bones);

    // Playback divides by it and turns the result into a frame index.
    if (!std::isfinite(duration))
        return reject_file("SCA", name, "duration is not a number");

    const u64 expected_frame_size = u64{num_bones} * 28 + 8;
    if (frame_size != expected_frame_size)
        return reject_file("SCA", name, "frame_size {} != expected {} (bones={})",
                           frame_size, expected_frame_size, num_bones);

    // The three offsets and the two tables behind them, all checked before
    // anything is read or sized from them.
    if (name_offset >= link_offset || link_offset > file_data.size() ||
        anim_offset > file_data.size())
        return reject_file("SCA", name,
                           "section offsets {} / {} / {} do not fit in {} bytes",
                           name_offset, link_offset, anim_offset,
                           file_data.size());
    reader.seek(anim_offset);
    if (!reader.can_hold(num_frames, frame_size))
        return reject_file("SCA", name, "{} frames of {} bytes do not fit",
                           num_frames, frame_size);
    // The frames are the last thing in the file.
    const size_t frames_start =
        file_data.size() - static_cast<size_t>(u64{num_frames} * frame_size);

    // name_offset points behind the "NAME" tag. The names run up to the "LINK" tag before
    // link_offset.
    reader.seek(name_offset);
    std::string name_block = reader.read_text(link_offset - name_offset);
    if (name_block.ends_with("LINK")) name_block.resize(name_block.size() - 4);

    // Some files put the tag here instead.
    if (reader.remaining() >= 4 && reader.read_text(4) != "LINK")
        reader.seek(link_offset);
    if (!reader.can_hold(num_bones, 4))
        return reject_file("SCA", name, "parent table of {} bones does not fit",
                           num_bones);

    SCAData result;
    result.num_frames = num_frames;
    result.num_bones = num_bones;
    result.duration = duration;
    result.bone_names = split_names(name_block);
    // There may be fewer names than bones.
    while (result.bone_names.size() < num_bones) {
        result.bone_names.push_back("bone_" +
                                    std::to_string(result.bone_names.size()));
    }
    result.parent_indices.resize(num_bones);
    for (auto& parent : result.parent_indices) parent = reader.read_i32();

    reader.seek(frames_start);
    result.frames.resize(num_frames);
    for (auto& frame : result.frames) {
        frame.time = reader.read_f32();
        reader.skip(4); // flags

        frame.bones.resize(num_bones);
        for (auto& bone : frame.bones) {
            bone.position.x = reader.read_f32();
            bone.position.y = reader.read_f32();
            bone.position.z = reader.read_f32();
            // The file has w first.
            f32 w = reader.read_f32();
            f32 x = reader.read_f32();
            f32 y = reader.read_f32();
            f32 z = reader.read_f32();
            bone.rotation = {x, y, z, w};
        }
    }

    // Some exporters leave the times out: spread the frames evenly.
    bool all_zero = true;
    for (auto& fr : result.frames) {
        if (fr.time > 0.0001f) { all_zero = false; break; }
    }
    if (all_zero && num_frames > 1) {
        f32 dt = duration / static_cast<f32>(num_frames - 1);
        for (u32 i = 0; i < num_frames; i++) {
            result.frames[i].time = static_cast<f32>(i) * dt;
        }
    }

    spdlog::debug("SCA: parsed {} frames, {} bones, {:.2f}s duration",
                  num_frames, num_bones, duration);
    return result;
}

} // namespace osc::sim
