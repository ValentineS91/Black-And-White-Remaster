#pragma once

#include "CanonicalMaskV1.h"
#include "SharedSlopeFieldV1.h"
#include "CanonicalLandInputsV1.h"
#include "SharedTerrainPaletteLayoutV1.h"

#include <cstring>

namespace bw_native_shared_slope_field_v1 {

namespace mask = bw_canonical_terrain_mask_v1;
namespace field = bw_shared_slope_field_v1;

namespace palette = bw_native_terrain_palette_v1;
namespace layout = bw_shared_terrain_palette_v1;

inline constexpr std::size_t TexelBytes = layout::PixelBytes;
inline constexpr std::size_t PageBytes = layout::ImageBytes;
static_assert(layout::SlopeSide == mask::generation::CornerSide && layout::PaletteSide == palette::Side);
using EncodedPage = layout::Image;

namespace detail {

// This bounded Land1 slice has nine drawable pages and fourteen actual halo
// blocks. The pinned Land1 layout has no block at (12,13) or (13,13).
inline constexpr std::array<mask::Block, 14> Halo = {{
  {16, 10, 13}, {17, 10, 14}, {18, 10, 15}, {19, 10, 16}, {20, 10, 17},
  {25, 11, 13}, {29, 11, 17}, {38, 12, 17}, {47, 13, 17},
  {53, 14, 13}, {54, 14, 14}, {55, 14, 15}, {56, 14, 16}, {57, 14, 17},
}};
static_assert(mask::SlotCount == 9, "Use the reviewed nine-page Land1 scope");
inline constexpr std::size_t BlockTotal = mask::SlotCount + Halo.size();

constexpr const mask::Block& block(std::size_t slot) noexcept {
  return slot < mask::SlotCount ? mask::Blocks[slot] : Halo[slot - mask::SlotCount];
}

struct BlockRecord {
  std::uint32_t address;
  mask::Corners corners;
};
using Snapshot = std::array<BlockRecord, BlockTotal>;
inline constexpr std::uint32_t Land1BlockCount = 101;
using BlockTable = std::array<std::uint32_t, Land1BlockCount>;

template<class T>
inline bool readAt(mask::ReadNative read, std::uintptr_t address, T& value) noexcept {
  return read(address, &value, static_cast<unsigned>(sizeof(value)));
}

inline bool scalarLand1(mask::ReadNative read) noexcept {
  std::uint32_t count = 0, metadataOnly = 0, half = 0, accelerated = 0;
  return read && readAt(read, 0xE9CD70u, count) && count == Land1BlockCount &&
    readAt(read, 0xE9CD90u, metadataOnly) && !metadataOnly &&
    readAt(read, 0xEDD470u, half) && !half && readAt(read, 0xEA9EB4u, accelerated) && !accelerated;
}

template<class T, std::size_t N>
inline T unpack(const std::array<std::uint8_t, N>& bytes, std::size_t offset) noexcept {
  T value;
  std::memcpy(&value, bytes.data() + offset, sizeof(value));
  return value;
}

inline bool captureRecord(mask::ReadNative read, const mask::Block& expected,
                          std::uint32_t address, BlockRecord& record) noexcept {
  // The current-a7 canonical record contains 17*17 eight-byte corners, then
  // index, X/Z origins and X/Z grid identity. Corner height is byte 4 and country/clear is word 6.
  constexpr unsigned indexOffset = 0x908, recordBytes = 0x91c;
  static_assert(indexOffset == mask::generation::CornerSide * mask::generation::CornerSide * 8);
  if (!address || (address & 3u) || address == 0xE9B6E0u || address > UINT32_MAX - recordBytes)
    return false;
  std::array<std::uint8_t, recordBytes> bytes;
  if (!readAt(read, address, bytes) ||
      unpack<std::uint32_t>(bytes, 0x908) != expected.index ||
      unpack<float>(bytes, 0x90c) != static_cast<float>(expected.gridX * 160) ||
      unpack<float>(bytes, 0x910) != static_cast<float>(expected.gridZ * 160) ||
      unpack<std::int32_t>(bytes, 0x914) != expected.gridX ||
      unpack<std::int32_t>(bytes, 0x918) != expected.gridZ)
    return false;
  record.address = address;
  for (std::size_t i = 0; i < record.corners.size(); ++i) {
    const auto flags = unpack<std::uint16_t>(bytes, i * 8 + 6);
    record.corners[i] = mask::generation::CornerInput::fromNative(bytes[i * 8 + 4], flags);
  }
  return true;
}

inline bool capture(mask::ReadNative read, Snapshot& snapshot) noexcept {
  constexpr std::uintptr_t tableAddress = 0xE9C564u;
  BlockTable before, after;
  if (!scalarLand1(read) || !readAt(read, tableAddress, before)) return false;
  for (std::size_t i = 0; i < snapshot.size(); ++i) {
    const auto& expected = block(i);
    if (!captureRecord(read, expected, before[expected.index], snapshot[i])) return false;
  }
  if (!readAt(read, tableAddress, after) || !scalarLand1(read)) return false;
  for (std::size_t i = 0; i < snapshot.size(); ++i)
    if (snapshot[i].address != after[block(i).index]) return false;
  return true;
}

inline bool same(const Snapshot& a, const Snapshot& b) noexcept {
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].address != b[i].address || !mask::sameCorners(a[i].corners, b[i].corners))
      return false;
  return true;
}

