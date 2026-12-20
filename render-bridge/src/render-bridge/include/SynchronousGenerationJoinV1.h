#pragma once

#include "Land1ScalarWeightsV1.h"
#include "TerrainOriginalRouter.h"
#include "PrimaryTerrainContextV2.h"

namespace bw_primary_generation_v1 {

using bw_terrain_boundary::LockedPage;
using bw_terrain_boundary::ProducerIdentity;
using bw_terrain_boundary::UnlockSite;
using bw_terrain_provenance::ResourceToken;
using bw_terrain_routing::EntryKind;
using bw_terrain_routing::EntryView;

using CornerSnapshot = decltype(Recipe::corners);
using ReadNativeMetadata = bool (*)(std::uintptr_t, void*, unsigned) noexcept;

// From the host's current stage-zero ledger and the exact wrapper accessor.
// The caller must hold the surface and backend through the lookup or draw.
struct StageZeroIdentity {
  std::uintptr_t device7;
  ResourceToken surface;
  std::uintptr_t backendTexture9;
  std::uintptr_t canonicalBlock;
  std::uintptr_t nativeTexture;
};

// Construct under the host state lock from live records for each lookup.
// These facts must be re-read after baking or registering a weight page.
struct CurrentStageZeroProof {
  StageZeroIdentity held;
  std::uint64_t uploadedGeneration;
  bool hostReady;
  bool deviceTrusted;
  bool surfaceTrusted;
  bool nativeIdentityCurrent;
};

namespace detail {

constexpr bool validToken(ResourceToken token) noexcept {
  return token.surface7 && token.lifetime && token.writeEpoch;
}

constexpr bool sameToken(ResourceToken a, ResourceToken b) noexcept {
  return validToken(a) && a.surface7 == b.surface7 && a.lifetime == b.lifetime &&
         a.writeEpoch == b.writeEpoch;
}

constexpr bool sameGeneration(GenerationIdentity a, GenerationIdentity b) noexcept {
  return a.landKey == b.landKey && a.generation == b.generation &&
         a.recipeId == b.recipeId && a.blockIndex == b.blockIndex;
}

constexpr bool scalarProducer(const ProducerIdentity& identity) noexcept {
  return identity.nativeAssociationVerified && identity.blockIndex == Block36 &&
         identity.nativeBlock && identity.producerAddress == 0x873700u;
}

constexpr bool exact256Lock(const LockedPage& page, const void* data, std::int32_t pitchPixels) noexcept {
  return validToken(page.token) && data && page.data == data && page.width == PageSide &&
         page.height == PageSide && pitchPixels >= static_cast<std::int32_t>(PageSide) &&
         pitchPixels <= 2048 && page.pitchBytes == pitchPixels * 2;
}

constexpr bool sameCorners(const CornerSnapshot& a, const CornerSnapshot& b) noexcept {
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (a[i].height != b[i].height || a[i].countryAndClear != b[i].countryAndClear)
      return false;
  }
  return true;
}

// The existing host owns the verified image and supplies its bounded reader.
// Read block metadata only. The producer's mapped page is never dereferenced.
inline bool readScalarCorners(ReadNativeMetadata read, const ProducerIdentity& identity,
                              CornerSnapshot& result) noexcept {
  constexpr unsigned BlockIndexOffset = 0x908;
  constexpr unsigned CornerBytes = 8;
  static_assert(BlockIndexOffset == CornerSide * CornerSide * CornerBytes);
  std::uint32_t halfResolution = 0;
  std::uint32_t accelerated = 0;
  std::array<std::uint8_t, BlockIndexOffset + 4> block = {};
  if (!read || !scalarProducer(identity) || (identity.nativeBlock & 3u) ||
      identity.nativeBlock > UINTPTR_MAX - block.size() ||
      !read(0xEDD470u, &halfResolution, sizeof(halfResolution)) || halfResolution ||
      !read(0xEA9EB4u, &accelerated, sizeof(accelerated)) || accelerated ||
      !read(identity.nativeBlock, block.data(), static_cast<unsigned>(block.size())))
    return false;

  const auto* index = block.data() + BlockIndexOffset;
  if (index[0] != Block36 || index[1] || index[2] || index[3])
    return false;
  CornerSnapshot owned = {};
  for (std::size_t i = 0; i < owned.size(); ++i) {
    const auto* native = block.data() + i * CornerBytes;
    const auto flags = static_cast<std::uint16_t>(native[6] | (native[7] << 8));
    owned[i] = CornerInput::fromNative(native[4], flags);
    if (owned[i].country() >= CountryCount)
      return false;
  }
  result = owned;
  return true;
}

} // namespace detail

// A single-block sidecar. Serialize state access in the existing host. It
// reuses that host's resource lifetimes, write epochs, and generation sequence.
class SynchronousGenerationJoin {
public:
  constexpr SynchronousGenerationJoin() noexcept = default;
  SynchronousGenerationJoin(const SynchronousGenerationJoin&) = delete;
  SynchronousGenerationJoin& operator=(const SynchronousGenerationJoin&) = delete;

