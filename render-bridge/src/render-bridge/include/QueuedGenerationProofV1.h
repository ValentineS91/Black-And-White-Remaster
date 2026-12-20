#pragma once

#include "SynchronousGenerationJoinV1.h"

namespace bw_primary_generation_v1 {

struct QueuedLockIdentity {
    std::uintptr_t job;
    std::uintptr_t block;
    std::uintptr_t nativeTexture;
    ResourceToken staging;
    std::uint64_t stepScope;
    std::uint64_t landKey;
    std::uint32_t row;
    std::int32_t pitchPixels;
};

// The host supplies the retained adapter's current exact lock and Step TLS.
// No mapped data address is retained between calls or used to read pixels.
class QueuedGenerationProof {
public:
    constexpr bool beginLock(const QueuedLockIdentity& locked, const CornerSnapshot& corners) noexcept {
        const bool continued = active_.job && !stepOpen_ && locked.row == nextRow_ &&
            sameIncarnation(locked) && active_.staging.writeEpoch != UINT64_MAX &&
            locked.staging.writeEpoch == active_.staging.writeEpoch + 1 &&
            locked.stepScope != active_.stepScope && locked.pitchPixels == active_.pitchPixels &&
            detail::sameCorners(corners_, corners);
        if (!locked.job || !locked.block || !locked.nativeTexture || !detail::validToken(locked.staging) ||
            !locked.stepScope || !locked.landKey || locked.pitchPixels < static_cast<std::int32_t>(PageSide) ||
            locked.pitchPixels > 2048 || locked.row > 16 ||
            (stepOpen_ && locked.stepScope == active_.stepScope) || (locked.row && !continued)) {
            clear();
            return false;
        }
        active_ = locked;
        corners_ = corners;
        stepOpen_ = true;
        prepared_ = false;
        return true;
    }

    constexpr bool prepareUnlock(const QueuedLockIdentity& current, const CornerSnapshot& corners) noexcept {
        // 0x871E50 performs one row, or exactly all sixteen from row zero.
        // The ordinary final Step starts at sixteen and only postprocesses.
        if (!stepOpen_ || prepared_ || !sameIncarnation(current) ||
            !detail::sameToken(active_.staging, current.staging) ||
            active_.stepScope != current.stepScope || active_.pitchPixels != current.pitchPixels ||
            (current.row != active_.row && !(active_.row == 0 && current.row == 16)) ||
            !detail::sameCorners(corners_, corners)) {
            clear();
            return false;
        }
        unlockRow_ = current.row;
        prepared_ = true;
        return true;
    }

    constexpr bool finalFor(std::uintptr_t job, ResourceToken staging) const noexcept {
        return prepared_ && unlockRow_ == 16 && active_.job == job &&
            detail::sameToken(active_.staging, staging);
    }

    constexpr const CornerSnapshot& corners() const noexcept { return corners_; }

    constexpr void finishUnlock(std::uint64_t stepScope, HRESULT result) noexcept {
        if (!prepared_ || !stepScope || stepScope != active_.stepScope || result != S_OK || unlockRow_ == 16) {
            clear();
            return;
        }
        nextRow_ = unlockRow_ + 1;
        stepOpen_ = prepared_ = false;
    }

    constexpr void invalidate(std::uintptr_t surface) noexcept {
        if (active_.staging.surface7 == surface)
            clear();
    }

    constexpr void clear() noexcept {
        active_ = {};
        corners_ = {};
        nextRow_ = unlockRow_ = 0;
        stepOpen_ = prepared_ = false;
    }

private:
    constexpr bool sameIncarnation(const QueuedLockIdentity& current) const noexcept {
        return active_.job == current.job && active_.block == current.block &&
            active_.nativeTexture == current.nativeTexture && active_.landKey == current.landKey &&
            active_.staging.surface7 == current.staging.surface7 &&
            active_.staging.lifetime == current.staging.lifetime;
    }

    QueuedLockIdentity active_ = {};
    CornerSnapshot corners_ = {};
    std::uint32_t nextRow_ = 0, unlockRow_ = 0;
    bool stepOpen_ = false, prepared_ = false;
};

} // namespace bw_primary_generation_v1
