#pragma once

// Inert source prototype. No hooks, native detours, DllMain or installation.
// The standard COM forwarding helpers are not drop-in vtable replacements.
#ifndef DIRECT3D_VERSION
#define DIRECT3D_VERSION 0x0700
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace bw_terrain_provenance {

struct ResourceToken {
    std::uintptr_t surface7 = 0;
    std::uint64_t lifetime = 0; // Only assigned after observed successful creation.
    std::uint64_t writeEpoch = 0; // Invalidates snapshots across observed writes.
};

enum class CompletionBoundary {
    SynchronousAfterPostprocess,
    QueuedStep16AfterPostprocessBeforeUnlock
};

struct CompletionAttribution {
    // Supplied only by a future independently verified native adapter.
    // These fields are logged as adapter-supplied facts, never dereferenced here.
    CompletionBoundary boundary = CompletionBoundary::SynchronousAfterPostprocess;
    std::uint64_t completionCookie = 0; // Unique per completed generation, not a pointer.
    std::uint32_t blockIndex = 0;
    std::uintptr_t nativeBlock = 0;
    std::uintptr_t nativeJob = 0;
    std::uintptr_t producerAddress = 0;
    std::uint32_t nativeStep = 0;
    // Both native producer paths complete into a locked staging surface.
    // Final destination attribution requires a separately observed upload.
    ResourceToken staging;
    ResourceToken destination; // Adapter-supplied context; never linked directly here.
};

struct OwnedArgb4444Snapshot {
    // Owned immutable copy made while a future adapter has proved native lock
    // ownership and completion. No live native pointer is accepted or read here.
    std::vector<unsigned char> bytes;
    std::size_t pitchBytes = 0;
    DWORD width = 0;
    DWORD height = 0;
    DDPIXELFORMAT format = {};
};

struct Fingerprint {
    bool valid = false;
    char rgbaSha256[65] = {};
    char alphaSha256[65] = {};
    std::size_t canonicalBytes = 0;
};

struct Limits {
    unsigned metadataDescriptions = 1024;
    unsigned events = 4096;
    unsigned completedFingerprints = 8;
    unsigned fingerprintBlockIndex = 8; // Land1 B8EA target;0 means any block.
};

// Pure canonicalization/hash of an owned snapshot; no COM calls or game memory.
// Only tightly validated128²/256² straight-alpha ARGB4444 pages are accepted.
bool FingerprintOwned4444(const OwnedArgb4444Snapshot&, Fingerprint&) noexcept;

class Observer {
public:
    Observer() noexcept;
    Observer(const Observer&) = delete;
    Observer& operator=(const Observer&) = delete;

    // Caller owns the FILE and keeps it open. Call outside loader lock, once,
    // before forwarding observations.
    // This independently hashes the current executable and accepts only the
    // pinned Classic89d2 or Lab a770 images. It installs nothing.
    bool Initialize(FILE* callerOwnedLog, Limits limits = {}) noexcept;
    void Summarize() noexcept;
    void SetBridgeFrame(DWORD frame) noexcept; // Host's existing diagnostic counter.

    ResourceToken Lookup(IDirectDrawSurface7*) noexcept;
    void Created(IDirectDrawSurface7*, HRESULT originalResult) noexcept;
    void Released(ResourceToken, ULONG originalRefCount) noexcept;
    void InvalidateForWrite(ResourceToken) noexcept;
    void Bound(DWORD stage, IDirectDrawSurface7*, HRESULT originalResult) noexcept;
    void Uploaded(IDirectDrawSurface7* destination, RECT* destinationRect,
                  IDirectDrawSurface7* source, RECT* sourceRect,
                  DWORD flags, DDBLTFX* effects, HRESULT originalResult,
                  ResourceToken sourceBeforeCall, ResourceToken destinationBeforeCall) noexcept;

    // Intentionally not wired to a native callback. Does not establish the
    // caller's ABI or lock/completion facts. Rejects missing/untracked identity,
    // duplicate cookies, unverified producer addresses and incomplete steps.
    void Completed(const CompletionAttribution&, const OwnedArgb4444Snapshot&) noexcept;
    bool WantsCompletedSnapshot(std::uint32_t blockIndex) noexcept;

private:
    struct Resource {
        ResourceToken token;
        bool active = false;
        bool described = false;
        bool descriptorValid = false;
        DDSURFACEDESC2 descriptor = {};
        std::uint64_t generation = 0;
        std::uint32_t blockIndex = 0;
    };
    Resource* FindPointer(std::uintptr_t) noexcept; // Lock held by caller.
    Resource* FindToken(ResourceToken) noexcept;  // Lock held by caller.
    bool EventAvailable() noexcept;              // Lock held by caller.
    void Describe(IDirectDrawSurface7*) noexcept;
    SRWLOCK lock_;
    FILE* log_ = nullptr;
    Limits limits_;
    Resource resources_[1024] = {};
    std::uintptr_t unknownDescriptions_[128] = {};
    unsigned unknownDescriptionCount_ = 0;
    std::uint64_t completionCookies_[64] = {};
    unsigned completionCookieCount_ = 0;
    std::uint64_t nextLifetime_ = 1;
    std::uint64_t nextGeneration_ = 1;
    unsigned descriptions_ = 0;
    unsigned events_ = 0;
    unsigned fingerprints_ = 0;
    unsigned refusedCompletions_ = 0;
    unsigned droppedEvents_ = 0;
    unsigned resourceOverflow_ = 0;
    unsigned unobservedFinalReleases_ = 0;
    DWORD bridgeFrame_ = 0;
    struct Binding {
        std::uintptr_t pointer = 0;
        std::uint64_t lifetime = 0;
        std::uint64_t generation = 0;
        HRESULT result = E_PENDING;
        bool seen = false;
    } bindings_[8] = {};
};

using CreateSurfaceFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDraw7*, DDSURFACEDESC2*, IDirectDrawSurface7**, IUnknown*);
using SetTextureFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*, DWORD, IDirectDrawSurface7*);
using BltFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, RECT*, IDirectDrawSurface7*, RECT*, DWORD, DDBLTFX*);
using ReleaseSurfaceFn = ULONG (STDMETHODCALLTYPE*)(IDirectDrawSurface7*);
using LockSurfaceFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, RECT*, DDSURFACEDESC2*, DWORD, HANDLE);

// A future host supplies an already validated original COM method. Each helper
// calls it exactly once with exactly the original arguments and returns its
// result. Observation happens afterward; GetLastError is restored. No arbitrary
// function pointer, vtable index or executable address is discovered/installed.
HRESULT ForwardCreateSurface(Observer&, CreateSurfaceFn original, IDirectDraw7*, DDSURFACEDESC2*, IDirectDrawSurface7**, IUnknown*);
HRESULT ForwardSetTexture(Observer&, SetTextureFn original, IDirect3DDevice7*, DWORD, IDirectDrawSurface7*);
HRESULT ForwardBlt(Observer&, BltFn original, IDirectDrawSurface7*, RECT*, IDirectDrawSurface7*, RECT*, DWORD, DDBLTFX*);
ULONG ForwardRelease(Observer&, ReleaseSurfaceFn original, IDirectDrawSurface7*);
HRESULT ForwardLock(Observer&, LockSurfaceFn original, IDirectDrawSurface7*, RECT*, DDSURFACEDESC2*, DWORD, HANDLE);

} // namespace bw_terrain_provenance
