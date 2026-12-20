#pragma once

#if __has_include("Land1ScalarWeightsV1.h")
#include "Land1ScalarWeightsV1.h"
#else
#include "../Land1ScalarWeightsV1.h"
#endif

#include <algorithm>
#include <cmath>

namespace bw_shared_slope_field_v1 {

namespace generation = bw_primary_generation_v1;
using Corners = decltype(generation::Recipe::corners);

struct BlockInput {
  std::int32_t gridX, gridZ;
  const Corners* corners;
};

struct Vertex {
  float support;
  float eastFraction;
  float gradientX, gradientZ;
};

// Native X is the row and native Z is the column. Both include the last edge.
using Page = std::array<Vertex, generation::CornerSide * generation::CornerSide>;

namespace detail {

inline constexpr auto CellSide = static_cast<std::int64_t>(generation::CellSide);
inline constexpr float NativeHeightScale = .67f;
inline constexpr float NativeCellWidth = 10.f;

struct Origin {
  std::int64_t x, z;
};

constexpr Origin origin(const BlockInput& input) noexcept {
  return {input.gridX * CellSide, input.gridZ * CellSide};
}

constexpr std::size_t index(std::int64_t x, std::int64_t z, std::size_t rowSize) noexcept {
  return static_cast<std::size_t>(x) * rowSize + static_cast<std::size_t>(z);
}

constexpr int height(const Corners& corners, std::int64_t x, std::int64_t z) noexcept {
  return corners[index(x, z, generation::CornerSide)].height;
}

inline bool matchSharedHeights(const Corners& a, Origin first, const Corners& b,
                               Origin second) noexcept {
  const auto startX = (std::max)(first.x, second.x);
  const auto endX = (std::min)(first.x, second.x) + CellSide;
  const auto startZ = (std::max)(first.z, second.z);
  const auto endZ = (std::min)(first.z, second.z) + CellSide;
  for (auto x = startX; x <= endX; ++x)
    for (auto z = startZ; z <= endZ; ++z)
      if (height(a, x - first.x, z - first.z) != height(b, x - second.x, z - second.z))
        return false;
  return true;
}

struct Cell {
  float support;
  float eastMass, acrossMass;
  float gradientX, gradientZ;
};

using BlockCells = std::array<Cell, generation::CellSide * generation::CellSide>;

inline float smoothstep(float low, float high, float value) noexcept {
  const float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
  return t * t * (3.f - 2.f * t);
}

inline Cell slope(const Corners& corners, std::int64_t x, std::int64_t z) noexcept {
  const int h00 = height(corners, x, z);
  const int h01 = height(corners, x, z + 1);
  const int h10 = height(corners, x + 1, z);
  const int h11 = height(corners, x + 1, z + 1);
  // The average of the two parallel edges is the center gradient of the
  // four-corner bilinear height. It does not select a native triangle split.
  constexpr float scale = NativeHeightScale / (2.f * NativeCellWidth);
  const float dx = static_cast<float>(h10 - h00 + h11 - h01) * scale;
  const float dz = static_cast<float>(h01 - h00 + h11 - h10) * scale;
  const float dx2 = dx * dx, dz2 = dz * dz;
  const float up = 1.f / std::sqrt(1.f + dx2 + dz2);
  const float steepness = 1.f - smoothstep(.50f, .74f, up);
  const float support = smoothstep(.025f, .34f, steepness);
  // Unsigned fourth-power side masses match the two-plane projection and
  // keep opposite slopes from cancelling each other at a shared vertex.
  return {support, support * (dx2 * dx2), support * (dz2 * dz2), dx, dz};
}

template<std::size_t N>
inline const Cell* findCell(const std::array<Origin, N>& origins,
                            const std::array<BlockCells, N>& cells,
                            std::int64_t worldX, std::int64_t worldZ) noexcept {
  for (std::size_t i = 0; i < N; ++i) {
    const auto x = worldX - origins[i].x;
    const auto z = worldZ - origins[i].z;
    if (x >= 0 && x < CellSide && z >= 0 && z < CellSide)
      return &cells[i][index(x, z, generation::CellSide)];
  }
  return nullptr;
}

} // namespace detail

// Supply immutable corner snapshots from one accepted native generation epoch.
// The world lattice is block grid * CellSide + local corner. An absent block
// supplies no incident cells or heights. Retain the native page fade at the
// outer boundary and include halo blocks to complete their neighbors' fields.
// Output preserves input order and is untouched on invalid or conflicting input.
template<std::size_t N>
inline bool build(const std::array<BlockInput, N>& inputs, std::array<Page, N>& output) noexcept {
  if (N == 0)
    return false;

  std::array<detail::Origin, N> origins;
  for (std::size_t i = 0; i < N; ++i) {
    if (!inputs[i].corners)
      return false;
    origins[i] = detail::origin(inputs[i]);
    for (std::size_t j = 0; j < i; ++j) {
      if (origins[i].x == origins[j].x && origins[i].z == origins[j].z)
        return false;
      if (!detail::matchSharedHeights(*inputs[i].corners, origins[i], *inputs[j].corners, origins[j]))
        return false;
    }
  }

  constexpr auto cellsPerSide = detail::CellSide;
  std::array<detail::BlockCells, N> cells;
  for (std::size_t i = 0; i < N; ++i)
    for (std::int64_t x = 0; x < cellsPerSide; ++x)
      for (std::int64_t z = 0; z < cellsPerSide; ++z)
        cells[i][detail::index(x, z, generation::CellSide)] = detail::slope(*inputs[i].corners, x, z);

  for (std::size_t i = 0; i < N; ++i) {
    for (std::int64_t x = 0; x <= cellsPerSide; ++x) {
      for (std::int64_t z = 0; z <= cellsPerSide; ++z) {
        const auto worldX = origins[i].x + x, worldZ = origins[i].z + z;
        detail::Cell combined = {};
        unsigned incidentCount = 0;
        // Visit the four incident cells in the same world order on both sides
        // of a page edge, so both output vertices have identical float values.
        for (auto cx = worldX - 1; cx <= worldX; ++cx) {
          for (auto cz = worldZ - 1; cz <= worldZ; ++cz) {
            const auto* incident = detail::findCell(origins, cells, cx, cz);
            if (!incident)
              continue;
            combined.support = (std::max)(combined.support, incident->support);
            combined.eastMass += incident->eastMass;
            combined.acrossMass += incident->acrossMass;
            combined.gradientX += incident->gradientX;
            combined.gradientZ += incident->gradientZ;
            ++incidentCount;
          }
        }
        const float mass = combined.eastMass + combined.acrossMass;
        // Every emitted corner has at least one incident cell of its own page.
        // Average signed slopes independently of the unsigned projection masses.
        const float incidentDivisor = static_cast<float>(incidentCount);
        output[i][detail::index(x, z, generation::CornerSide)] = {
          combined.support, mass > 0.f ? combined.eastMass / mass : .5f,
          combined.gradientX / incidentDivisor, combined.gradientZ / incidentDivisor,
        };
      }
    }
  }
  return true;
}

} // namespace bw_shared_slope_field_v1
