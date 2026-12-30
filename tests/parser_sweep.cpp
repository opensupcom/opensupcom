// Runs every binary reader over real game files, and optionally over damaged
// copies of them.
//
//   osc_parser_sweep [options] <archive or folder>...
//     --installed       add what OSC_FA_PATH and OSC_FAF_PATH hold: the game's
//                       archives, maps, movies and sounds, and FAF's archives.
//                       Exit 77 when neither is there. FAF's downloads (its
//                       `user` folder) can be given by hand; some of those
//                       files really are damaged.
//     --types a,b,c     only these file types (default: all)
//     --hash            also digest what each reader returned, to compare two
//                       builds of the readers over the same files
//     --mutate N        parse N damaged copies of a few files of each type
//                       instead of the files themselves
//     --seed S          seed for --mutate (default 1)
//     --seconds T       stop each type's damage loop after T seconds
//     --list            name every rejected file
//
// Exit 1 when a reader calls a real file malformed, or when a damaged copy
// throws or asks for far more memory than its size can justify. A file whose
// own header says it is another format (SCM version 3, an alpha-only DDS) is
// counted as rejected but is no failure. A memory error is the sanitizer
// build's job to report.

#include "alloc_probe.hpp"

#include "audio/xgs_parser.hpp"
#include "audio/xsb_parser.hpp"
#include "audio/xwb_parser.hpp"
#include "core/picture_file.hpp"
#include "map/scmap_parser.hpp"
#include "renderer/dds_parser.hpp"
#include "sim/sca_parser.hpp"
#include "sim/scm_parser.hpp"
#include "vfs/directory_mount.hpp"
#include "vfs/zip_mount.hpp"
#include "video/video_decoder.hpp"

#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace osc;

