#pragma once

#if __has_include("remixapi/PrimaryTerrainWeightDrawV1.h")
#include "remixapi/PrimaryTerrainWeightDrawV1.h"
#else
#include "PrimaryTerrainWeightDrawV1.h"
#endif

namespace bw_canonical_terrain_mask_v1 {

namespace primary = bw_primary_terrain_v2;
namespace weights = bw_primary_terrain_weights_v1;

inline constexpr std::uint32_t Abi = 0x42570401u;
inline constexpr std::uint16_t RequestMagic = 0xB7C4u;
inline constexpr std::uint16_t ParserMagic = 0xB7A4u;
inline constexpr std::uint16_t DeviceMagic = 0xB7D4u;
inline constexpr unsigned OriginalSlotCount = 4;
inline constexpr unsigned SlotCount = 9;
inline constexpr std::uint32_t RegistrationBase = 0x80000000u;

struct Block {
  std::uint32_t index;
  std::int32_t gridX, gridZ;
};

// Keep the original four slot ordinals. The other five fill their contiguous 3 by 3 neighborhood.
inline constexpr Block Blocks[SlotCount] = {
  {26, 11, 14}, {27, 11, 15}, {35, 12, 14}, {36, 12, 15},
  {28, 11, 16}, {37, 12, 16}, {44, 13, 14}, {45, 13, 15}, {46, 13, 16},
};

inline unsigned slotIndex(std::uint32_t block) noexcept {
  for (unsigned i = 0; i < SlotCount; ++i)
    if (Blocks[i].index == block) return i;
  return SlotCount;
}

inline bool validContext(const primary::Context& context) noexcept {
  const auto index = slotIndex(context.blockIndex);
  if (index == SlotCount || !primary::AdmittedContext(context) ||
      context.flags != primary::DrawContext || context.nativePageMode || context.geometryLod > 4u)
    return false;

  const auto& block = Blocks[index];
  return context.gridX == block.gridX && context.gridZ == block.gridZ &&
    context.originX == float(block.gridX * 160) && context.originZ == float(block.gridZ * 160);
}

inline bool validPacket(const weights::DrawPacket& packet) noexcept {
  return packet.abiVersion == Abi && packet.cbSize == sizeof(packet) && packet.role == primary::Role &&
    !packet.reserved && packet.textureHandle && packet.weightRegistration >= RegistrationBase &&
    validContext(packet.context);
}

inline bool make(std::uint32_t terrain, std::uint32_t registration, const primary::Context& context,
                 weights::DrawPacket& output) noexcept {
  const weights::DrawPacket packet = {Abi, sizeof(weights::DrawPacket), primary::Role,
    terrain, context, registration, 0};
  if (!validPacket(packet)) return false;
  output = packet;
  return true;
}

} // namespace bw_canonical_terrain_mask_v1
