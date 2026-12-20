#pragma once

#include <algorithm>

#if __has_include("Land1ScalarWeightsV1.h")
#include "Land1ScalarWeightsV1.h"
#else
#include "../Land1ScalarWeightsV1.h"
#endif

namespace bw_canonical_inland_terrain_topology_v1 {

namespace generation = bw_primary_generation_v1;

using Index = std::uint16_t;
inline constexpr std::size_t CornerCount = generation::CornerSide * generation::CornerSide;
using CornerFlags = std::array<std::uint16_t, CornerCount>;
inline constexpr std::size_t MaxIndices = generation::CellSide * generation::CellSide * 6;
inline constexpr std::uint16_t AlternateDiagonal = 0x0080u;
inline constexpr std::uint16_t ClearedCell = 0x0200u;
inline constexpr std::uint16_t TopologyFlags = AlternateDiagonal | ClearedCell;

struct Topology {
  std::array<Index, MaxIndices> indices = {};
  std::size_t indexCount = 0;
};

// Scalar emitters 875c60 and 876910 agree on the unstitched LOD-0 interior.
// Flags are the original little-endian words at byte 6 of each x-major corner.
// Source mode is block+0x934. Reversed winding corresponds to nonzero 0xFA92DC.
// The caller owns the inland, LOD and stitch admission and supplies world positions.
constexpr Topology build(const CornerFlags& flags, std::uint32_t sourceMode,
                         bool reverseWinding) noexcept {
  constexpr auto stride = generation::CornerSide;
  Topology result;
  for (std::size_t x = 0; x < generation::CellSide; ++x) {
    for (std::size_t z = 0; z < generation::CellSide; ++z) {
      const auto a = static_cast<Index>(x * stride + z);
      const auto cellFlags = flags[a];
      if (sourceMode == 0 && (cellFlags & ClearedCell))
        continue;

      const auto b = static_cast<Index>(a + (reverseWinding ? stride : 1));
      const auto c = static_cast<Index>(a + stride + 1);
      const auto d = static_cast<Index>(a + (reverseWinding ? 1 : stride));
      const auto cell = (cellFlags & AlternateDiagonal)
        ? std::array<Index, 6>{b, c, d, b, d, a}
        : std::array<Index, 6>{a, b, c, a, c, d};
      for (const auto index : cell)
        result.indices[result.indexCount++] = index;
    }
  }
  return result;
}

struct ExtendedTopology {
  std::array<Index, 2 * MaxIndices> indices = {};
  std::array<bool, CornerCount> addedCorners = {};
  std::size_t indexCount = 0;
};

constexpr bool interior(Index index) noexcept {
  const auto x = index / generation::CornerSide;
  const auto z = index % generation::CornerSide;
  return x > 0 && x < generation::CellSide && z > 0 && z < generation::CellSide;
}

inline std::uint64_t indexDigest(const Index* indices, std::size_t count) noexcept {
  std::uint64_t digest = 14695981039346656037ull;
  constexpr std::uint64_t prime = 1099511628211ull;
  for (std::size_t i = 0; i < count; ++i) {
    digest = (digest ^ (indices[i] & 0xffu)) * prime;
    digest = (digest ^ (indices[i] >> 8u)) * prime;
  }
  return digest;
}

inline std::uint32_t triangleKey(Index a, Index b, Index c) noexcept {
  std::array<Index, 3> indices{a, b, c};
  std::sort(indices.begin(), indices.end());
  return std::uint32_t(indices[0]) | (std::uint32_t(indices[1]) << 9u) |
    (std::uint32_t(indices[2]) << 18u);
}
static_assert(CornerCount < (1u << 9u));

// Preserve every existing triangle and all native edge handling. Add only
// canonical triangles missing from the submitted interior, in native winding.
inline bool appendMissingInterior(const Index* original, std::size_t originalCount,
                                  const Topology& canonical, ExtendedTopology& output) noexcept {
  output.indexCount = 0;
  output.addedCorners.fill(false);
  if (!original || !originalCount || originalCount > MaxIndices || originalCount % 3 ||
      canonical.indexCount > MaxIndices || canonical.indexCount % 3)
    return false;

  std::array<std::uint32_t, MaxIndices / 3> keys;
  const auto end = keys.begin() + originalCount / 3;
  for (std::size_t i = 0; i < originalCount; i += 3) {
    const auto a = original[i], b = original[i + 1], c = original[i + 2];
    if (a >= CornerCount || b >= CornerCount || c >= CornerCount)
      return false;
    keys[i / 3] = triangleKey(a, b, c);
  }
  std::sort(keys.begin(), end);
  std::copy_n(original, originalCount, output.indices.begin());
  output.indexCount = originalCount;
  for (std::size_t i = 0; i < canonical.indexCount; i += 3) {
    const auto a = canonical.indices[i], b = canonical.indices[i + 1], c = canonical.indices[i + 2];
    if (a >= CornerCount || b >= CornerCount || c >= CornerCount) {
      output.indexCount = 0;
      return false;
    }
    if (!interior(a) || !interior(b) || !interior(c) ||
        std::binary_search(keys.begin(), end, triangleKey(a, b, c)))
      continue;
    output.indices[output.indexCount++] = a;
    output.indices[output.indexCount++] = b;
    output.indices[output.indexCount++] = c;
    output.addedCorners[a] = output.addedCorners[b] = output.addedCorners[c] = true;
  }
  return output.indexCount > originalCount;
}

} // namespace bw_canonical_inland_terrain_topology_v1