namespace {

int process_id() {
#ifdef _WIN32
    return ::_getpid();
#else
    return static_cast<int>(::getpid());
#endif
}

struct Digest {
    u64 value = 0xcbf29ce484222325ull;
    bool enabled = false;
    void word(u64 w) { value = (value ^ w) * 0x100000001b3ull; value ^= value >> 29; }
    void bytes(const void* data, size_t size) {
        if (!enabled) return;
        const auto* p = static_cast<const char*>(data);
        word(size);
        for (; size >= 8; p += 8, size -= 8) {
            u64 w;
            std::memcpy(&w, p, 8);
            word(w);
        }
        u64 tail = 0;
        std::memcpy(&tail, p, size);
        word(tail);
    }
    void text(const std::string& s) { bytes(s.data(), s.size()); }
    template <typename T> void pod(const T& v) { bytes(&v, sizeof(v)); }
    template <typename T> void array(const std::vector<T>& v) {
        bytes(v.data(), v.size() * sizeof(T));
    }
};

using Bytes = std::vector<char>;
/// Reads one file and feeds what the reader returned into the digest.
using Reader = std::function<bool(const Bytes&, Digest&)>;

/// The sound readers take a path, not bytes. For a file that is already on disk
/// `g_real_path` names it and its bytes are not loaded (the banks are 1.4 GB).
fs::path g_real_path;
/// The file being read, for the line a reader logs when it refuses it.
std::string g_name = "(damaged copy)";

bool takes_path(const std::string& type) {
    return type == "xwb" || type == "xsb" || type == "xgs";
}

fs::path scratch_file(const Bytes& data) {
    if (!g_real_path.empty()) return g_real_path;
    static const fs::path path = fs::temp_directory_path() /
        ("osc-parser-sweep-" + std::to_string(process_id()) + ".bin");
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return path;
}

bool read_dds(const Bytes& data, Digest& d) {
    const auto tex = renderer::parse_dds(data, g_name);
    if (!tex) return false;
    d.pod(tex->format); d.pod(tex->width); d.pod(tex->height);
    d.pod(tex->mip_count); d.pod(tex->is_cubemap);
    for (const auto* levels : {&tex->mips, &tex->faces})
        for (const auto& level : *levels) {
            d.pod(level.width); d.pod(level.height);
            d.bytes(level.data, level.size);
        }
    return true;
}

bool read_picture(const Bytes& data, Digest& d) {
    const auto picture = decode_picture(data, g_name);
    if (!picture) return false;
    d.pod(picture->width); d.pod(picture->height);
    d.array(picture->rgba);
    return true;
}

bool read_sca(const Bytes& data, Digest& d) {
    const auto anim = sim::parse_sca(data, g_name);
    if (!anim) return false;
    d.pod(anim->num_frames); d.pod(anim->num_bones); d.pod(anim->duration);
    for (const auto& name : anim->bone_names) d.text(name);
    d.array(anim->parent_indices);
    for (const auto& frame : anim->frames) {
        d.pod(frame.time);
        d.array(frame.bones);
    }
    return true;
}

/// The game reads the names of bones one after the other. Each bone also says where its own
/// name begins (byte 92 of its record), so the file can check us.
bool scm_names_match(const Bytes& data, const sim::BoneData& bones) {
    const auto at = [&](size_t offset) {
        u32 value = 0;
        if (offset + 4 <= data.size()) std::memcpy(&value, data.data() + offset, 4);
        return size_t{value};
    };
    for (size_t i = 0; i < bones.bones.size(); i++) {
        const size_t begin = at(at(8) + 108 * i + 92);
        if (begin >= data.size()) return false;
        const auto* text = data.data() + begin;
        const std::string own(text, strnlen(text, data.size() - begin));
        if (bones.bones[i].name == own) continue;
        spdlog::warn("SCM '{}' rejected: bone {} was read as '{}', its record "
                     "says '{}'", g_name, i, bones.bones[i].name, own);
        return false;
    }
    return true;
}

bool read_scm(const Bytes& data, Digest& d) {
    const auto bones = sim::parse_scm_bones(data, g_name);
    if (bones && !scm_names_match(data, *bones)) return false;
    const auto mesh = sim::parse_scm_mesh(data, g_name);
    if (bones)
        for (const auto& bone : bones->bones) {
            d.text(bone.name);
            d.pod(bone.parent_index);
            d.pod(bone.world_position); d.pod(bone.world_rotation);
            d.pod(bone.inverse_bind_pose);
        }
    if (mesh) {
        d.array(mesh->vertices);
        d.array(mesh->indices);
    }
    return bones && mesh;
}

bool read_scmap(const Bytes& data, Digest& d) {
    const auto map = map::parse_scmap(std::vector<u8>(data.begin(), data.end()));
    if (!map) return false;
    const auto& m = map.value();
    d.pod(m.map_width); d.pod(m.map_height); d.array(m.heightmap);
    for (const auto& p : m.props) { d.text(p.blueprint_path); d.pod(p.px); d.pod(p.pz); }
    for (const auto& c : m.decals) { d.text(c.texture1_path); d.text(c.texture2_path); d.pod(c.position_x); }
    for (const auto& g : m.decal_groups) { d.text(g.name); d.array(g.decal_ids); }
    for (const auto& s : m.strata) { d.text(s.albedo_path); d.text(s.normal_path); }
    d.array(m.blend_dds_0); d.array(m.blend_dds_1); d.array(m.preview_dds);
    d.array(m.terrain_types); d.array(m.water_foam); d.pod(m.trailing_bytes);
    // The walk is only complete when it ends on the file's last byte.
    return m.trailing_bytes == 0;
}

bool read_sfd(const Bytes& data, Digest& d) {
    video::VideoDecoder decoder;
    if (!decoder.open_file(reinterpret_cast<const u8*>(data.data()), data.size()))
        return false;
    d.pod(decoder.width()); d.pod(decoder.height());
    d.bytes(decoder.rgba_data(), size_t{4} * decoder.width() * decoder.height());
    for (int i = 0; i < 5; i++) decoder.decode_next_frame();
    d.bytes(decoder.rgba_data(), size_t{4} * decoder.width() * decoder.height());
    return true;
}

bool read_xwb_path(const fs::path& path, Digest& d) {
    audio::XwbParser bank;
    if (!bank.parse(path)) return false;
    d.text(bank.bank_name());
    for (u32 i = 0; i < bank.entry_count(); i++) {
        const auto& e = bank.entry(i);
        d.pod(e.format_tag); d.pod(e.channels); d.pod(e.sample_rate);
        d.pod(e.data_offset); d.pod(e.data_length);
    }
    if (bank.entry_count() == 0) return true;
    for (const u32 i : {0u, bank.entry_count() / 2, bank.entry_count() - 1})
        d.array(bank.read_wave_data(i));
    return true;
}

bool read_xsb_path(const fs::path& path, Digest& d) {
    audio::XsbParser bank;
    if (!bank.parse(path)) return false;
    d.pod(bank.cue_count());
    for (u32 i = 0; i < bank.wavebank_count(); i++) d.text(bank.wavebank_name(i));
    if (!d.enabled) return true;
    // The cue table has no iterator; every name in it is a string in the file.
    std::ifstream in(path, std::ios::binary);
    std::string name;
    while (std::getline(in, name, '\0'))
        if (const auto* cue = bank.find_cue(name)) {
            d.text(name);
            for (const auto& track : cue->tracks)
                for (const auto& wave : track.waves) { d.pod(wave.wave_bank); d.pod(wave.entry); }
            d.pod(cue->category_index); d.array(cue->rpc_codes);
        }
    return true;
}

bool read_xgs_path(const fs::path& path, Digest& d) {
    audio::XgsParser settings;
    if (!settings.parse(path)) return false;
    for (u16 i = 0; const auto* category = settings.category(i); i++)
        d.text(category->name);
    return true;
}

template <bool (*F)(const fs::path&, Digest&)>
bool via_file(const Bytes& data, Digest& d) { return F(scratch_file(data), d); }

const std::map<std::string, Reader>& readers() {
    static const std::map<std::string, Reader> all = {
        {"dds", read_dds}, {"png", read_picture}, {"tga", read_picture},
        {"jpg", read_picture}, {"bmp", read_picture},
        {"sca", read_sca}, {"scm", read_scm},
        {"scmap", read_scmap}, {"sfd", read_sfd},
        {"xwb", via_file<read_xwb_path>}, {"xsb", via_file<read_xsb_path>},
        {"xgs", via_file<read_xgs_path>},
        {"any", [](const Bytes& data, Digest& d) {   // the archive reader itself
            d.array(data);
            return true;
        }},
    };
    return all;
}

/// One to four edits of the kinds that break length arithmetic.
void damage(Bytes& data, std::mt19937_64& rng) {
    if (data.empty()) return;
    const auto pick = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    // Lengths live near the front, so half the edits go there.
    const auto where = [&] {
        return pick(rng() % 2 ? data.size() : std::min<size_t>(data.size(), 160));
    };
    for (size_t edits = 1 + pick(4); edits > 0; edits--) {
        switch (pick(5)) {
        case 0: data[where()] ^= static_cast<char>(1u << pick(8)); break;
        case 1: data[where()] = static_cast<char>(rng()); break;
        case 2: case 3: {
            static constexpr u32 kEdge[] = {
                0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFFFFF0, 0x40000000,
                0x10000, 0xFFFF, 0x20000000, 0x15555556};
            const u32 size = static_cast<u32>(data.size());
            const u32 near[] = {size, size - 1, size + 1, size - 4, size / 2};
            const u32 v = rng() % 2 ? kEdge[pick(std::size(kEdge))]
                                    : near[pick(std::size(near))];
            const size_t at = where() & ~size_t{3};
            if (at + 4 <= data.size()) std::memcpy(data.data() + at, &v, 4);
            break;
        }
        case 4: data.resize(pick(data.size()) + 1); break;
        }
    }
}

/// The archives and folders of the installed games.
void add_installed(std::vector<fs::path>& sources) {
    const auto add = [&](const char* root_name, std::initializer_list<const char*> folders) {
        const char* root = std::getenv(root_name);
        std::error_code ec;
        if (!root || !fs::is_directory(fs::path(root) / "gamedata", ec)) return;
        for (const auto& entry : fs::directory_iterator(fs::path(root) / "gamedata")) {
            const auto ext = entry.path().extension();
            if (ext == ".scd" || ext == ".nx2") sources.push_back(entry.path());
        }
        for (const char* folder : folders)
            if (fs::is_directory(fs::path(root) / folder, ec))
                sources.push_back(fs::path(root) / folder);
    };
    add("OSC_FA_PATH", {"maps", "movies", "sounds"});
    add("OSC_FAF_PATH", {});
}

struct Tally {
    size_t files = 0, rejected = 0, bytes = 0, threw = 0, oversized = 0;
    Digest digest;
};

} // namespace