  // The host has admitted this exact producer and matched the active lock
  // before calling the original. Land identity comes from verified activation.
  constexpr std::uint32_t capture(const EntryView& entry, const ProducerIdentity& identity,
                                  std::uintptr_t nativeTexture, const LockedPage& lock,
                                  std::uint64_t landKey, const CornerSnapshot& corners) noexcept {
    if (entry.kind != EntryKind::Producer || entry.blockIndex != Block36 ||
        !detail::exact256Lock(lock, entry.data, entry.pitchPixels))
      return 0;
    return stageRecipe(identity, nativeTexture, lock, landKey, corners);
  }

  // The host has separately proved every queued row and the exact final lock.
  constexpr std::uint32_t prepareQueuedUnlock(const ProducerIdentity& identity, std::uintptr_t nativeTexture,
                                               const LockedPage& lock, std::uint64_t landKey,
                                               const CornerSnapshot& corners) noexcept {
    if (!detail::exact256Lock(lock, lock.data, lock.pitchBytes / 2))
      return 0;
    const auto recipeId = stageRecipe(identity, nativeTexture, lock, landKey, corners);
    if (recipeId)
      pending_.prepared = true;
    return recipeId;
  }

private:
  constexpr std::uint32_t stageRecipe(const ProducerIdentity& identity, std::uintptr_t nativeTexture,
                                     const LockedPage& lock, std::uint64_t landKey,
                                     const CornerSnapshot& corners) noexcept {
    pending_ = {};
    if (!nextRecipeId_ || !landKey || !nativeTexture || !detail::scalarProducer(identity))
      return 0;
    for (const auto& corner : corners) {
      if (corner.country() >= CountryCount ||
          corner.countryAndClear & ~(CornerInput::CountryMask | CornerInput::ClearTile))
        return 0;
    }
    const auto recipeId = nextRecipeId_++;
    pending_ = {{{landKey, 0, recipeId, Block36}, ProducerPath::Scalar256, corners}, lock.token,
                lock.data, lock.pitchBytes / 2, identity.nativeBlock, nativeTexture, false};
    return recipeId;
  }

public:
  constexpr void cancel(std::uint32_t recipeId) noexcept {
    if (recipeId && pending_.recipe.identity.recipeId == recipeId)
      pending_ = {};
  }

  constexpr void cancelPending() noexcept { pending_ = {}; }

  // The retained Adapter has observed a successful original Producer and
  // selected this same lock in its synchronous BeforeUnlock path.
  constexpr bool prepareUnlock(std::uint32_t recipeId, UnlockSite site, const LockedPage& lock,
                               const ProducerIdentity& identity, std::uintptr_t nativeTexture,
                               const CornerSnapshot& currentCorners) noexcept {
    if (!recipeId || pending_.recipe.identity.recipeId != recipeId)
      return false;
    if (site != UnlockSite::Synchronous || pending_.prepared || !pending_.data ||
        !detail::sameToken(pending_.staging, lock.token) ||
        !detail::exact256Lock(lock, pending_.data, pending_.pitchPixels) ||
        !detail::scalarProducer(identity) || pending_.nativeBlock != identity.nativeBlock ||
        pending_.nativeTexture != nativeTexture || !detail::sameCorners(pending_.recipe.corners, currentCorners)) {
      cancel(recipeId);
      return false;
    }
    pending_.prepared = true;
    return true;
  }

  // Supply the retained host's assigned generation only from its positive
  // UnlockReturned branch. Supply zero on a failed/unqualified completion.
  constexpr bool finishUnlock(std::uint32_t recipeId, ResourceToken staging,
                              HRESULT originalResult, std::uint64_t generation) noexcept {
    if (!recipeId || pending_.recipe.identity.recipeId != recipeId)
      return false;
    if (!pending_.prepared || !pending_.data || originalResult < 0 || !generation ||
        !detail::sameToken(pending_.staging, staging)) {
      cancel(recipeId);
      return false;
    }
    pending_.data = nullptr;
    pending_.pitchPixels = 0;
    pending_.prepared = false;
    pending_.recipe.identity.generation = generation;
    return true;
  }

  // Invoke only inside the retained BltAt positive join, after successful
  // whole-page upload and unchanged source/destination write tokens.
  constexpr bool verifiedUpload(ResourceToken staging, ResourceToken destination,
                                std::uint64_t generation) noexcept {
    if (!generation || generation != pending_.recipe.identity.generation ||
        !detail::sameToken(pending_.staging, staging) || !detail::validToken(destination) ||
        destination.surface7 == staging.surface7)
      return false;
    uploaded_ = {pending_.recipe, destination, pending_.nativeBlock, pending_.nativeTexture};
    return true;
  }

