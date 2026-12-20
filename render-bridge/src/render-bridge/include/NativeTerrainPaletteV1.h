#pragma once

#include "SharedSlopeFieldV1.h"

namespace bw_native_terrain_palette_v1 {

namespace generation = bw_primary_generation_v1;
using BlockInput = bw_shared_slope_field_v1::BlockInput;

inline constexpr std::size_t NativeTexelStep = 4;
inline constexpr std::size_t Side = generation::PageSide / NativeTexelStep + 1;
inline constexpr std::size_t MaterialRecordBytes = 2 + 2 * generation::PageTexels;
inline constexpr std::size_t MaterialBytes = generation::MaterialCount * MaterialRecordBytes;

using Texel = std::array<std::uint16_t, 4>;
// Native X is the row and native Z the column. RGB is native encoded color
// premultiplied by availability A. Both shared block endpoints are included.
using Page = std::array<Texel, Side * Side>;
template<std::size_t N> using PalettePages = std::array<Page, N>;
inline constexpr auto PageBytes = sizeof(Page);
static_assert(Side == 65 && PageBytes == 33800);

using MaterialSums = std::array<std::array<std::uint32_t, 3>, generation::MaterialCount>;

// The caller supplies the exact original records from its verified Land1
// aggregate. Skip each two-byte header, and read only the RGB555 channels.
inline bool deriveMaterialSums(const std::uint8_t* records, std::size_t bytes,
                               MaterialSums& output) noexcept {
  if (!records || bytes != MaterialBytes)
    return false;
  MaterialSums sums = {};
  for (std::size_t material = 0; material < sums.size(); ++material) {
    const auto* pixel = records + material * MaterialRecordBytes + 2;
    for (std::size_t i = 0; i < generation::PageTexels; ++i, pixel += 2) {
      const auto packed = static_cast<unsigned>(pixel[0] | (pixel[1] << 8));
      sums[material][0] += (packed >> 10) & 31u;
      sums[material][1] += (packed >> 5) & 31u;
      sums[material][2] += packed & 31u;
    }
  }
  output = sums;
  return true;
}

namespace detail {

using Corners = bw_shared_slope_field_v1::Corners;
inline constexpr auto CellSide = static_cast<int>(generation::CellSide);
inline constexpr auto PageSide = static_cast<int>(generation::PageSide);
inline constexpr std::array<int, 4> Offsets = {-6, -2, 2, 6};
inline constexpr std::uint64_t TapCount = Offsets.size() * Offsets.size();
inline constexpr std::uint64_t MaxMaterialSum = 31 * generation::PageTexels;
inline constexpr std::uint64_t Denominator = TapCount * MaxMaterialSum * generation::WeightDenominator;
static_assert(Denominator <= UINT64_MAX / 65536u);

using CountryPalette = std::array<std::array<std::array<std::uint32_t, 3>, generation::AltitudeCount>,
                                  generation::CountryCount>;
using Neighbors = std::array<const Corners*, 9>;

constexpr std::size_t index(int x, int z, std::size_t stride) noexcept {
  return static_cast<std::size_t>(x) * stride + static_cast<std::size_t>(z);
}

inline bool validBlock(const BlockInput& block) noexcept {
  if (!block.corners)
    return false;
  for (const auto corner : *block.corners)
    if (corner.country() >= generation::CountryCount ||
        (corner.countryAndClear & ~(generation::CornerInput::CountryMask | generation::CornerInput::ClearTile)))
      return false;
  return true;
}

inline bool sharedCornersMatch(const Corners& a, const Corners& b, int x, int z) noexcept {
  for (int ax = (std::max)(x, 0); ax <= (std::min)(CellSide, x + CellSide); ++ax) {
    for (int az = (std::max)(z, 0); az <= (std::min)(CellSide, z + CellSide); ++az) {
      const auto ca = a[index(ax, az, generation::CornerSide)];
      const auto cb = b[index(ax - x, az - z, generation::CornerSide)];
      // ClearTile belongs to the cell beginning here. A high-edge duplicate
      // need not carry the flag of its neighbor's first owned cell.
      if (ca.height != cb.height || ca.country() != cb.country())
        return false;
    }
  }
  return true;
}

inline bool buildCountryPalette(const generation::LandInputs& land, const MaterialSums& sums,
                                CountryPalette& palette) noexcept {
  for (const auto& material : sums)
    for (const auto channel : material)
      if (channel > MaxMaterialSum)
        return false;
  for (std::size_t country = 0; country < palette.size(); ++country) {
    for (std::size_t altitude = 0; altitude < palette[country].size(); ++altitude) {
      const auto blend = land.countryMaterials[country][altitude];
      for (std::size_t channel = 0; channel < 3; ++channel)
        palette[country][altitude][channel] = sums[blend.firstMaterial][channel] * blend.firstCoefficient +
          sums[blend.secondMaterial][channel] * (generation::AltitudeDenominator - blend.firstCoefficient);
    }
  }
  return true;
}

inline bool accumulate(const Neighbors& neighbors, const generation::LandInputs& land,
                       const CountryPalette& palette, int x, int z,
                       std::array<std::uint64_t, 3>& rgb) noexcept {
  const auto pageX = x < 0 ? -1 : x >= PageSide ? 1 : 0;
  const auto pageZ = z < 0 ? -1 : z >= PageSide ? 1 : 0;
  const auto* page = neighbors[index(pageX + 1, pageZ + 1, 3)];
  if (!page)
    return false;
  x -= pageX * PageSide;
  z -= pageZ * PageSide;
  constexpr auto cellSamples = static_cast<int>(generation::SamplesPerCell);
  const auto corner = index(x / cellSamples, z / cellSamples, generation::CornerSide);
  const std::array<generation::CornerInput, 4> corners = {
    (*page)[corner], (*page)[corner + 1],
    (*page)[corner + generation::CornerSide + 1], (*page)[corner + generation::CornerSide],
  };
  if (corners[0].clearsTile())
    return false;

  const auto& kernel = land.countryKernel[index(x % cellSamples, z % cellSamples, cellSamples)];
  std::uint32_t height = 0;
  for (std::size_t i = 0; i < corners.size(); ++i)
    height += corners[i].height * kernel[i];
  if (height < generation::AltitudeDenominator)
    return false;
  const auto altitude = (std::min)(static_cast<std::size_t>(height >> 8) +
    land.altitudeNoise[index(x, z, PageSide)], generation::AltitudeCount - 1);

  for (std::size_t i = 0; i < corners.size(); ++i) {
    const auto& color = palette[corners[i].country()][altitude];
    for (std::size_t channel = 0; channel < rgb.size(); ++channel)
      rgb[channel] += std::uint64_t{color[channel]} * kernel[i];
  }
  return true;
}

inline Texel sample(const Neighbors& neighbors, const generation::LandInputs& land,
                    const CountryPalette& palette, int x, int z) noexcept {
  std::array<std::uint64_t, 3> rgb = {};
  std::uint64_t validTaps = 0;
  for (const auto dx : Offsets)
    for (const auto dz : Offsets)
      validTaps += accumulate(neighbors, land, palette, x + dx, z + dz, rgb);

  Texel texel = {};
  for (std::size_t channel = 0; channel < rgb.size(); ++channel)
    texel[channel] = static_cast<std::uint16_t>((rgb[channel] * 65535u + Denominator / 2u) / Denominator);
  texel[3] = static_cast<std::uint16_t>((validTaps * 65535u + TapCount / 2u) / TapCount);
  return texel;
}

} // namespace detail

// Inputs are owned snapshots from one verified Land1 epoch. The first P are
// drawable and the remainder only supply halo taps. No writes precede validation.
// The symmetric coarse footprint reuses the scalar country kernel, altitude
// noise and both IDs of every native altitude tuple. It replaces directional
// source-art and luminosity sampling with original per-material encoded means.
template<std::size_t N, std::size_t P>
inline bool build(const std::array<BlockInput, N>& inputs, const generation::LandInputs& land,
                  const MaterialSums& sums, PalettePages<P>& output) noexcept {
  static_assert(P && P <= N);
  if (!land.landKey || !generation::detail::validLandInputs(land))
    return false;

  std::array<detail::Neighbors, P> neighbors = {};
  for (std::size_t i = 0; i < N; ++i) {
    const auto& a = inputs[i];
    if (!detail::validBlock(a))
      return false;
    if (i < P)
      neighbors[i][4] = a.corners;
    for (std::size_t j = 0; j < i; ++j) {
      const auto& b = inputs[j];
      const auto x = std::int64_t{a.gridX} - b.gridX;
      const auto z = std::int64_t{a.gridZ} - b.gridZ;
      if (x < -1 || x > 1 || z < -1 || z > 1)
        continue;
      const auto dx = static_cast<int>(x), dz = static_cast<int>(z);
      if ((!dx && !dz) || !detail::sharedCornersMatch(*b.corners, *a.corners,
          dx * detail::CellSide, dz * detail::CellSide))
        return false;
      if (j < P)
        neighbors[j][detail::index(dx + 1, dz + 1, 3)] = a.corners;
      if (i < P)
        neighbors[i][detail::index(1 - dx, 1 - dz, 3)] = b.corners;
    }
  }

  detail::CountryPalette palette;
  if (!detail::buildCountryPalette(land, sums, palette))
    return false;
  for (std::size_t page = 0; page < P; ++page) {
    for (std::size_t x = 0; x < Side; ++x) {
      for (std::size_t z = 0; z < Side; ++z) {
        output[page][x * Side + z] = detail::sample(neighbors[page], land, palette,
          static_cast<int>(x * NativeTexelStep), static_cast<int>(z * NativeTexelStep));
      }
    }
  }
  return true;
}

} // namespace bw_native_terrain_palette_v1
