#include "audio/xgs_parser.hpp"
#include "audio/xsb_parser.hpp" // volume_of_byte

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <fstream>

namespace osc::audio {

static constexpr char XGS_MAGIC[4] = {'X', 'G', 'S', 'F'};

static u16 read_u16(const u8* p) {
    return static_cast<u16>(p[0]) | (static_cast<u16>(p[1]) << 8);
}
static u32 read_u32(const u8* p) {
    return static_cast<u32>(p[0]) |
           (static_cast<u32>(p[1]) << 8) |
           (static_cast<u32>(p[2]) << 16) |
           (static_cast<u32>(p[3]) << 24);
}
static f32 read_f32(const u8* p) {
    u32 bits = read_u32(p);
    f32 v;
    std::memcpy(&v, &bits, 4);
    return v;
}

Result<void> XgsParser::parse(const fs::path& xgs_path) {
    categories_.clear();
    variables_.clear();
    rpcs_.clear();
    rpc_by_code_.clear();

    std::ifstream file(xgs_path, std::ios::binary);
    if (!file) {
        return Error("Failed to open XGS file: " + xgs_path.string());
    }
    file.seekg(0, std::ios::end);
    const auto end = file.tellg();
    if (end < 0) return Error("Failed to size XGS file");
    // 64 bits, so that adding to an offset from the file cannot wrap.
    const u64 file_size = static_cast<u64>(end);
    file.seekg(0);
    std::vector<u8> data(file_size);
    file.read(reinterpret_cast<char*>(data.data()),
              static_cast<std::streamsize>(file_size));
    if (!file) return Error("Failed to read XGS file");

    const u8* d = data.data();

    if (file_size < 0x4E + 64) return Error("XGS file too small");
    if (std::memcmp(d, XGS_MAGIC, 4) != 0) return Error("Invalid XGS magic");

    // XACT3, version 43: u16 content version @4, u16 tool @6, u32 date @10, u8 version @18,
    // then seven counts and eleven offsets.
    u16 category_count = read_u16(d + 0x13);
    u16 variable_count = read_u16(d + 0x15);
    u16 rpc_count = read_u16(d + 0x1B);
    u32 category_off = read_u32(d + 0x21);
    u32 variable_off = read_u32(d + 0x25);
    u32 category_name_index_off = read_u32(d + 0x2D);
    u32 variable_name_index_off = read_u32(d + 0x35);
    u32 category_name_off = read_u32(d + 0x39);
    u32 variable_name_off = read_u32(d + 0x3D);
    u32 rpc_off = read_u32(d + 0x41);

    // A damaged file is one without rules.
    const auto ok_off = [&](u64 off, u64 need) {
        return off != 0xFFFFFFFF && off < file_size && off + need <= file_size;
    };

    // -- Categories, 10 bytes each --
    // limit u8, fade in u16, fade out u16, behavior u8 (the top 3 bits), parent u16, volume u8,
    // visibility u8.
    if (!ok_off(category_off, category_count * 10u)) {
        return Error("XGS category table out of bounds");
    }
    categories_.resize(category_count);
    for (u16 i = 0; i < category_count; i++) {
        const u8* c = d + category_off + i * 10;
        categories_[i].instance_limit = c[0];
        categories_[i].fade_in_ms = read_u16(c + 1);
        categories_[i].fade_out_ms = read_u16(c + 3);
        categories_[i].max_instance_behavior = c[5] >> 3;
        categories_[i].parent = read_u16(c + 6);
        categories_[i].volume = volume_of_byte(c[8]);
    }

    // -- Variables, 13 bytes each --
    // accessibility u8, initial f32, min f32, max f32.
    if (!ok_off(variable_off, variable_count * 13u)) {
        return Error("XGS variable table out of bounds");
    }
    variables_.resize(variable_count);
    for (u16 i = 0; i < variable_count; i++) {
        const u8* v = d + variable_off + i * 13;
        variables_[i].initial = read_f32(v + 1);
        variables_[i].min = read_f32(v + 5);
        variables_[i].max = read_f32(v + 9);
    }

    // -- Names --
    // 6 bytes each: u32 offset of the name, u16 unused.
    const auto read_names = [&](u32 index_off, u32 count,
                                std::vector<std::string>& out) {
        if (!ok_off(index_off, count * 6u)) return;
        for (u32 i = 0; i < count; i++) {
            u32 off = read_u32(d + index_off + i * 6);
            if (off >= file_size) continue;
            const u8* p = d + off;
            const u8* end = d + file_size;
            const u8* z = static_cast<const u8*>(
                std::memchr(p, 0, static_cast<size_t>(end - p)));
            if (!z) continue;
            out[i] = std::string(reinterpret_cast<const char*>(p),
                                 static_cast<size_t>(z - p));
        }
    };

    std::vector<std::string> cat_names(category_count);
    std::vector<std::string> var_names(variable_count);
    read_names(category_name_index_off, category_count, cat_names);
    read_names(variable_name_index_off, variable_count, var_names);
    (void)category_name_off;
    (void)variable_name_off;

    for (u16 i = 0; i < category_count; i++) categories_[i].name = cat_names[i];
    for (u16 i = 0; i < variable_count; i++) {
        variables_[i].name = var_names[i];
    }

    // -- Curves --
    // variable u16, number of points u8, parameter u16, then the points of 9 bytes: x f32, y
    // f32, type u8. A sound bank names a curve by where in the file it begins.
    if (ok_off(rpc_off, 5)) {
        u64 p = rpc_off;
        for (u16 i = 0; i < rpc_count && p + 5 <= file_size; i++) {
            RpcCurve rpc;
            rpc.code = static_cast<u32>(p);
            rpc.variable = read_u16(d + p);
            u8 point_count = d[p + 2];
            rpc.parameter = read_u16(d + p + 3);
            p += 5;
            if (p + static_cast<u32>(point_count) * 9 > file_size) break;
            rpc.points.reserve(point_count);
            for (u8 j = 0; j < point_count; j++) {
                RpcPoint pt;
                pt.x = read_f32(d + p);
                pt.y = read_f32(d + p + 4);
                p += 9;
                rpc.points.push_back(pt);
            }
            rpc_by_code_[rpc.code] = rpcs_.size();
            rpcs_.push_back(std::move(rpc));
        }
    }

    spdlog::debug("XGS parsed: {} categories, {} variables, {} RPCs",
                  categories_.size(), variables_.size(), rpcs_.size());
    return Result<void>();
}

const XgsParser::Variable* XgsParser::variable_by_name(
    const std::string& name) const {
    for (const auto& v : variables_) {
        if (v.name == name) return &v;
    }
    return nullptr;
}

u16 XgsParser::variable_index(const std::string& name) const {
    for (size_t i = 0; i < variables_.size(); ++i)
        if (variables_[i].name == name) return static_cast<u16>(i);
    return 0xFFFF;
}

const RpcCurve* XgsParser::rpc_by_code(u32 code) const {
    auto it = rpc_by_code_.find(code);
    return it != rpc_by_code_.end() ? &rpcs_[it->second] : nullptr;
}

f32 XgsParser::evaluate(const RpcCurve& curve, f32 x) {
    const auto& pts = curve.points;
    if (pts.empty()) return 0.0f;
    if (x <= pts.front().x) return pts.front().y;
    if (x >= pts.back().x) return pts.back().y;
    for (size_t i = 0; i + 1 < pts.size(); i++) {
        if (x >= pts[i].x && x <= pts[i + 1].x) {
            const f32 span = pts[i + 1].x - pts[i].x;
            const f32 t = span > 0.0f ? (x - pts[i].x) / span : 0.0f;
            // All shipped ones are straight lines.
            return pts[i].y + (pts[i + 1].y - pts[i].y) * t;
        }
    }
    return pts.back().y;
}

} // namespace osc::audio
