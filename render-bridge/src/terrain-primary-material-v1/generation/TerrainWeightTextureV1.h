#pragma once

#include "Land1ScalarWeightsV1.h"

namespace bw_primary_generation_v1 {

// Pixels for the acknowledged private renderer upload, never a stage bind.
// The matched DXVK mapping for A16B16G16R16 (36) is R16G16B16A16_UNORM.
// U runs along native Z, V along native X. The A channel is native material
// remainder; it is not terrain alpha, opacity, or a coverage mask.
inline constexpr std::uint32_t WeightTextureFormat = 36;
inline constexpr std::size_t WeightTexelBytes = SlotCount * sizeof(std::uint16_t);
inline constexpr std::size_t WeightRowBytes = PageSide * WeightTexelBytes;
inline constexpr std::size_t WeightImageBytes = PageSide * WeightRowBytes;
inline constexpr float WeightUnormScale = 65535.0f / WeightDenominator;
static_assert(WeightTexelBytes == 8 && WeightRowBytes == 2048 && WeightImageBytes == 524288);

constexpr bool validWeightTextureExtent(std::size_t pitch, std::size_t storageBytes) noexcept {
  return pitch >= WeightRowBytes && storageBytes >= WeightRowBytes &&
    pitch <= (storageBytes - WeightRowBytes) / (PageSide - 1);
}

constexpr bool validWeightTexel(const TexelWeights& source) noexcept {
  std::uint32_t total = 0;
  for (const auto value : source)
    total += value;
  return total == WeightDenominator;
}

constexpr void storeWeightTexel(const TexelWeights& source, std::uint8_t* destination) noexcept {
  for (std::size_t i = 0; i < SlotCount; ++i) {
    destination[2 * i] = static_cast<std::uint8_t>(source[i] & 0xffu);
    destination[2 * i + 1] = static_cast<std::uint8_t>(source[i] >> 8);
  }
}

// Destination is owned packing storage for the acknowledged registration.
// All extent and page checks occur before the first write; row padding stays
// untouched. Publishing the recipe still requires server upload success and
// a current generation tied to the exact native resource and device.
inline bool copyWeightTexture(const WeightPage& source, std::uint8_t* destination,
                              std::size_t pitch, std::size_t storageBytes) noexcept {
  const auto& key = source.identity;
  if (!destination || !key.landKey || !key.generation || !key.recipeId ||
      key.blockIndex != Block36 || !validWeightTextureExtent(pitch, storageBytes))
    return false;
  for (const auto& texel : source.texels) {
    if (!validWeightTexel(texel))
      return false;
  }
  for (std::size_t x = 0; x < PageSide; ++x) {
    auto* row = destination + x * pitch;
    for (std::size_t z = 0; z < PageSide; ++z)
      storeWeightTexel(source.texels[x * PageSide + z], row + z * WeightTexelBytes);
  }
  return true;
}

} // namespace bw_primary_generation_v1
