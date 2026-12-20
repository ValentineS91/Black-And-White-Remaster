#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace bw_primary_generation_v1 {

inline constexpr std::size_t CellSide = 16;
inline constexpr std::size_t CornerSide = CellSide + 1;
inline constexpr std::size_t SamplesPerCell = 16;
inline constexpr std::size_t PageSide = CellSide * SamplesPerCell;
inline constexpr std::size_t PageTexels = PageSide * PageSide;
inline constexpr std::size_t CountryCount = 10;
inline constexpr std::size_t AltitudeCount = 256;
inline constexpr std::size_t MaterialCount = 14;
inline constexpr std::uint32_t Block36 = 36;
inline constexpr std::uint32_t CountryDenominator = 255;
inline constexpr std::uint32_t AltitudeDenominator = 256;
inline constexpr std::uint16_t WeightDenominator = CountryDenominator * AltitudeDenominator;

enum class ProducerPath : std::uint8_t { Unverified, Scalar256 };
enum Slot : std::size_t { Grass, Rock, Sand, NativeRemainder, SlotCount };

struct GenerationIdentity {
  std::uint64_t landKey;
  std::uint64_t generation;
  std::uint32_t recipeId;
  std::uint32_t blockIndex;
};

struct CornerInput {
  static constexpr std::uint8_t CountryMask = 0x0f;
  static constexpr std::uint8_t ClearTile = 0x10;

  std::uint8_t height;
  std::uint8_t countryAndClear;

  static constexpr CornerInput fromNative(std::uint8_t height, std::uint16_t countryAndFlags) noexcept {
    auto packed = static_cast<std::uint8_t>(countryAndFlags & CountryMask);
    if (countryAndFlags & 0x0200u)
      packed |= ClearTile;
    return {height, packed};
  }

  constexpr std::uint8_t country() const noexcept { return countryAndClear & CountryMask; }
  constexpr bool clearsTile() const noexcept { return (countryAndClear & ClearTile) != 0; }
};

struct Recipe {
  GenerationIdentity identity;
  ProducerPath producer;
  // Native X is the row, native Z is the column. Both include the last edge.
  std::array<CornerInput, CornerSide * CornerSide> corners;
};
static_assert(sizeof(Recipe::corners) == 578, "Compact native corner snapshot");

struct AltitudeBlend {
  std::uint32_t firstMaterial;
  std::uint32_t secondMaterial;
  std::uint32_t firstCoefficient;
};

struct LandInputs {
  // Assigned only after the capture owner identifies the exact Land1 source
  // and freezes the dictionaries and native kernel for this land load.
  std::uint64_t landKey;
  std::array<std::array<AltitudeBlend, AltitudeCount>, CountryCount> countryMaterials;
  std::array<std::uint8_t, PageTexels> altitudeNoise;
  // Captured E3A3E0 order: 00, 01, 11, 10, X-major.
  std::array<std::array<std::uint32_t, 4>, SamplesPerCell * SamplesPerCell> countryKernel;
};

// Numerators of exact source-material weights, each over WeightDenominator.
// The fourth channel retains all unqualified material contributions.
using TexelWeights = std::array<std::uint16_t, SlotCount>;

struct WeightPage {
  GenerationIdentity identity;
  std::array<TexelWeights, PageTexels> texels;
};

namespace detail {

inline constexpr std::array<Slot, MaterialCount> Land1MaterialSlots = {
  NativeRemainder, Grass, Rock, NativeRemainder, NativeRemainder, NativeRemainder, Sand,
  NativeRemainder, Grass, NativeRemainder, NativeRemainder, NativeRemainder, NativeRemainder, Rock,
};

constexpr bool validRecipe(const Recipe& recipe, std::uint64_t landKey) noexcept {
  const auto& identity = recipe.identity;
  if (recipe.producer != ProducerPath::Scalar256 || !landKey || identity.landKey != landKey ||
      !identity.generation || !identity.recipeId || identity.blockIndex != Block36)
    return false;

  for (const auto& corner : recipe.corners) {
    if (corner.countryAndClear & ~(CornerInput::CountryMask | CornerInput::ClearTile) ||
        corner.country() >= CountryCount)
      return false;
  }
  return true;
}

constexpr bool validLandInputs(const LandInputs& land) noexcept {
  for (const auto& sample : land.countryKernel) {
    std::uint32_t sum = 0;
    for (const auto weight : sample) {
      if (weight > CountryDenominator)
        return false;
      sum += weight;
    }
    if (sum != CountryDenominator)
      return false;
  }

  for (const auto& country : land.countryMaterials) {
    for (const auto& blend : country) {
      if (blend.firstMaterial >= MaterialCount || blend.secondMaterial >= MaterialCount ||
          blend.firstCoefficient > AltitudeDenominator)
        return false;
    }
  }
  return true;
}

// Coordinates and inputs are validated by bakeWeightPage.
constexpr TexelWeights sample(const Recipe& recipe, const LandInputs& land,
                              std::size_t x, std::size_t z) noexcept {
  constexpr TexelWeights originalShading = {0, 0, 0, WeightDenominator};
  const auto corner = (x / SamplesPerCell) * CornerSide + z / SamplesPerCell;
  const std::array<CornerInput, 4> corners = {
    recipe.corners[corner], recipe.corners[corner + 1],
    recipe.corners[corner + CornerSide + 1], recipe.corners[corner + CornerSide],
  };
  if (corners[0].clearsTile())
    return originalShading;

  const auto kernel = (x % SamplesPerCell) * SamplesPerCell + z % SamplesPerCell;
  const auto& countryWeights = land.countryKernel[kernel];
  std::uint32_t heightScore = 0;
  for (std::size_t i = 0; i < corners.size(); ++i)
    heightScore += corners[i].height * countryWeights[i];
  if (heightScore < AltitudeDenominator)
    return originalShading;

  auto altitude = (heightScore >> 8) + land.altitudeNoise[x * PageSide + z];
  if (altitude >= AltitudeCount)
    altitude = AltitudeCount - 1;

  std::array<std::uint32_t, SlotCount> mass = {};
  for (std::size_t i = 0; i < corners.size(); ++i) {
    const auto& blend = land.countryMaterials[corners[i].country()][altitude];
    const auto weight = countryWeights[i];
    mass[Land1MaterialSlots[blend.firstMaterial]] += weight * blend.firstCoefficient;
    mass[Land1MaterialSlots[blend.secondMaterial]] += weight * (AltitudeDenominator - blend.firstCoefficient);
  }
  return {
    static_cast<std::uint16_t>(mass[Grass]), static_cast<std::uint16_t>(mass[Rock]),
    static_cast<std::uint16_t>(mass[Sand]), static_cast<std::uint16_t>(mass[NativeRemainder]),
  };
}

} // namespace detail

// This consumes owned immutable snapshots, with a separate caller-owned output.
// Rejected recipes leave the prior output intact. It neither reads nor writes
// game pixels, native coverage, macro colour, or a renderer resource.
inline bool bakeWeightPage(const Recipe& recipe, const LandInputs& land, WeightPage& output) noexcept {
  if (!detail::validRecipe(recipe, land.landKey) || !detail::validLandInputs(land))
    return false;

  for (std::size_t x = 0; x < PageSide; ++x) {
    for (std::size_t z = 0; z < PageSide; ++z)
      output.texels[x * PageSide + z] = detail::sample(recipe, land, x, z);
  }
  output.identity = recipe.identity;
  return true;
}

} // namespace bw_primary_generation_v1
