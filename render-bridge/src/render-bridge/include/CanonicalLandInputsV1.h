#pragma once

#include <bcrypt.h>
#include <cstring>
#include "CombinedLand1PinsV1.h"
#include "SynchronousGenerationJoinV1.h"
#include "NativeTerrainPaletteV1.h"

namespace bw_canonical_terrain_mask_v1 {
namespace generation = bw_primary_generation_v1;
namespace palette = bw_native_terrain_palette_v1;

// The native draw owner serializes these reads. The first qualified refresh
// seals an owned reference against the compiled Land1 digest. Later refreshes
// byte-compare every live input against that reference and bracket the reads
// with the active allocation roots.
class CanonicalLandInputs {
public:
  CanonicalLandInputs() = default;
  CanonicalLandInputs(const CanonicalLandInputs&) = delete;
  CanonicalLandInputs& operator=(const CanonicalLandInputs&) = delete;

  bool refresh(generation::ReadNativeMetadata read, std::uint64_t& revision) noexcept {
    revision = 0;
    Roots before = {}, after = {};
    decltype(generation::LandInputs::countryKernel) kernel = {};
    if (!readRoots(read, before) || !readAggregate(read, before) ||
        !read(0xE3A3E0u, kernel.data(), sizeof(kernel)) ||
        !readRoots(read, after) || !sameRoots(before, after)) {
      invalidate();
      return false;
    }

    if (!m_hasReference) {
      if (!matchesCompiledDigest() || !decodeReference()) {
        invalidate();
        return false;
      }
    }

    const bool kernelChanged = !m_revision || kernel != m_inputs.countryKernel;
    if (kernelChanged) {
      m_inputs.countryKernel = kernel;
      if (!generation::detail::validLandInputs(m_inputs)) {
        invalidate();
        return false;
      }
    }
    m_hasReference = true;

    if (kernelChanged || !sameRoots(after, m_roots)) {
      if (m_serial == UINT64_MAX) {
        invalidate();
        return false;
      }
      m_roots = after;
      m_revision = ++m_serial;
    }
    m_inputs.landKey = generation::Land1Key;
    revision = m_revision;
    return true;
  }

  // Callers consume the pointer before the next refresh. Cached revisions
  // become unusable on any refused read, even when Land1 returns at the same
  // addresses with the same bytes.
  const generation::LandInputs* current(std::uint64_t revision) const noexcept {
    return revision && revision == m_revision ? &m_inputs : nullptr;
  }

  const palette::MaterialSums* currentPalette(std::uint64_t revision) const noexcept {
    return current(revision) ? &m_materialSums : nullptr;
  }

private:
  // Exact copied extents and order from NativeLand1ActivationV1 and the
  // 0x8015D0 loader. The digest also covers the material and second noise
  // bytes, which are required to qualify the active land.
  static constexpr unsigned LookupBytes = 1024;
  static constexpr unsigned CountryBytes = 3076;
  static constexpr unsigned MaterialBytes = 131074;
  static constexpr unsigned NoiseBytes = generation::PageTexels;
  static constexpr unsigned CountriesOffset = LookupBytes;
  static constexpr unsigned MaterialsOffset = CountriesOffset + generation::CountryCount * CountryBytes;
  static constexpr unsigned NoiseOffset = MaterialsOffset + generation::MaterialCount * MaterialBytes;
  static constexpr unsigned AggregateBytes = NoiseOffset + 2 * NoiseBytes;
  static_assert(AggregateBytes == 1997892);

  struct Roots {
    std::array<std::uint32_t, generation::CountryCount> countries;
    std::array<std::uint32_t, generation::MaterialCount> materials;
    std::array<std::uint32_t, 2> noise;
  };

