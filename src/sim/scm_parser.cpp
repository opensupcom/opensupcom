#include <cstdlib>
#include <set>
#include "sim/scm_parser.hpp"

#include "core/byte_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstring>
#include <string>

#include <spdlog/spdlog.h>
#include <spdlog/fmt/ranges.h>

namespace osc::sim {

namespace {

bool read_scm_header(ByteReader& reader, std::string_view name) {
    if (reader.remaining() < 48) {
        reject_file("SCM", name, "too small for a header ({} bytes)",
                    reader.remaining());
        return false;
    }
    if (reader.read_text(4) != "MODL") {
        reject_file("SCM", name, "invalid magic");
        return false;
    }
    if (const u32 version = reader.read_u32(); version != 5) {
        reject_file("SCM", name, "unsupported version {}", version);
        return false;
    }
    return true;
}

} // anonymous namespace

std::optional<BoneData> parse_scm_bones(const std::vector<char>& file_data,
                                        std::string_view name) {
    ByteReader reader(file_data);
    if (!read_scm_header(reader, name)) return std::nullopt;

    u32 bone_offset = reader.read_u32();
    u32 weighted_bone_count = reader.read_u32(); // field 4: skinned/animated bones

    // The array holds total_bone_count entries: first the bones that move vertices, then those
    // that only mark places, such as muzzles.
    reader.skip(7 * 4);                        // vert_offset .. info_count
    u32 total_bone_count = reader.read_u32();  // field 12 (reader now at byte 48)

    // Without a usable total, those that move vertices.
    u32 bone_count = (total_bone_count >= weighted_bone_count)
                         ? total_bone_count : weighted_bone_count;

    if (bone_count == 0) return reject_file("SCM", name, "no bones");

    // One name after the other, always from byte 64 on, whatever stands before it (exe
    // 0x0053e4d0). The last four bytes before the bones are the next marker.
    constexpr size_t name_section_start = 64;
    if (bone_offset < name_section_start || bone_offset > file_data.size())
        return reject_file("SCM", name, "bone offset {} is outside the {}-byte file",
                           bone_offset, file_data.size());
    const size_t name_section_length =
        bone_offset >= name_section_start + 4
            ? bone_offset - 4 - name_section_start
            : bone_offset - name_section_start;
    reader.seek(name_section_start);
    const auto names = split_names(reader.read_text(name_section_length));

    // 108 bytes a bone: 16 floats of matrix, 3 of position, 4 of rotation, the offset of the
    // name at byte 92, the parent at byte 96, and 8 bytes of nothing.
    static constexpr size_t BONE_ENTRY_SIZE = 108;
    reader.seek(bone_offset);

    if (!reader.can_hold(bone_count, BONE_ENTRY_SIZE))
        return reject_file("SCM", name, "{} bones do not fit after offset {}",
                           bone_count, bone_offset);

    BoneData result;
    result.bones.resize(bone_count);

    for (u32 i = 0; i < bone_count; i++) {
        auto& bone = result.bones[i];

        if (i < names.size()) {
            bone.name = names[i];
        } else {
            bone.name = "bone_" + std::to_string(i);
        }

        // Column-major in the file already, with the translation in floats 12 to 14.
        for (int k = 0; k < 16; k++)
            bone.inverse_bind_pose[k] = reader.read_f32();

        bone.local_position.x = reader.read_f32();
        bone.local_position.y = reader.read_f32();
        bone.local_position.z = reader.read_f32();

        // Relative to the parent. The file has w first.
        bone.local_rotation.w = reader.read_f32();
        bone.local_rotation.x = reader.read_f32();
        bone.local_rotation.y = reader.read_f32();
        bone.local_rotation.z = reader.read_f32();

        // The offset of the name, which was read above.
        reader.skip(4);

        bone.parent_index = reader.read_i32();

        reader.skip(8);
    }

    for (i32 i = 0; i < static_cast<i32>(result.bones.size()); i++) {
        std::string lower = result.bones[i].name;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        result.name_to_index[lower] = i;
    }

    // The rest pose by the chain of parents, as retail does it for units, so that a bone that
    // moves takes its children along. Parents come before children.
    for (u32 i = 0; i < bone_count; i++) {
        auto& bone = result.bones[i];
        if (bone.parent_index < 0 ||
            bone.parent_index >= static_cast<i32>(bone_count)) {
            bone.world_position = bone.local_position;
            bone.world_rotation = bone.local_rotation;
        } else {
            const auto& parent = result.bones[bone.parent_index];
            const Vector3 off =
                quat_rotate(parent.world_rotation, bone.local_position);
            bone.world_position = {parent.world_position.x + off.x,
                                   parent.world_position.y + off.y,
                                   parent.world_position.z + off.z};
            bone.world_rotation =
                quat_multiply(parent.world_rotation, bone.local_rotation);
        }
    }

    // The inverse bind matrices say the same by another way; a difference means that the file
    // was read wrongly.
    for (u32 i = 0; i < bone_count; i++) {
        const auto& bone = result.bones[i];
        const auto& m = bone.inverse_bind_pose;
        const f32 tx = m[12], ty = m[13], tz = m[14];
        const Vector3 from_matrix = {
            -(m[0] * tx + m[1] * ty + m[2] * tz),
            -(m[4] * tx + m[5] * ty + m[6] * tz),
            -(m[8] * tx + m[9] * ty + m[10] * tz)};
        const f32 err = std::fabs(bone.world_position.x - from_matrix.x) +
                        std::fabs(bone.world_position.y - from_matrix.y) +
                        std::fabs(bone.world_position.z - from_matrix.z);
        if (err > 0.05f) {
            static std::set<std::string> warned;
            if (warned.insert(bone.name).second) {
                spdlog::warn("[bone] '{}' chain gives ({:.2f},{:.2f},{:.2f}) but "
                             "the inverse-bind matrix says ({:.2f},{:.2f},{:.2f})"
                             " — err {:.3f}; the accumulation is wrong and every"
                             " muzzle, beam origin and bone effect on this model"
                             " is misplaced",
                             bone.name, bone.world_position.x,
                             bone.world_position.y, bone.world_position.z,
                             from_matrix.x, from_matrix.y, from_matrix.z, err);
            }
        }
    }

    // OSC_BONE_ACC=1 tries both orders of components and of multiplication and logs which of
    // them gives the positions of the bind matrices.
    if (std::getenv("OSC_BONE_ACC")) {
        struct Cand { const char* name; bool wxyz; bool child_first; };
        static const Cand cands[4] = {
            {"xyzw,parent*child", false, false},
            {"xyzw,child*parent", false, true},
            {"wxyz,parent*child", true,  false},
            {"wxyz,child*parent", true,  true},
        };
        for (const auto& c : cands) {
            std::vector<Vector3> pos(bone_count);
            std::vector<Quaternion> rot(bone_count);
            f32 worst = 0;
            bool ordered = true;
            for (u32 i = 0; i < bone_count; i++) {
                const auto& b = result.bones[i];
                Quaternion lq = b.local_rotation;
                if (c.wxyz) {  // reinterpret the four floats as w,x,y,z
                    lq = Quaternion{b.local_rotation.y, b.local_rotation.z,
                                    b.local_rotation.w, b.local_rotation.x};
                }
                if (b.parent_index < 0 ||
                    b.parent_index >= static_cast<i32>(bone_count)) {
                    pos[i] = b.local_position;
                    rot[i] = lq;
                } else {
                    // A child before its parent would make the result worthless.
                    if (b.parent_index >= static_cast<i32>(i)) ordered = false;
                    const auto& pp = pos[b.parent_index];
                    const auto& pr = rot[b.parent_index];
                    const Vector3 off = quat_rotate(pr, b.local_position);
                    pos[i] = {pp.x + off.x, pp.y + off.y, pp.z + off.z};
                    rot[i] = c.child_first ? quat_multiply(lq, pr)
                                           : quat_multiply(pr, lq);
                }
                const auto& t = result.bones[i].world_position; // inverse-bind
                worst = std::max(worst,
                                 std::fabs(pos[i].x - t.x) +
                                 std::fabs(pos[i].y - t.y) +
                                 std::fabs(pos[i].z - t.z));
            }
            spdlog::info("BONEACC {} bones={} worstErr={:.4f} {}{}",
                         c.name, bone_count, worst,
                         worst < 0.01f ? "AGREES" : "disagrees",
                         ordered ? "" : " (CHILD BEFORE PARENT — unusable)");
        }
    }

    // OSC_BONE_DUMP=<part of a name> prints the pose from the chain beside the one from the
    // matrices.
    if (const char* want = std::getenv("OSC_BONE_DUMP")) {
        for (u32 i = 0; i < bone_count; i++) {
            const auto& b = result.bones[i];
            if (b.name.find(want) == std::string::npos) continue;
            if (b.parent_index >= 0 &&
                b.parent_index < static_cast<i32>(bone_count)) {
                // Both matrices are inverses, so a position is -M^T t. The difference in the
                // parent's frame should be the stored local position.
                const auto& pm = result.bones[b.parent_index].inverse_bind_pose;
                const f32 ptx = pm[12], pty = pm[13], ptz = pm[14];
                const Vector3 pabs = {
                    -(pm[0] * ptx + pm[1] * pty + pm[2] * ptz),
                    -(pm[4] * ptx + pm[5] * pty + pm[6] * ptz),
                    -(pm[8] * ptx + pm[9] * pty + pm[10] * ptz)};
                const Vector3 d = {b.world_position.x - pabs.x,
                                   b.world_position.y - pabs.y,
                                   b.world_position.z - pabs.z};
                // M is the transposed rotation, so it takes the world into the parent's frame.
                const Vector3 dpar = {
                    pm[0] * d.x + pm[4] * d.y + pm[8] * d.z,
                    pm[1] * d.x + pm[5] * d.y + pm[9] * d.z,
                    pm[2] * d.x + pm[6] * d.y + pm[10] * d.z};
                const f32 err =
                    std::fabs(dpar.x - b.local_position.x) +
                    std::fabs(dpar.y - b.local_position.y) +
                    std::fabs(dpar.z - b.local_position.z);
                spdlog::info("BONECHECK '{}' derivedLocal=({:.3f},{:.3f},{:.3f})"
                             " storedLocal=({:.3f},{:.3f},{:.3f}) err={:.3f} {}",
                             b.name, dpar.x, dpar.y, dpar.z,
                             b.local_position.x, b.local_position.y,
                             b.local_position.z, err,
                             err < 0.05f ? "MATCH (parse is sound)"
                                         : "MISMATCH (stride/offsets wrong)");
            }
            spdlog::info("BONEDUMP [{}] '{}' parent={} local=({:.2f},{:.2f},"
                         "{:.2f}) accum=({:.2f},{:.2f},{:.2f}) M=[{}]",
                         i, b.name, b.parent_index, b.local_position.x,
                         b.local_position.y, b.local_position.z,
                         b.world_position.x, b.world_position.y,
                         b.world_position.z,
                         fmt::join(b.inverse_bind_pose, ","));
        }
    }

    spdlog::debug("SCM: parsed {} bones ({} weighted)", bone_count,
                  weighted_bone_count);
    return result;
}

std::optional<SCMMesh> parse_scm_mesh(const std::vector<char>& file_data,
                                      std::string_view name) {
    ByteReader reader(file_data);
    if (!read_scm_header(reader, name)) return std::nullopt;

    // bone_offset, bone_count, vert_offset, extra_vert_offset, vert_count, index_offset,
    // index_count, info_offset, info_count, total_bone_count
    reader.skip(4); // bone_offset
    u32 bone_count = reader.read_u32();
    u32 vert_offset = reader.read_u32();
    reader.skip(4); // extra_vert_offset
    u32 vert_count = reader.read_u32();
    u32 index_offset = reader.read_u32();
    u32 index_count = reader.read_u32();
    // Skip remaining: info_offset, info_count, total_bone_count
    // reader is now at byte 48

    if (vert_count == 0 || index_count == 0) {
        spdlog::debug("SCM '{}': no vertices or indices", name);
        return std::nullopt;
    }

    // 68 bytes a vertex: position, normal, tangent and binormal (3 floats each), two pairs of
    // texture coordinates, 4 bone numbers. The normal is the vector at +12 (Moho 0x103b1445).
    static constexpr size_t VERT_SIZE = 68;
    if (!reader.seek(vert_offset) || !reader.can_hold(vert_count, VERT_SIZE))
        return reject_file("SCM", name, "{} vertices do not fit after offset {}",
                           vert_count, vert_offset);

    SCMMesh mesh;
    mesh.vertices.resize(vert_count);

    for (u32 i = 0; i < vert_count; i++) {
        auto& v = mesh.vertices[i];
        v.px = reader.read_f32();
        v.py = reader.read_f32();
        v.pz = reader.read_f32();
        v.nx = reader.read_f32();
        v.ny = reader.read_f32();
        v.nz = reader.read_f32();
        v.tx = reader.read_f32();
        v.ty = reader.read_f32();
        v.tz = reader.read_f32();
        v.bx = reader.read_f32();
        v.by = reader.read_f32();
        v.bz = reader.read_f32();
        v.u = reader.read_f32();
        v.v = reader.read_f32();
        // For the normal map.
        v.u2 = reader.read_f32();
        v.v2 = reader.read_f32();
        for (auto& bone_index : v.bone_indices) bone_index = reader.read_u8();
        // The shader indexes with these.
        const u8 max_bone =
            static_cast<u8>(std::clamp<u32>(bone_count, 1, 256) - 1);
        for (int bi = 0; bi < 4; bi++)
            if (v.bone_indices[bi] > max_bone) v.bone_indices[bi] = max_bone;
        // The file has no weights: a quarter for each of the four, which add up where they name
        // the same bone.
        v.bone_weights[0] = 0.25f;
        v.bone_weights[1] = 0.25f;
        v.bone_weights[2] = 0.25f;
        v.bone_weights[3] = 0.25f;
    }

    // index_count counts indices, not triangles.
    static constexpr size_t INDEX_SIZE = 2; // u16 per index
    if (!reader.seek(index_offset) || !reader.can_hold(index_count, INDEX_SIZE))
        return reject_file("SCM", name, "{} indices do not fit after offset {}",
                           index_count, index_offset);

    mesh.indices.resize(index_count);
    bool inside = true;
    for (auto& index : mesh.indices) {
        index = reader.read_u16();
        inside = inside && index < vert_count;
    }
    if (!inside) {
        // Triangles with vertices that do not exist are left out and the rest is kept, because
        // retail loads such files: six models of the BlackOps mod.
        const size_t triangles = mesh.indices.size() / 3;
        std::vector<u32> whole;
        for (size_t i = 0; i < triangles * 3; i += 3) {
            const u32* t = &mesh.indices[i];
            if (std::max({t[0], t[1], t[2]}) < vert_count)
                whole.insert(whole.end(), t, t + 3);
        }
        if (whole.empty())
            return reject_file("SCM", name, "no triangle stays in its {} vertices",
                               vert_count);
        spdlog::warn("SCM '{}': {} of {} triangles use vertices the model does "
                     "not have and are left out", name,
                     triangles - whole.size() / 3, triangles);
        mesh.indices = std::move(whole);
    }

    spdlog::debug("SCM mesh: parsed {} vertices, {} indices ({} triangles)",
                   vert_count, index_count, index_count / 3);
    return mesh;
}

} // namespace osc::sim
