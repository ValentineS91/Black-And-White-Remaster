#pragma once

#include "CanonicalTerrainMaskV1.h"
#include "TerrainWeightTextureV1.h"

namespace bw_canonical_terrain_mask_v1 {
namespace generation = bw_primary_generation_v1;

using Corners = decltype(generation::Recipe::corners);
using ReadNative = bool (*)(std::uintptr_t, void*, unsigned) noexcept;

constexpr bool sameCorners(const Corners& a, const Corners& b) noexcept {
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].height != b[i].height || a[i].countryAndClear != b[i].countryAndClear)
      return false;
  return true;
}

// The caller already owns the pass-2 draw and its canonical table join. Read
// the exact table identity and only the height/country metadata, never pixels.
inline bool snapshotCorners(ReadNative read, std::size_t slot,
                            std::uintptr_t canonicalBlock, Corners& result) noexcept {
  constexpr std::uintptr_t blockTable = 0xE9C564u;
  constexpr unsigned cornerBytes = 8, blockIndexOffset = 0x908;
  static_assert(blockIndexOffset == generation::CornerSide * generation::CornerSide * cornerBytes);
  if (!read || slot >= SlotCount || !canonicalBlock || (canonicalBlock & 3u) ||
      canonicalBlock > UINT32_MAX - blockIndexOffset - sizeof(std::uint32_t)) return false;
  const auto index = Blocks[slot].index;
  std::uint32_t address = 0, observedIndex = 0, half = 0, accelerated = 0;
  std::array<std::uint8_t, blockIndexOffset> metadata = {};
  if (!read(blockTable + index * 4, &address, sizeof(address)) || address != canonicalBlock ||
      !read(0xEDD470u, &half, sizeof(half)) || half ||
      !read(0xEA9EB4u, &accelerated, sizeof(accelerated)) || accelerated ||
      !read(canonicalBlock, metadata.data(), static_cast<unsigned>(metadata.size())) ||
      !read(canonicalBlock + blockIndexOffset, &observedIndex, sizeof(observedIndex)) ||
      observedIndex != index) return false;

  Corners next = {};
  for (std::size_t i = 0; i < next.size(); ++i) {
    const auto* record = metadata.data() + i * cornerBytes;
    const auto flags = static_cast<std::uint16_t>(record[6] | (record[7] << 8));
    next[i] = generation::CornerInput::fromNative(record[4], flags);
    if (next[i].country() >= generation::CountryCount) return false;
  }
  result = next;
  return true;
}

// Reuse the proved scalar sampling kernel and packing order. This invocation
// consumes only the corner member of Recipe; its generation fields stay zero.
// A cache may publish the bytes only after the current inputs are rechecked.
inline bool bake(const Corners& corners, const generation::LandInputs& land,
                 std::uint8_t* destination, std::size_t bytes) noexcept {
  if (!destination || bytes != generation::WeightImageBytes || !land.landKey ||
      !generation::detail::validLandInputs(land)) return false;
  for (const auto& c : corners)
    if (c.country() >= generation::CountryCount ||
        (c.countryAndClear & ~(generation::CornerInput::CountryMask | generation::CornerInput::ClearTile)))
      return false;

  generation::Recipe sampling = {};
  sampling.corners = corners;
  for (std::size_t x = 0; x < generation::PageSide; ++x) {
    for (std::size_t z = 0; z < generation::PageSide; ++z) {
      const auto texel = generation::detail::sample(sampling, land, x, z);
      generation::storeWeightTexel(texel, destination +
        x * generation::WeightRowBytes + z * generation::WeightTexelBytes);
    }
  }
  return true;
}

} // namespace bw_canonical_terrain_mask_v1
