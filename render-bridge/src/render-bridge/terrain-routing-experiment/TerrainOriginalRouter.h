#pragma once
// Offline primitive. No installer, live address, COM hook or DllMain.
#include "../terrain-boundary-experiment/TerrainBoundaryAdapter.h"

namespace bw_terrain_routing {
using namespace bw_terrain_boundary;
using InitializerFn = std::uint32_t (__cdecl*)();
enum class EntryKind { Producer, StepPriority, StepLoop, Bootstrap };
struct EntryView {
    EntryKind kind;
    std::uint16_t* data;
    std::int32_t pitchPixels;
    std::uint32_t blockIndex;
    void* job;
};
struct OriginalTargets { ProducerFn producer; StepFn step; InitializerFn initializer; };
// May refuse or throw. These are added observations, never original calls.
// Reentry through Routing* is supported and forwards without observation.
// Do not independently modify the existing adapter's TLS binding.
struct Hooks {
    void* context = nullptr;
    bool (*admit)(void*, const EntryView&) = nullptr;
    bool (*bootstrap)(void*) = nullptr;
    std::uint32_t (*captureProducer)(void*, const EntryView&) noexcept = nullptr;
    void (*finishProducer)(void*, std::uint32_t ticket, bool completed) noexcept = nullptr;
};
class Router {
public:
    explicit Router(OriginalTargets targets, Hooks hooks = {}) noexcept;
    bool Valid() const noexcept;
    const OriginalTargets& Originals() const noexcept { return originals_; }
    const Hooks& Observations() const noexcept { return hooks_; }
    // Called only after publication on this CPU. Invalidates observed authority
    // at the next entry on each bound thread; no native patching occurs.
    void SetObservationEnabled(bool enabled) noexcept;
    // Exclusive Adapter claim: a second thread binding that same instance is
    // refused without modifying its shared mode/epoch. Claims are bounded64.
    // Explicit successful Unbind releases ownership; abandoned leases stay
    // claimed until process exit and must not outlive their Adapter object.
    bool BindCurrentThread(Adapter&, LockSurfaceFn, UnlockFn) noexcept;
    bool UnbindCurrentThread() noexcept;
    bool CurrentThreadBound() const noexcept;
    unsigned CurrentRouteDepth() const noexcept;
    unsigned ModeStamp() const noexcept;
private:
    const OriginalTargets originals_;
    const Hooks hooks_;
    std::atomic<unsigned> mode_{1}; // low bit enabled, remaining bits revision
};
// One successful publication per offline process; object and supplied targets
// must outlive every entry. Missing publication is a programming contract error,
// not an observer refusal. No entry may be exposed before this succeeds.
bool PublishOnce(Router&) noexcept;

extern "C" __declspec(noinline) int __fastcall RoutingProducer(std::uint16_t*, std::int32_t, std::uint32_t);
extern "C" __declspec(noinline) std::uint32_t __fastcall RoutingStepPriority(void*, void* ignoredEdx);
extern "C" __declspec(noinline) std::uint32_t __fastcall RoutingStepLoop(void*, void* ignoredEdx);
extern "C" __declspec(noinline) std::uint32_t __cdecl RoutingBootstrap();
} // namespace bw_terrain_routing
