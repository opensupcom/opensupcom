#pragma once
/// A picture of the screen, for tests: as a PNG, for people, and as a coarse grid of 16x16
/// brightnesses, for comparing. Not by a checksum, because every driver rounds in its own way.
/// The grid sees that the screen is black or that something large is missing, and nothing
/// finer.
#include <cstdint>
#include <string>
#include <vector>

#include "core/types.hpp"

namespace osc::renderer {

/// Cells of the grid, each way.
inline constexpr int kSignatureGrid = 16;

/// RGBA8, the top row first. False, and no file, if it did not work.
bool write_png(const std::string& path, const std::vector<u8>& rgba,
               u32 width, u32 height);

/// The grid as hex digits, a byte for each cell. By parts of the picture, so its size does not
/// matter.
std::string frame_signature(const std::vector<u8>& rgba, u32 width, u32 height);

/// Read a picture of our own from the disk into tightly packed RGBA8, top row first
/// (core/picture_file.hpp). Returns false and leaves `rgba` untouched on any failure, with one
/// line in the log that says why.
bool read_png(const std::string& path, std::vector<u8>& rgba,
              u32& width, u32& height);

/// Which part of the picture is quite black, 0..1. That alone tells when nothing was drawn.
double black_fraction(const std::vector<u8>& rgba);

} // namespace osc::renderer