  static bool readRoots(generation::ReadNativeMetadata read, Roots& roots) noexcept {
    std::uint32_t blockCount = 0, metadataOnly = 0;
    return read && read(0xE9CD70u, &blockCount, sizeof(blockCount)) &&
      blockCount == generation::Land1BlockCount &&
      read(0xE9CD90u, &metadataOnly, sizeof(metadataOnly)) && !metadataOnly &&
      read(0xFA75C0u, roots.countries.data(), sizeof(roots.countries)) &&
      read(0xFA74F8u, roots.materials.data(), sizeof(roots.materials)) &&
      read(0xFA7694u, roots.noise.data(), sizeof(roots.noise));
  }

  static bool sameRoots(const Roots& a, const Roots& b) noexcept {
    return a.countries == b.countries && a.materials == b.materials && a.noise == b.noise;
  }

  bool readChunk(generation::ReadNativeMetadata read, std::uint32_t address,
                 unsigned offset, unsigned bytes) noexcept {
    if (!address || (address & 3u) || std::uint64_t(address) + bytes > 0x100000000ull ||
        bytes > m_scratch.size() || offset > m_reference.size() ||
        bytes > m_reference.size() - offset) return false;
    auto* expected = m_reference.data() + offset;
    if (!m_hasReference) return read(address, expected, bytes);
    return read(address, m_scratch.data(), bytes) &&
      std::memcmp(m_scratch.data(), expected, bytes) == 0;
  }

  bool readAggregate(generation::ReadNativeMetadata read, const Roots& roots) noexcept {
    if (!readChunk(read, 0xE9C964u, 0, LookupBytes)) return false;
    for (unsigned i = 0; i < roots.countries.size(); ++i)
      if (!readChunk(read, roots.countries[i], CountriesOffset + i * CountryBytes, CountryBytes))
        return false;
    for (unsigned i = 0; i < roots.materials.size(); ++i)
      if (!readChunk(read, roots.materials[i], MaterialsOffset + i * MaterialBytes, MaterialBytes))
        return false;
    for (unsigned i = 0; i < roots.noise.size(); ++i)
      if (!readChunk(read, roots.noise[i], NoiseOffset + i * NoiseBytes, NoiseBytes))
        return false;
    return true;
  }

  bool matchesCompiledDigest() noexcept {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::uint8_t digest[sizeof(generation::Land1LoadedDataDigest)] = {};
    const bool match = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
      BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0 &&
      BCryptHashData(hash, m_reference.data(), AggregateBytes, 0) >= 0 &&
      BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0 &&
      std::memcmp(digest, generation::Land1LoadedDataDigest, sizeof(digest)) == 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    return match;
  }

  bool decodeReference() noexcept {
    static_assert(sizeof(generation::AltitudeBlend) == 3 * sizeof(std::uint32_t));
    static_assert(CountryBytes == sizeof(std::uint32_t) +
      generation::AltitudeCount * sizeof(generation::AltitudeBlend));
    for (unsigned i = 0; i < generation::CountryCount; ++i) {
      auto& country = m_inputs.countryMaterials[i];
      std::memcpy(country.data(), m_reference.data() + CountriesOffset + i * CountryBytes +
        sizeof(std::uint32_t), CountryBytes - sizeof(std::uint32_t));
    }
    std::memcpy(m_inputs.altitudeNoise.data(), m_reference.data() + NoiseOffset, NoiseBytes);
    static_assert(MaterialBytes == palette::MaterialRecordBytes);
    static_assert(NoiseOffset - MaterialsOffset == palette::MaterialBytes);
    return palette::deriveMaterialSums(m_reference.data() + MaterialsOffset,
      palette::MaterialBytes, m_materialSums);
  }

  void invalidate() noexcept {
    m_inputs.landKey = 0;
    m_revision = 0;
  }

  std::array<std::uint8_t, AggregateBytes> m_reference = {};
  std::array<std::uint8_t, MaterialBytes> m_scratch = {};
  generation::LandInputs m_inputs = {};
  palette::MaterialSums m_materialSums = {};
  Roots m_roots = {};
  bool m_hasReference = false;
  std::uint64_t m_serial = 0, m_revision = 0;
};

} // namespace bw_canonical_terrain_mask_v1
