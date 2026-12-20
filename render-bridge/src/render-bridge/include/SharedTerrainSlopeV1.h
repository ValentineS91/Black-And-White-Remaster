#pragma once

#include "CanonicalTerrainMaskV1.h"
#include "SharedTerrainPaletteLayoutV1.h"

namespace bw_shared_terrain_slope_v1 {

namespace canonical = bw_canonical_terrain_mask_v1;
namespace primary = bw_primary_terrain_v2;
namespace weights = bw_primary_terrain_weights_v1;

namespace palette = bw_shared_terrain_palette_v1;

inline constexpr std::uint32_t Abi = palette::Abi;
inline constexpr std::uint16_t RequestMagic = palette::RequestMagic;
inline constexpr std::uint16_t DeviceMagic = palette::DeviceMagic;
inline constexpr std::uint32_t RegistrationBase = 0xC0000000u;
inline constexpr std::uint32_t Width = palette::Width;
inline constexpr std::uint32_t Height = palette::Height;
inline constexpr std::uint32_t RowBytes = palette::RowBytes;
inline constexpr std::uint32_t ImageBytes = palette::ImageBytes;
inline constexpr std::uint32_t RegistrationWords = 6 + sizeof(primary::Context) / sizeof(std::uint32_t);
static_assert(RegistrationWords == 26);

inline bool validPixels(const void* pixels, std::uint32_t bytes) noexcept {
  return palette::validImage(pixels, bytes);
}

constexpr bool validWeightRegistration(std::uint32_t value) noexcept {
  return value >= canonical::RegistrationBase && value < RegistrationBase;
}

constexpr bool validRegistration(std::uint32_t value) noexcept {
  return value >= RegistrationBase;
}

inline bool validPacket(const weights::DrawPacket& packet) noexcept {
  return packet.abiVersion == Abi && packet.cbSize == sizeof(packet) &&
    packet.role == primary::Role && packet.textureHandle && !packet.reserved &&
    validRegistration(packet.weightRegistration) && canonical::validContext(packet.context);
}

inline bool make(std::uint32_t terrain, std::uint32_t registration,
    const primary::Context& context, weights::DrawPacket& output) noexcept {
  const weights::DrawPacket packet = {Abi, sizeof(weights::DrawPacket), primary::Role,
    terrain, context, registration, 0};
  if (!validPacket(packet)) return false;
  output = packet;
  return true;
}

} // namespace bw_shared_terrain_slope_v1
