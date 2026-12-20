#pragma once
// Current-a7 ordinary terrain only. Addresses describe the reviewed executable;
// they are never installer/detour addresses and never enter the wire payload.
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <limits>

namespace bw_native_terrain_primary_v1 {
inline constexpr std::uintptr_t ImmediateCaller = 0x0082f919u;
inline constexpr std::uint32_t BaseParent = 0x00875627u;
inline constexpr std::uint32_t OrdinaryOuter = 0x007ff67du;
inline constexpr std::size_t ParentOffset = 0x30u;
inline constexpr std::size_t DrawBlockOffset = 0x94u;
inline constexpr std::size_t CanonicalBlockOffset = 0x9cu;
inline constexpr std::size_t OuterOffset = 0xa0u;
inline constexpr std::uint32_t ScratchBlock = 0x00e9b6e0u;
inline constexpr std::uint32_t BlockTable = 0x00e9c564u;
inline constexpr std::uint32_t BlockCount = 0x00e9cd70u;
inline constexpr std::uint32_t BlockBytes = 0x9d8u;

struct BlockFields {
    std::uint32_t blockIndex;
    float worldX, worldZ;
    std::int32_t gridX, gridZ;
    std::uint32_t lod, sourceMode, pageMode;
    float atlasU, atlasV;
};

inline constexpr bool StackContains(std::uintptr_t anchor, std::uintptr_t limit,
        std::uintptr_t base, std::size_t offset) {
    return anchor != 0 && (anchor & 3u) == 0 && limit < base && anchor >= limit
        && offset <= std::numeric_limits<std::uintptr_t>::max() - sizeof(std::uint32_t)
        && anchor <= std::numeric_limits<std::uintptr_t>::max() - offset - sizeof(std::uint32_t)
        && anchor + offset + sizeof(std::uint32_t) <= base;
}
inline constexpr bool Shape(std::uint32_t primitive, std::uint32_t fvf,
        std::uint32_t vertices, std::uint32_t indices, std::uint32_t flags) {
    return primitive == 4u && fvf == 0x1c4u && vertices > 0 && vertices <= 4096u
        && indices > 0 && indices <= 12288u && indices % 3u == 0 && flags == 0;
}
inline constexpr bool Provenance(bool dispatcherBody, bool landscapeBody,
        bool ordinaryBody, bool directVtable, std::uintptr_t caller,
        std::uint32_t inner, bool outerRead, std::uint32_t outer) {
    return dispatcherBody && landscapeBody && ordinaryBody && directVtable
        && caller == ImmediateCaller && inner == BaseParent
        && outerRead && outer == OrdinaryOuter;
}
inline constexpr bool ScratchMode(std::uint32_t mode) {
    return mode == 1u || mode == 3u;
}
inline constexpr bool BlockTableIndex(std::uint32_t index, std::uint32_t count) {
    // The reviewed table has 256 DWORD slots. The loader populates [1,count).
    return count > 1u && count <= 256u && index > 0u && index < count;
}
inline constexpr bool CanonicalJoin(std::uint32_t draw, std::uint32_t canonical,
        std::uint32_t tableValue, std::uint32_t canonicalMode) {
    return canonical != 0u && (canonical & 3u) == 0u && canonical != ScratchBlock
        && tableValue == canonical
        && draw == (ScratchMode(canonicalMode) ? ScratchBlock : canonical);
}
inline bool FieldsValid(const BlockFields& draw, const BlockFields& canonical) {
    // These are bounded prototype admissions, not recovered exhaustive enums.
    // Native x86 shifts mask LOD to five bits; 0..4 preserves the 17x17 grid.
    return draw.blockIndex == canonical.blockIndex && draw.lod <= 4u
        && (draw.pageMode == 0u || draw.pageMode == 2u)
        && std::isfinite(draw.worldX) && std::isfinite(draw.worldZ)
        && std::isfinite(canonical.worldX) && std::isfinite(canonical.worldZ)
        && draw.worldX == canonical.worldX && draw.worldZ == canonical.worldZ
        && draw.gridX == canonical.gridX && draw.gridZ == canonical.gridZ;
}
} // namespace bw_native_terrain_primary_v1
