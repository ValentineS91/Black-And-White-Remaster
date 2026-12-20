#pragma once

#include "CanonicalInlandPayloadV2.h"
#include <cstddef>
#include <cstring>

namespace bw_canonical_inland_block63_v1 {
namespace payload = bw_canonical_inland_payload_v2;
inline constexpr std::uint32_t Block = 63, Donor = 64, GridX = 15, GridZ = 14;
inline constexpr float AtlasU = .50f, AtlasV = .75f;
inline constexpr std::uint64_t AtlasHash = 0x6e15f65e8c396337ull;
inline constexpr std::uint32_t PickID = 0xffffffc0u;
inline constexpr std::uint32_t TailVertices = payload::TailVertexCount;
inline constexpr std::size_t GridBytes = payload::CornerCount * payload::VertexStride;

struct Seal {
    std::uint32_t magic0, magic1, version, donorVertices, target, corners, winding;
};
static_assert(sizeof(Seal) == payload::VertexStride);

constexpr Seal seal(std::uint32_t donorVertices, bool reverseWinding) noexcept {
    return {0x4257494eu, 0x4436334fu, 1, donorVertices, Block, payload::CornerCount, reverseWinding ? 1u : 0u};
}

inline const unsigned char* grid(const void* vertices, std::uint32_t count,
        std::uint32_t maxOriginalIndex, Seal& result) noexcept {
    if (!vertices || count < payload::CornerCount + 2 * TailVertices || count > 4096 + 2 * TailVertices)
        return nullptr;
    const auto* bytes = static_cast<const unsigned char*>(vertices);
    const auto donorVertices = count - TailVertices;
    std::memcpy(&result, bytes + (count - 1) * payload::VertexStride, sizeof(result));
    const auto expected = seal(donorVertices, result.winding != 0);
    if (result.winding > 1 || std::memcmp(&result, &expected, sizeof(result))) return nullptr;

    payload::Trailer original;
    std::memcpy(&original, bytes + (donorVertices - 1) * payload::VertexStride, sizeof(original));
    if (!payload::validTrailer(original, donorVertices, Donor) ||
        maxOriginalIndex >= original.originalVertexCount || original.reverseWinding != result.winding)
        return nullptr;
    return bytes + donorVertices * payload::VertexStride;
}

// The native list is sorted and links canonical table entries. A broken,
// cyclic, foreign, or non-donor list cannot establish the target's absence.
template <typename Address, typename Link>
bool excludesTarget(const Address* table, std::size_t count, Address head, Link next) noexcept {
    if (!table || count <= Donor || count > 256 || !table[Block] || !table[Donor]) return false;
    bool visited[256] = {};
    for (auto node = head; node;) {
        std::size_t index = 1;
        for (; index < count && table[index] != node; ++index) { }
        if (index == count || index == Block || node == table[Block] || visited[index]) return false;
        visited[index] = true;
        Address successor = 0;
        if (!next(node, successor)) return false;
        node = successor;
    }
    return visited[Donor];
}

} // namespace bw_canonical_inland_block63_v1

namespace dxvk {
class RtxContext;
class DxvkImage;
struct DrawCallState;
template <typename T> class Rc;
namespace bwInlandBlock63V1 {
// Renderer command stream only. Ownership remains in the matched renderer.
void offer(RtxContext*, std::uint32_t donorDraw, DrawCallState&, const Rc<DxvkImage>& target,
           std::uint64_t nativeVertexHash);
}
} // namespace dxvk
