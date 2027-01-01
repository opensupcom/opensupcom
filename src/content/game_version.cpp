#include "content/game_version.hpp"

#include "core/byte_reader.hpp"
#include "vfs/zip_mount.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include <spdlog/spdlog.h>

namespace osc::content {
namespace {

/// A 32-bit Windows program, as far as an address leads to its bytes.
class Program {
public:
    explicit Program(std::string bytes) : bytes_(std::move(bytes)) {
        ByteReader in(bytes_.data(), bytes_.size());
        in.seek(0x3c);
        const u32 header = in.read_u32();
        in.seek(u64{header} + 6);
        const u16 sections = in.read_u16();
        in.seek(u64{header} + 20);
        const u16 optional = in.read_u16();
        in.seek(u64{header} + 24 + 28);
        base_ = in.read_u32();
        for (u16 i = 0; i < sections && in.ok(); i++) {
            in.seek(u64{header} + 24 + optional + u64{40} * i + 12);
            Section s;
            s.address = in.read_u32();
            s.size = in.read_u32();
            s.offset = in.read_u32();
            if (in.ok()) sections_.push_back(s);
        }
    }

    std::optional<u32> address_of(size_t offset) const {
        for (const auto& s : sections_)
            if (offset >= s.offset && offset - s.offset < s.size)
                return static_cast<u32>(base_ + s.address + (offset - s.offset));
        return std::nullopt;
    }
    std::optional<double> number_at(u32 address) const {
        for (const auto& s : sections_) {
            const u32 from = address - base_ - s.address;
            if (from >= s.size) continue;
            ByteReader in(bytes_.data(), bytes_.size());
            in.seek(u64{s.offset} + from);
            const u64 low = in.read_u32(), high = in.read_u32();
            if (in.ok()) return std::bit_cast<double>(low | high << 32);
        }
        return std::nullopt;
    }
    const std::string& bytes() const { return bytes_; }

private:
    struct Section { u32 address = 0, size = 0, offset = 0; };
    std::string bytes_;
    u32 base_ = 0;
    std::vector<Section> sections_;
};

std::string little_endian(u32 v) {
    return {char(v & 255), char(v >> 8 & 255), char(v >> 16 & 255), char(v >> 24)};
}

/// The text between the quotes after `local <name> =`.
std::string quoted(std::string_view text, std::string_view name) {
    const std::string start = "\nlocal " + std::string(name) + " = ";
    const auto at = text.find(start);
    if (at == std::string_view::npos || at + start.size() >= text.size()) return {};
    text.remove_prefix(at + start.size());
    const char quote = text.front();
    if (quote != '"' && quote != '\'') return {};
    const auto end = text.find(quote, 1);
    // A version, not a paragraph.
    return end == std::string_view::npos || end > 60 ? std::string{}
                                                     : std::string(text.substr(1, end - 1));
}

} // namespace

std::string program_version(const std::filesystem::path& program) {
    std::ifstream in(program, std::ios::binary);
    const Program exe(std::string(std::istreambuf_iterator<char>(in), {}));
    const auto& code = exe.bytes();
    using namespace std::string_literals;
    const auto format = code.find("%1.1f.%i\0"s);
    const auto address = format == std::string::npos ? std::nullopt : exe.address_of(format);
    if (!address) return {};
    // sprintf(out, "%1.1f.%i", <double>, <int>), its arguments from last to first:
    //   load the double; push the int; make room for the double and store it;
    //   push the format.
    const auto call = code.find("\x83\xec\x08\xdd\x1c\x24\x68"s + little_endian(*address));
    if (call == std::string::npos || call < 11) return {};
    ByteReader args(code.data(), code.size());
    args.seek(call - 11);
    const bool wide = args.read_text(2) == "\xdd\x05"; // the int takes four bytes, or one
    if (!wide) {
        args.seek(call - 8);
        if (args.read_text(2) != "\xdd\x05") return {};
    }
    const auto major = exe.number_at(args.read_u32());
    const u8 push = args.read_u8();
    if (!major || *major < 0 || *major > 99 || push != (wide ? 0x68 : 0x6a)) return {};
    return fmt::format("{:.1f}.{}", *major, wide ? args.read_u32() : args.read_u8());
}

std::string faf_version(std::string_view text) {
    const auto version = quoted(text, "Version");
    if (version.empty()) return {};
    const auto type = quoted(text, "GameType"), commit = quoted(text, "Commit");
    return fmt::format("{} ({}, {})", version, type.empty() ? "no type" : type,
                       commit.empty() ? "no commit" : commit.substr(0, 8));
}

GameVersions log_game_versions(const std::filesystem::path& fa_root,
                       const std::filesystem::path& faf_root) {
    std::error_code ec;
    const auto program = fa_root / "bin" / "SupremeCommander.exe";
    const auto size = std::filesystem::file_size(program, ec);
    const auto version = ec ? std::string{} : program_version(program);
    spdlog::info("Game:      Forged Alliance {} ({})", version.empty() ? "of an unknown version" : version,
                 ec ? "without bin/SupremeCommander.exe" : fmt::format("a program of {} bytes", size));

    // One archive for each kind of FAF the client has fetched: lua.nx2, lua.nx5, ...
    if (faf_root.empty()) return {version, {}};
    std::vector<std::filesystem::path> archives;
    std::filesystem::directory_iterator it(faf_root / "gamedata", ec);
    if (ec) return {version, {}};
    for (const auto& entry : it)
        if (entry.path().stem() == "lua" && entry.path().extension() != ".scd")
            archives.push_back(entry.path());
    std::sort(archives.begin(), archives.end());
    std::string all;
    for (const auto& archive : archives) {
        const auto text = vfs::ZipMount(archive).read_file("lua/version.lua");
        const auto version = text ? faf_version({text->data(), text->size()}) : std::string{};
        if (version.empty()) continue; // lua.nmd has other files
        if (!all.empty()) all += ", ";
        all += version + " in " + archive.filename().string();
    }
    spdlog::info("FAF files: {}", all.empty() ? "of an unknown version" : all);
    return {version, all.substr(0, all.find(' '))};
}

} // namespace osc::content
