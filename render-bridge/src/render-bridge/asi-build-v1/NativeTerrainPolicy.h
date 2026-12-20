#pragma once
#include <cstdint>
#include <cstddef>
#include <limits>

namespace bw_native_terrain_v1 {
inline constexpr std::uintptr_t ImmediateCaller = 0x0082f919u;
inline constexpr std::uint32_t DetailParent = 0x00875b9du;
inline constexpr std::uint32_t OrdinaryOuter = 0x007ff67du;
inline constexpr std::size_t InnerOffset = 0x30u;
inline constexpr std::size_t OuterOffset = 0xa0u;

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
        bool directVtable, std::uintptr_t caller, std::uint32_t inner,
        bool outerRead, std::uint32_t outer) {
    return dispatcherBody && landscapeBody && directVtable
        && caller == ImmediateCaller && inner == DetailParent
        && outerRead && outer == OrdinaryOuter;
}
} // namespace bw_native_terrain_v1
