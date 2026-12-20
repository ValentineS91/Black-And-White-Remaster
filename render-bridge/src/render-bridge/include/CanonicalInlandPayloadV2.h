#pragma once

#include <cstdint>

namespace bw_canonical_inland_payload_v2 {

inline constexpr std::uint32_t VertexStride = 28;
inline constexpr std::uint32_t CornerCount = 17 * 17;
inline constexpr std::uint32_t TailVertexCount = CornerCount + 1;

// One vertex-sized record after the 289 canonical vertices. Native raster
// indices address only the original vertex prefix. Read the record with memcpy.
struct Trailer {
  std::uint32_t magic0;
  std::uint32_t magic1;
  std::uint32_t version;
  std::uint32_t originalVertexCount;
  std::uint32_t blockIndex;
  std::uint32_t reverseWinding;
  std::uint32_t cornerCount;
};
static_assert(sizeof(Trailer) == VertexStride);

inline constexpr Trailer makeTrailer(std::uint32_t originalVertexCount,
                                     std::uint32_t blockIndex,
                                     bool reverseWinding) noexcept {
  return {0x4257494eu, 0x4c414e44u, 2u, originalVertexCount, blockIndex,
          reverseWinding ? 1u : 0u, CornerCount};
}

inline constexpr bool validTrailer(const Trailer& trailer,
                                   std::uint32_t totalVertexCount,
                                   std::uint32_t blockIndex) noexcept {
  const auto expected = makeTrailer(trailer.originalVertexCount, blockIndex, false);
  return totalVertexCount > TailVertexCount &&
         trailer.originalVertexCount == totalVertexCount - TailVertexCount &&
         trailer.magic0 == expected.magic0 && trailer.magic1 == expected.magic1 &&
         trailer.version == expected.version && trailer.blockIndex == expected.blockIndex &&
         trailer.reverseWinding <= 1u && trailer.cornerCount == expected.cornerCount;
}

} // namespace bw_canonical_inland_payload_v2
