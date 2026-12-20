#pragma once
// Matched private extension of the existing owned-draw transport.
// Individual roles are never capability masks. Native provenance is established
// separately at the ASI ingress; mechanism support alone grants no ownership.
#include <cstdint>

namespace bw_terrain_transport_v1 {
inline constexpr std::uint32_t Abi = 0x42570101u;
inline constexpr std::uint32_t PrefixBytes = 16u;
inline constexpr std::uint32_t CapsBytes = 16u;
inline constexpr std::uint32_t Decal = 1u;
inline constexpr std::uint32_t TerrainDetail = 4u;
inline constexpr std::uint32_t AllRoles = Decal | TerrainDetail;
inline constexpr std::uint32_t PrivateCategoryIndex = 31u;

inline constexpr bool IsDrawRole(std::uint32_t role) {
    return role == Decal || role == TerrainDetail;
}
inline constexpr bool IsCapsMask(std::uint32_t mask) {
    return mask == Decal || mask == AllRoles;
}
inline constexpr bool SupportsRequestedRole(std::uint32_t mask, std::uint32_t role) {
    return IsCapsMask(mask) && IsDrawRole(role) && (mask & role) == role;
}
inline constexpr bool AcceptCapabilities(std::uint32_t abi, std::uint32_t bytes,
        std::uint32_t roles, std::uint32_t reserved, std::uint32_t requestedRole = 0) {
    return abi == Abi && bytes == CapsBytes && reserved == 0 && IsCapsMask(roles)
        && (requestedRole == 0 || SupportsRequestedRole(roles, requestedRole));
}
inline constexpr bool AcceptWirePrefix(std::uint32_t abi, std::uint32_t bytes,
        std::uint32_t role, std::uint32_t textureHandle) {
    return abi == Abi && bytes == PrefixBytes && IsDrawRole(role) && textureHandle != 0;
}
inline constexpr std::uint32_t AdmittedRole(std::uint32_t role, bool eligible) {
    return eligible && IsDrawRole(role) ? role : 0u;
}
} // namespace bw_terrain_transport_v1
