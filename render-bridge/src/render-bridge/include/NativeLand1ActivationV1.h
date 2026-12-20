#pragma once

#include <bcrypt.h>
#include "CombinedLand1PinsV1.h"
#include "SynchronousGenerationJoinV1.h"

namespace bw_primary_generation_v1 {

// Read-only proof of the exact Land1 data copied by 0x8015D0. The existing
// producer observer owns this check. The generated DD7 page is never read.
class NativeLand1Activation {
public:
  bool read(ReadNativeMetadata read, LandInputs& out, bool& changed) noexcept {
    std::uint32_t blockCount = 0, metadataOnly = 0;
    std::array<std::uint32_t, CountryCount> countries = {};
    std::array<std::uint32_t, MaterialCount> materials = {};
    std::array<std::uint32_t, 2> noise = {};
    if (!read || !read(0xE9CD70, &blockCount, sizeof(blockCount)) || blockCount != Land1BlockCount ||
        !read(0xE9CD90, &metadataOnly, sizeof(metadataOnly)) || metadataOnly ||
        !read(0xFA75C0, countries.data(), sizeof(countries)) ||
        !read(0xFA74F8, materials.data(), sizeof(materials)) ||
        !read(0xFA7694, noise.data(), sizeof(noise)))
      return false;

    Sha256 digest;
    if (!digest.open() || !readAndHash(read, 0xE9C964, 1024, digest))
      return false;
    for (std::size_t country = 0; country < CountryCount; ++country) {
      if (!readAndHash(read, countries[country], 3076, digest))
        return false;
      for (std::size_t altitude = 0; altitude < AltitudeCount; ++altitude) {
        const auto* tuple = bytes_.data() + 4 + altitude * 12;
        staging_.countryMaterials[country][altitude] = {word(tuple), word(tuple+4), word(tuple+8)};
      }
    }
    for (auto material : materials) {
      if (!readAndHash(read, material, 131074, digest))
        return false;
    }
    if (!readAndHash(read, noise[0], PageTexels, digest))
      return false;
    std::memcpy(staging_.altitudeNoise.data(), bytes_.data(), PageTexels);
    if (!readAndHash(read, noise[1], PageTexels, digest) || !digest.matchesLand1() ||
        !read(0xE3A3E0, staging_.countryKernel.data(), sizeof(staging_.countryKernel)) ||
        !detail::validLandInputs(staging_))
      return false;
    staging_.landKey = Land1Key;
    changed = out.landKey != staging_.landKey || out.countryKernel != staging_.countryKernel;
    out = staging_;
    return true;
  }

private:
  class Sha256 {
  public:
    ~Sha256() {
      if (hash_) BCryptDestroyHash(hash_);
      if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    bool open() noexcept {
      return BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
        BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    bool add(std::uint8_t* bytes, unsigned size) noexcept {
      return BCryptHashData(hash_, bytes, size, 0) >= 0;
    }
    bool matchesLand1() noexcept {
      unsigned char actual[32];
      return BCryptFinishHash(hash_, actual, sizeof(actual), 0) >= 0 &&
        std::memcmp(actual, Land1LoadedDataDigest, sizeof(actual)) == 0;
    }
  private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
  };

  bool readAndHash(ReadNativeMetadata read, std::uintptr_t address, unsigned size, Sha256& digest) noexcept {
    return address && !(address & 3u) && size <= bytes_.size() &&
      read(address, bytes_.data(), size) && digest.add(bytes_.data(), size);
  }

  static std::uint32_t word(const std::uint8_t* bytes) noexcept {
    std::uint32_t result;
    std::memcpy(&result, bytes, sizeof(result));
    return result;
  }

  LandInputs staging_ = {};
  std::array<std::uint8_t, 131074> bytes_ = {};
};

} // namespace bw_primary_generation_v1
