#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bw_shared_terrain_palette_v1 {

inline constexpr std::uint32_t Abi = 0x42570503u;
inline constexpr std::uint16_t RequestMagic = 0xB7CAu;
inline constexpr std::uint16_t DeviceMagic = 0xB7DAu;

// The original support and height field occupies the top-left 17×17 pixels.
// The lower 65×65 pixels hold the native palette. Both use X-major rows.
inline constexpr std::uint32_t SlopeSide = 17;
inline constexpr std::uint32_t PaletteSide = 65;
inline constexpr std::uint32_t Width = PaletteSide;
inline constexpr std::uint32_t Height = SlopeSide + PaletteSide;
inline constexpr std::uint32_t PixelBytes = 8;
inline constexpr std::uint32_t RowBytes = Width * PixelBytes;
inline constexpr std::uint32_t ImageBytes = Height * RowBytes;
inline constexpr std::size_t SlopeRowBytes = SlopeSide * PixelBytes;
static_assert(ImageBytes == 42640);

using SlopePage = std::array<std::uint8_t, SlopeSide * SlopeRowBytes>;
using PalettePixel = std::array<std::uint16_t, 4>;
using PalettePage = std::array<PalettePixel, PaletteSide * PaletteSide>;
using Image = std::array<std::uint8_t, ImageBytes>;

namespace detail {

inline std::uint16_t readWord(const std::uint8_t* bytes) noexcept {
  return static_cast<std::uint16_t>(bytes[0] | (std::uint16_t(bytes[1]) << 8u));
}

inline void writeWord(std::uint8_t* bytes, std::uint16_t value) noexcept {
  bytes[0] = static_cast<std::uint8_t>(value);
  bytes[1] = static_cast<std::uint8_t>(value >> 8u);
}

inline bool validSlopePixel(const std::uint8_t* bytes) noexcept {
  return readWord(bytes + 4) != 0 && readWord(bytes + 6) != 0;
}

constexpr bool validPalettePixel(const PalettePixel& pixel) noexcept {
  // RGB is the encoded native color multiplied by the valid sample fraction.
  return pixel[0] <= pixel[3] && pixel[1] <= pixel[3] && pixel[2] <= pixel[3];
}

} // namespace detail

inline bool validImage(const void* data, std::uint32_t size) noexcept {
  if (!data || size != ImageBytes) return false;
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  for (std::uint32_t row = 0; row < SlopeSide; ++row) {
    const auto* start = bytes + row * RowBytes;
    for (std::uint32_t column = 0; column < SlopeSide; ++column)
      if (!detail::validSlopePixel(start + column * PixelBytes)) return false;
    for (std::uint32_t offset = SlopeRowBytes; offset < RowBytes; ++offset)
      if (start[offset] != 0) return false;
  }
  for (std::uint32_t offset = SlopeSide * RowBytes; offset < size; offset += PixelBytes) {
    const auto* pixel = bytes + offset;
    if (!detail::validPalettePixel({detail::readWord(pixel), detail::readWord(pixel + 2),
                                   detail::readWord(pixel + 4), detail::readWord(pixel + 6)})) return false;
  }
  return true;
}

inline bool pack(const SlopePage& slope, const PalettePage& palette, Image& output) noexcept {
  for (std::size_t offset = 0; offset < slope.size(); offset += PixelBytes)
    if (!detail::validSlopePixel(slope.data() + offset)) return false;
  for (const auto& pixel : palette)
    if (!detail::validPalettePixel(pixel)) return false;

  output.fill(0);
  for (std::uint32_t row = 0; row < SlopeSide; ++row)
    std::memcpy(output.data() + row * RowBytes, slope.data() + row * SlopeRowBytes, SlopeRowBytes);
  auto* destination = output.data() + SlopeSide * RowBytes;
  for (const auto& pixel : palette) {
    for (const auto channel : pixel) {
      detail::writeWord(destination, channel);
      destination += sizeof(channel);
    }
  }
  return true;
}

} // namespace bw_shared_terrain_palette_v1
