#pragma once
// Private inert library: no installer, patch writes, DllMain or game dereference.
#include "../terrain-provenance-experiment/TerrainProvenanceObserver.h"
#include <atomic>

#if !defined(_M_IX86)
#error This experiment verifies x86 ABI only.
#endif

namespace bw_terrain_boundary {
using namespace bw_terrain_provenance;

enum class AttachmentMode { ObservedResourcesOnly, LateOrMissedFailClosed };
enum class UnlockSite { Other, Synchronous, Queued };
using ProducerFn = int (__fastcall*)(std::uint16_t*, std::int32_t, std::uint32_t);
// One register argument, no stack parameters; incoming native EDX is unused.
using StepFn = std::uint32_t (__fastcall*)(void*);
using UnlockFn = HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*, RECT*);

struct ResourceInfo { ResourceToken token; bool staging = false; };
struct ProducerIdentity {
    std::uint32_t blockIndex = 0;
    std::uintptr_t nativeBlock = 0;
    std::uintptr_t producerAddress = 0;
    bool nativeAssociationVerified = false;
};
struct JobView {
    void* job = nullptr;
    IDirectDrawSurface7* staging = nullptr;
    std::int32_t pitchPixels = 0;
    std::uint32_t step = 0;
    ProducerIdentity producer;
};
struct LockedPage {
    ResourceToken token;
    const void* data = nullptr;
    LONG pitchBytes = 0;
    DWORD width = 0, height = 0;
    DDPIXELFORMAT format = {};
    std::size_t requiredBytes = 0;
};

// All host methods are observations. They must not throw, invoke a native
// producer/Step, install anything, or retain a mapped data pointer past Unlock.
// A live host must independently validate native memory/interface identities.
class Host {
public:
    virtual ~Host() = default;
    virtual ResourceInfo Resource(IDirectDrawSurface7*) noexcept = 0;
    virtual void LockReturned(IDirectDrawSurface7*, DWORD flags, HRESULT) noexcept = 0;
    virtual void UnlockReturned(IDirectDrawSurface7*, HRESULT) noexcept = 0;
    virtual bool Producer(std::uint32_t block, ProducerIdentity&) noexcept = 0;
    virtual bool Job(void*, JobView&) noexcept = 0;
    virtual bool Wants(std::uint32_t block) noexcept = 0;
    virtual UnlockSite ClassifyUnlockReturn(const void*) noexcept = 0;
    // Explicit host-owned readable-copy mechanism. Adapter never dereferences
    // native data. Host must prove the original WRITEONLY mapping is readable.
    virtual bool CopyWhileLocked(const LockedPage&, OwnedArgb4444Snapshot&) noexcept = 0;
    virtual void Completed(const CompletionAttribution&, const OwnedArgb4444Snapshot&) noexcept = 0;
};

struct Guard {
    std::uint32_t rva;
    unsigned char bytes[10];
    unsigned length;
    unsigned immediateOffset; // 6 only for callback registration, otherwise0.
};
extern const Guard OriginalGuards[5];
bool MatchesOriginalGuard(const Guard&, const unsigned char*, std::size_t) noexcept;
UnlockSite ClassifyNativeUnlockReturn(std::uintptr_t address, std::uintptr_t moduleBase) noexcept;

struct Statistics { std::uint64_t locks, candidates, promoted, refused, scopeOverflows, copyAttempts; };
class Adapter {
public:
    explicit Adapter(Host&, AttachmentMode = AttachmentMode::ObservedResourcesOnly, unsigned maxCopyAttempts = 8) noexcept;
    void SetMode(AttachmentMode) noexcept;
    Statistics Stats() const noexcept;
    unsigned ActiveJobDepth() const noexcept;
    bool CurrentJob(void*&,std::uint64_t&) const noexcept;
    unsigned ActiveLockCount() const noexcept;

    // Public only for typed entry forwarding; no live installation side effects.
    void BeforeLock(IDirectDrawSurface7*) noexcept;
    void AfterLock(IDirectDrawSurface7*, RECT*, DDSURFACEDESC2*, DWORD, HANDLE, HRESULT) noexcept;
    bool FindLockedPage(const void* data, std::int32_t pitchPixels, LockedPage&) noexcept;
    void AfterProducer(std::uint16_t*, std::int32_t, std::uint32_t, int) noexcept;
    std::uint64_t PushJob(void*) noexcept;
    void PopJob(std::uint64_t, bool abandoned = false) noexcept;
    void BeforeUnlock(IDirectDrawSurface7*, RECT*, const void*, CompletionAttribution&, OwnedArgb4444Snapshot&, bool&) noexcept;
    void AfterUnlock(IDirectDrawSurface7*, HRESULT, const CompletionAttribution&, const OwnedArgb4444Snapshot&, bool) noexcept;
private:
    Host& host_;
    std::atomic<AttachmentMode> mode_;
    std::atomic<std::uint64_t> attachmentEpoch_{1};
    std::atomic<std::uint64_t> cookie_{1};
    std::atomic<std::uint64_t> locks_{0}, candidates_{0}, promoted_{0}, refused_{0}, scopeOverflows_{0};
    std::atomic<std::uint64_t> copyAttempts_{0};
    unsigned maxCopyAttempts_;
};

struct EntryBindings {
    Adapter* adapter;
    ProducerFn producer;
    StepFn step;
    LockSurfaceFn lock;
    UnlockFn unlock;
};
// Explicit per-thread binding for offline calls. Performs no native discovery,
// patching or address-based function-pointer construction. Rejects busy rebinding.
bool BindThreadForOfflineCalls(const EntryBindings&) noexcept;
bool UnbindThreadForOfflineCalls() noexcept;

extern "C" __declspec(noinline) int __fastcall BoundaryProducer(std::uint16_t*, std::int32_t, std::uint32_t);
extern "C" __declspec(noinline) std::uint32_t __fastcall BoundaryStepPriority(void*, void* ignoredEdx);
extern "C" __declspec(noinline) std::uint32_t __fastcall BoundaryStepLoop(void*, void* ignoredEdx);
extern "C" __declspec(noinline) HRESULT STDMETHODCALLTYPE BoundaryLock(IDirectDrawSurface7*, RECT*, DDSURFACEDESC2*, DWORD, HANDLE);
extern "C" __declspec(noinline) HRESULT STDMETHODCALLTYPE BoundaryUnlock(IDirectDrawSurface7*, RECT*);

} // namespace bw_terrain_boundary