int main(int argc, char** argv) {
    std::set<std::string> types;
    std::vector<fs::path> sources;
    size_t mutations = 0;
    u64 seed = 1;
    double seconds = 1e9;
    bool hash = false, list = false, installed = false;
    for (int i = 1; i < argc; i++) {
        const std::string arg = argv[i];
        const auto value = [&] { return std::string(i + 1 < argc ? argv[++i] : ""); };
        if (arg == "--types") {
            std::string all = value(), one;
            for (const char c : all + ",") {
                if (c != ',') { one += c; continue; }
                if (!readers().contains(one)) {
                    std::fprintf(stderr, "unknown type '%s'\n", one.c_str());
                    return 2;
                }
                types.insert(one);
                one.clear();
            }
        } else if (arg == "--mutate") mutations = std::stoul(value());
        else if (arg == "--seed") seed = std::stoull(value());
        else if (arg == "--seconds") seconds = std::stod(value());
        else if (arg == "--hash") hash = true;
        else if (arg == "--list") list = true;
        else if (arg == "--installed") installed = true;
        else sources.emplace_back(arg);
    }
    if (types.empty()) for (const auto& [type, reader] : readers()) types.insert(type);
    if (installed) {
        const size_t given = sources.size();
        add_installed(sources);
        if (sources.size() == given) {
            std::printf("SKIP: no game at OSC_FA_PATH or OSC_FAF_PATH\n");
            return 77;
        }
    }
    // Every reader and mount names the file it refuses in one warning.
    size_t malformed = 0;
    auto log = std::make_shared<spdlog::logger>("sweep",
        std::make_shared<spdlog::sinks::callback_sink_st>(
            [&](const spdlog::details::log_msg& message) {
                const std::string text(message.payload.data(), message.payload.size());
                const auto says = [&](const char* s) { return text.find(s) != std::string::npos; };
                const bool refused = says("rejected: ") || says("refused: ") ||
                                     says("damaged") || says("outside the file");
                if (!refused || says("unsupported")) return;
                malformed++;
                if (!mutations) std::printf("%s\n", text.c_str());
            }));
    log->set_level(spdlog::level::warn);
    spdlog::set_default_logger(log);

    std::map<std::string, Tally> tallies;
    std::map<std::string, std::vector<Bytes>> samples;
    for (const auto& type : types) tallies[type].digest.enabled = hash;

    for (const auto& source : sources) {
        std::error_code ec;
        const bool folder = fs::is_directory(source, ec);
        std::unique_ptr<vfs::MountPoint> mount;
        if (folder) mount = std::make_unique<vfs::DirectoryMount>(source);
        else mount = std::make_unique<vfs::ZipMount>(source);
        for (const auto& type : types) {
            auto& tally = tallies[type];
            const auto names = mount->find_files("/", type == "any" ? "*" : "*." + type);
            // A few files per source, spread over the listing.
            const size_t stride = mutations ? std::max<size_t>(1, names.size() / 3) : 1;
            for (size_t n = 0; n < names.size(); n += stride) {
                const bool on_disk = folder && takes_path(type) && !mutations;
                g_real_path = on_disk ? source / names[n].substr(1) : fs::path();
                const auto data = on_disk ? std::optional<Bytes>(Bytes())
                                          : mount->read_file(names[n]);
                if (mutations) {
                    if (!data) continue;
                    Bytes sample = *data;
                    // Only the front of a movie is read here, and copying a
                    // large file would use up the time.
                    if (type == "sfd")
                        sample.resize(std::min<size_t>(sample.size(), 192u << 10));
                    // Most maps are over 4 MB.
                    if (sample.size() <= (type == "scmap" ? 16u << 20 : 4u << 20)) samples[type].push_back(std::move(sample));
                    continue;
                }
                g_name = source.filename().string() + names[n];
                tally.files++;
                if (data) tally.bytes += data->size();
                if (type == "any") tally.digest.text(names[n]);
                if (!data || !readers().at(type)(*data, tally.digest)) {
                    tally.rejected++;
                    if (list) std::printf("rejected %s: %s%s\n", type.c_str(),
                                          source.filename().c_str(), names[n].c_str());
                }
            }
        }
    }

    bool failed = false;
    if (mutations) {
        for (const auto& [type, files] : samples) {
            if (files.empty()) continue;
            auto& tally = tallies[type];
            std::mt19937_64 rng(seed);
            const auto start = std::chrono::steady_clock::now();
            for (size_t n = 0; n < mutations; n++) {
                const std::chrono::duration<double> spent =
                    std::chrono::steady_clock::now() - start;
                if (spent.count() > seconds) break;
                Bytes data = files[n % files.size()];
                damage(data, rng);
                tally.files++;
                osc::test::AllocProbe probe;
                try {
                    if (!readers().at(type)(data, tally.digest)) tally.rejected++;
                } catch (const std::exception& e) {
                    if (tally.threw++ < 5)
                        std::printf("%s copy %zu: threw %s\n", type.c_str(), n, e.what());
                }
                // No reader here grows its input by more than a small factor;
                // the movie reader's frame size is its own and is excluded. A JPEG
                // says 64 pixels in a bit, so what holds it is the picture limit.
                const size_t fair = type == "jpg" ? size_t{MAX_PICTURE_SIDE} * MAX_PICTURE_SIDE * 4
                                                  : (size_t{4} << 20) + data.size() * 16;
                if (type != "sfd" && probe.largest() > fair) {
                    if (tally.oversized++ < 5)
                        std::printf("%s copy %zu: asked for %zu bytes for a %zu-byte file\n",
                                    type.c_str(), n, probe.largest(), data.size());
                }
            }
            failed |= tally.threw > 0 || tally.oversized > 0;
        }
    }

    std::printf("%-6s %8s %9s %13s %s\n", "type", "files", "rejected", "bytes",
                mutations ? "threw / oversized" : "digest");
    for (const auto& [type, tally] : tallies) {
        std::printf("%-6s %8zu %9zu %13zu ", type.c_str(), tally.files,
                    tally.rejected, tally.bytes);
        if (mutations) std::printf("%zu / %zu\n", tally.threw, tally.oversized);
        else if (hash) std::printf("%016llx\n",
                                   static_cast<unsigned long long>(tally.digest.value));
        else std::printf("-\n");
    }
    if (!mutations) {
        std::printf("%zu file(s) called malformed\n", malformed);
        // Every map the game ships is read to its last byte.
        failed = malformed > 0 ||
                 (installed && tallies.contains("scmap") && tallies["scmap"].rejected > 0);
    }
    return failed ? 1 : 0;
}