  // Call for every successful stage-zero SetTexture, including null and
  // unqualified binds. A failed native call leaves the old binding in place.
  constexpr void setTexture(DWORD stage, HRESULT originalResult, const StageZeroIdentity& binding,
                            std::uint64_t verifiedGeneration) noexcept {
    if (stage || originalResult < 0)
      return;
    bound_ = {};
    if (verifiedGeneration && verifiedGeneration == uploaded_.recipe.identity.generation &&
        binding.device7 && binding.backendTexture9 && binding.canonicalBlock == uploaded_.nativeBlock &&
        binding.nativeTexture == uploaded_.nativeTexture &&
        detail::sameToken(uploaded_.destination, binding.surface))
      bound_ = {uploaded_, binding.device7, binding.backendTexture9};
  }

  // Forward the existing host's invalidations even when no new recipe is
  // captured. Receiver reuse invalidates older tokens with the same address.
  constexpr void invalidate(std::uintptr_t surface) noexcept {
    if (!surface)
      return;
    if (pending_.staging.surface7 == surface)
      pending_ = {};
    if (uploaded_.destination.surface7 == surface)
      uploaded_ = {};
    if (bound_.upload.destination.surface7 == surface)
      bound_ = {};
  }

  constexpr void revoke() noexcept {
    pending_ = {};
    uploaded_ = {};
    bound_ = {};
  }

  constexpr bool readyRecipe(const CurrentStageZeroProof& current, Recipe& owned) const noexcept {
    if (!matchesHeld(current))
      return false;
    owned = bound_.upload.recipe;
    return true;
  }

  // The caller supplies the independently registered renderer page identity.
  // A pending bake or a stale registration must never set GenerationLinked.
  bool linkRegistered(const CurrentStageZeroProof& current, GenerationIdentity registered,
                      bw_primary_terrain_v2::Context& draw) const noexcept {
    using namespace bw_primary_terrain_v2;
    if (!matchesHeld(current) || !detail::sameGeneration(bound_.upload.recipe.identity, registered) ||
        draw.blockIndex != registered.blockIndex || !AdmittedContext(draw) || (draw.flags & GenerationLinked))
      return false;
    draw.landKey = registered.landKey;
    draw.generation = registered.generation;
    draw.recipeId = registered.recipeId;
    draw.flags |= GenerationLinked;
    return true;
  }

private:
  struct Pending {
    Recipe recipe;
    ResourceToken staging;
    const void* data;
    std::int32_t pitchPixels;
    std::uintptr_t nativeBlock;
    std::uintptr_t nativeTexture;
    bool prepared;
  };
  struct Upload {
    Recipe recipe;
    ResourceToken destination;
    std::uintptr_t nativeBlock;
    std::uintptr_t nativeTexture;
  };
  struct Bound {
    Upload upload;
    std::uintptr_t device7;
    std::uintptr_t backendTexture9;
  };
  constexpr bool matchesHeld(const CurrentStageZeroProof& current) const noexcept {
    const auto& held = current.held;
    return current.hostReady && current.deviceTrusted && current.surfaceTrusted && current.nativeIdentityCurrent &&
           current.uploadedGeneration && current.uploadedGeneration == bound_.upload.recipe.identity.generation &&
           held.device7 == bound_.device7 &&
           held.backendTexture9 == bound_.backendTexture9 &&
           held.canonicalBlock == bound_.upload.nativeBlock &&
           held.nativeTexture == bound_.upload.nativeTexture &&
           detail::sameToken(bound_.upload.destination, held.surface);
  }

  Pending pending_ = {};
  Upload uploaded_ = {};
  Bound bound_ = {};
  std::uint32_t nextRecipeId_ = 1;
};

inline std::uint32_t captureBeforeProducer(SynchronousGenerationJoin& join, const EntryView& entry,
                                           const ProducerIdentity& identity, std::uintptr_t nativeTexture,
                                           const LockedPage& lock, std::uint64_t landKey,
                                           ReadNativeMetadata read) noexcept {
  if (entry.kind != EntryKind::Producer || entry.blockIndex != Block36)
    return 0;
  CornerSnapshot owned;
  if (!detail::exact256Lock(lock, entry.data, entry.pitchPixels) ||
      !detail::readScalarCorners(read, identity, owned)) {
    join.cancelPending();
    return 0;
  }
  return join.capture(entry, identity, nativeTexture, lock, landKey, owned);
}

inline bool verifyBeforeUnlock(SynchronousGenerationJoin& join, std::uint32_t recipeId,
                                UnlockSite site, const LockedPage& lock,
                                const ProducerIdentity& identity, std::uintptr_t nativeTexture,
                                ReadNativeMetadata read) noexcept {
  CornerSnapshot current;
  if (!recipeId || site != UnlockSite::Synchronous ||
      !detail::readScalarCorners(read, identity, current)) {
    join.cancel(recipeId);
    return false;
  }
  return join.prepareUnlock(recipeId, site, lock, identity, nativeTexture, current);
}

} // namespace bw_primary_generation_v1