inline void writeChannel(std::uint8_t* bytes, std::uint16_t sample) noexcept {
  bytes[0] = static_cast<std::uint8_t>(sample);
  bytes[1] = static_cast<std::uint8_t>(sample >> 8u);
}

inline void encodeChannel(std::uint8_t* bytes, float value) noexcept {
  const auto sample = static_cast<std::uint16_t>(std::clamp(value, 0.f, 1.f) * 65535.f + .5f);
  writeChannel(bytes, sample);
}

inline constexpr double GradientLimit = 18.0;
static_assert(255.0 * field::detail::NativeHeightScale / field::detail::NativeCellWidth < GradientLimit);

inline std::uint16_t encodeGradient(float value) noexcept {
  if (!std::isfinite(value) || std::abs(value) > GradientLimit)
    return 0;

  // Code 32768 is exactly flat. The symmetric range leaves zero invalid.
  const auto magnitude = static_cast<int>(std::floor(std::abs(static_cast<double>(value)) *
    32767.0 / GradientLimit + .5));
  return static_cast<std::uint16_t>(32768 + (value < 0.f ? -magnitude : magnitude));
}

inline bool encode(const field::Page& page, layout::SlopePage& output) noexcept {
  layout::SlopePage encoded;
  for (std::size_t i = 0; i < page.size(); ++i) {
    const auto& corner = page[i];
    const auto gradientX = encodeGradient(corner.gradientX);
    const auto gradientZ = encodeGradient(corner.gradientZ);
    if (!gradientX || !gradientZ) return false;
    auto* texel = encoded.data() + i * TexelBytes;
    encodeChannel(texel, corner.support);
    encodeChannel(texel + 2, corner.eastFraction);
    writeChannel(texel + 4, gradientX);
    writeChannel(texel + 6, gradientZ);
  }
  output = encoded;
  return true;
}

} // namespace detail

// Called only by the existing native draw owner. A steady lookup rereads the
// bounded native corner family but does not bake. A new publication brackets the
// whole bake with exact snapshots and advances a process-local epoch.
class FieldCache {
public:
  bool refresh(mask::ReadNative read, const mask::CanonicalLandInputs& canonicalLand,
               std::uint64_t landRevision, std::uint64_t& epoch) noexcept {
    epoch = 0;
    detail::Snapshot before;
    const auto* land = canonicalLand.current(landRevision);
    const auto* materials = canonicalLand.currentPalette(landRevision);
    if (!land || !materials || !detail::capture(read, before)) return refuse();
    if (m_epoch && landRevision == m_landRevision && detail::same(before, m_snapshot)) {
      epoch = m_epoch;
      return true;
    }
    if (m_serial == UINT64_MAX) return refuse();

    std::array<field::BlockInput, detail::BlockTotal> inputs;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
      const auto& block = detail::block(i);
      inputs[i] = {block.gridX, block.gridZ, &before[i].corners};
    }
    std::array<field::Page, detail::BlockTotal> pages;
    if (!field::build(inputs, pages)) return refuse();
    // A palette refusal leaves the verified slope field usable. Zero
    // availability keeps the original albedo for every sample.
    if (!palette::build(inputs, *land, *materials, m_paletteScratch))
      for (auto& page : m_paletteScratch) page.fill({});
    detail::Snapshot after;
    if (!detail::capture(read, after) || !detail::same(before, after)) return refuse();

    for (std::size_t i = 0; i < m_pages.size(); ++i) {
      layout::SlopePage slope;
      if (!detail::encode(pages[i], slope) || !layout::pack(slope, m_paletteScratch[i], m_pages[i]))
        return refuse();
    }
    m_snapshot = before;
    m_landRevision = landRevision;
    epoch = m_epoch = ++m_serial;
    return true;
  }

  const EncodedPage* page(unsigned slot, std::uint64_t epoch) const noexcept {
    return slot < m_pages.size() && epoch && epoch == m_epoch ? &m_pages[slot] : nullptr;
  }

  bool matchesDraw(unsigned slot, std::uintptr_t heldCanonicalBlock, const mask::Corners& corners,
                   std::uint64_t epoch) const noexcept {
    return page(slot, epoch) && m_snapshot[slot].address == heldCanonicalBlock &&
      mask::sameCorners(m_snapshot[slot].corners, corners);
  }

private:
  bool refuse() noexcept {
    m_epoch = 0;
    return false;
  }

  std::uint64_t m_serial = 0, m_epoch = 0, m_landRevision = 0;
  detail::Snapshot m_snapshot = {};
  std::array<EncodedPage, mask::SlotCount> m_pages = {};
  // The cache is static. Keep the nine-page bake scratch off the draw stack.
  palette::PalettePages<mask::SlotCount> m_paletteScratch = {};
};

} // namespace bw_native_shared_slope_field_v1
