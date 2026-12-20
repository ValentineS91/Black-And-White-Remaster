#include "TerrainOriginalRouter.h"
#include <cerrno>
#include <intrin.h>
#include <immintrin.h>

namespace bw_terrain_routing {
namespace {
std::atomic<Router*> Published{nullptr};
// POD TLS only. There are no dynamic constructors or owned pixel buffers.
struct Lease {
    Router* owner;
    Adapter* adapter;
    unsigned modeStamp, routeDepth, observerDepth, suppressionDepth, bootstrapDepth;
    unsigned claimSlot, claimToken;
    bool admitted;
};
__declspec(thread) Lease State = {};
// Adapter's mode/epoch are shared across its methods. One Adapter therefore
// belongs to at most one bound thread, even though the old library's records
// themselves are TLS. Fixed claims never require heap allocation or Thread ID
// reuse assumptions. Abandoned claims remain refused until process exit.
constexpr unsigned ClaimCapacity=64;
struct Claim { Adapter* adapter; unsigned token; };
SRWLOCK ClaimsLock=SRWLOCK_INIT;
Claim Claims[ClaimCapacity]={};
unsigned NextClaim=1;

bool ReserveAdapter(Adapter& adapter,unsigned& slot,unsigned& token) noexcept {
    AcquireSRWLockExclusive(&ClaimsLock);
    unsigned freeSlot=ClaimCapacity;
    for(unsigned i=0;i<ClaimCapacity;++i) {
        if(Claims[i].adapter==&adapter) { ReleaseSRWLockExclusive(&ClaimsLock); return false; }
        if(!Claims[i].adapter && freeSlot==ClaimCapacity) freeSlot=i;
    }
    if(freeSlot==ClaimCapacity || !NextClaim) { ReleaseSRWLockExclusive(&ClaimsLock); return false; }
    slot=freeSlot; token=NextClaim++;
    Claims[slot]={&adapter,token};
    ReleaseSRWLockExclusive(&ClaimsLock); return true;
}
bool ReleaseAdapter(Adapter& adapter,unsigned slot,unsigned token) noexcept {
    AcquireSRWLockExclusive(&ClaimsLock);
    const bool owned=slot<ClaimCapacity && Claims[slot].adapter==&adapter && Claims[slot].token==token && token;
    if(owned) Claims[slot]={};
    ReleaseSRWLockExclusive(&ClaimsLock); return owned;
}

class alignas(16) PreserveFp {
    unsigned char state_[512];
public:
    __declspec(noinline) PreserveFp() noexcept {
        _fxsave(state_);
        __asm fninit
        _mm_setcsr(0x1F80);
    }
    __declspec(noinline) ~PreserveFp() noexcept { _fxrstor(state_); }
};
class PreserveErrors {
    DWORD error_;
    int errno_;
public:
    PreserveErrors() noexcept : error_(GetLastError()), errno_(errno) {}
    ~PreserveErrors() noexcept { errno=errno_; SetLastError(error_); }
};
Router& Current() noexcept {
    auto* p=Published.load(std::memory_order_acquire);
    if(!p) __fastfail(FAST_FAIL_INVALID_ARG);
    return *p;
}
bool Bound(const Router& r) noexcept { return State.owner==&r && State.adapter; }
void Synchronize(Router& r) noexcept {
    if(!Bound(r)) return;
    const auto stamp=r.ModeStamp();
    if(stamp!=State.modeStamp) {
        const bool enabled=(stamp&1) && State.admitted && !State.suppressionDepth;
        State.adapter->SetMode(enabled?AttachmentMode::ObservedResourcesOnly:AttachmentMode::LateOrMissedFailClosed);
        State.modeStamp=stamp;
    }
}
// Only instrumentation is inside FP/error guards. Never guard across original.
class RouteFrame {
    Router& router_;
    bool dispatch_=false, suppressed_=false, bootstrap_=false, returned_=false;
    std::uint32_t producerTicket_=0;
    unsigned producerModeStamp_=0;
    bool producerSucceeded_=false;
public:
    RouteFrame(Router& r,const EntryView& view) : router_(r) {
        PreserveFp fp; PreserveErrors errors;
        ++State.routeDepth;
        Synchronize(r);
        const bool eligible=(r.ModeStamp()&1) && !State.observerDepth && !State.suppressionDepth && State.routeDepth<=16;
        bool accepted=eligible && (view.kind==EntryKind::Bootstrap || (Bound(r) && State.admitted));
        if(accepted && view.kind==EntryKind::Bootstrap) {
            accepted=!State.bootstrapDepth;
            if(accepted) { ++State.bootstrapDepth; bootstrap_=true; }
        }
        const bool attempted=accepted;
        if(accepted) {
            ++State.observerDepth;
            try {
                if(r.Observations().admit) accepted=r.Observations().admit(r.Observations().context,view);
                if(accepted && view.kind==EntryKind::Bootstrap && r.Observations().bootstrap)
                    accepted=r.Observations().bootstrap(r.Observations().context);
                if(accepted && view.kind==EntryKind::Producer &&
                    r.Observations().captureProducer && r.Observations().finishProducer) {
                    producerModeStamp_=r.ModeStamp();
                    producerTicket_=r.Observations().captureProducer(r.Observations().context,view);
                }
            } catch(...) { accepted=false; }
            --State.observerDepth;
        }
        // A setup/admission callback may revoke the mode. Recheck before using
        // adapter entries; global cancellation is still observed per ingress.
        Synchronize(r);
        accepted=accepted && (r.ModeStamp()&1) && !State.suppressionDepth;
        // A bootstrap callback may have acquired its first lease. Failure must
        // not accidentally authorize that lease for later calls.
        if(view.kind==EntryKind::Bootstrap && attempted && !accepted && Bound(r)) State.admitted=false;
        dispatch_=accepted && Bound(r) && State.admitted;
        if(!accepted && Bound(r)) {
            suppressed_=true;
            if(!State.suppressionDepth++)
                State.adapter->SetMode(AttachmentMode::LateOrMissedFailClosed);
        }
    }
    ~RouteFrame() noexcept {
        PreserveFp fp; PreserveErrors errors;
        if(producerTicket_) {
            const auto& hooks=router_.Observations();
            hooks.finishProducer(hooks.context,producerTicket_,
                returned_ && producerSucceeded_ && dispatch_ && router_.ModeStamp()==producerModeStamp_);
        }
        if(!returned_ && Bound(router_)) {
            // An original may have partially written before throwing. Never
            // leave a previous completed-lock candidate authoritative.
            State.adapter->SetMode(AttachmentMode::LateOrMissedFailClosed);
            if(!State.suppressionDepth && State.admitted && (router_.ModeStamp()&1))
                State.adapter->SetMode(AttachmentMode::ObservedResourcesOnly);
        }
        if(suppressed_) {
            --State.suppressionDepth;
            if(!State.suppressionDepth && Bound(router_)) {
                State.modeStamp=router_.ModeStamp();
                const bool enable=(State.modeStamp&1) && State.admitted;
                State.adapter->SetMode(enable?AttachmentMode::ObservedResourcesOnly:AttachmentMode::LateOrMissedFailClosed);
            }
        }
        if(bootstrap_) --State.bootstrapDepth;
        --State.routeDepth;
    }
    bool Dispatch() const noexcept { return dispatch_; }
    void Returned() noexcept { returned_=true; }
    void ProducerReturned(int result) noexcept { producerSucceeded_=result>0; Returned(); }
};
} // namespace

Router::Router(OriginalTargets targets,Hooks hooks) noexcept : originals_(targets),hooks_(hooks) {}
bool Router::Valid() const noexcept { return originals_.producer && originals_.step && originals_.initializer; }
unsigned Router::ModeStamp() const noexcept { return mode_.load(std::memory_order_acquire); }
void Router::SetObservationEnabled(bool enabled) noexcept {
    PreserveFp fp; PreserveErrors errors;
    auto before=mode_.load();
    for(;;) {
        // Saturation is permanent refusal, avoiding old revision reuse.
        const unsigned after=before>=0xFFFFFFFCu?0xFFFFFFFEu:((before+2)&~1u)|(enabled?1u:0u);
        if(mode_.compare_exchange_weak(before,after)) break;
    }
    if(Bound(*this)) Synchronize(*this);
}
bool Router::BindCurrentThread(Adapter& adapter,LockSurfaceFn lock,UnlockFn unlock) noexcept {
    PreserveFp fp; PreserveErrors errors;
    if(Published.load()!=this || !lock || !unlock || State.owner || State.suppressionDepth) return false;
    // Bootstrap may supply the first binding during its guarded setup callback.
    const bool bootstrapSetup=State.routeDepth==1 && State.bootstrapDepth==1 && State.observerDepth==1;
    if((State.routeDepth || State.observerDepth) && !bootstrapSetup) return false;
    unsigned slot=0,token=0;
    if(!ReserveAdapter(adapter,slot,token)) return false;
    // Registry locks never span adapter/host/original calls.
    if(!BindThreadForOfflineCalls({&adapter,originals_.producer,originals_.step,lock,unlock})) {
        (void)ReleaseAdapter(adapter,slot,token); return false;
    }
    State.owner=this; State.adapter=&adapter; State.admitted=true; State.modeStamp=mode_.load();
    State.claimSlot=slot; State.claimToken=token;
    adapter.SetMode((State.modeStamp&1)?AttachmentMode::ObservedResourcesOnly:AttachmentMode::LateOrMissedFailClosed);
    return true;
}
bool Router::UnbindCurrentThread() noexcept {
    PreserveFp fp; PreserveErrors errors;
    if(!Bound(*this) || State.routeDepth || State.observerDepth || State.suppressionDepth || State.bootstrapDepth) return false;
    if(!UnbindThreadForOfflineCalls()) return false;
    auto* adapter=State.adapter; const auto slot=State.claimSlot,token=State.claimToken;
    State={}; return ReleaseAdapter(*adapter,slot,token);
}
bool Router::CurrentThreadBound() const noexcept { return Bound(*this) && State.admitted; }
unsigned Router::CurrentRouteDepth() const noexcept { return State.routeDepth; }
bool PublishOnce(Router& r) noexcept {
    if(!r.Valid()) return false;
    int cpu[4]; __cpuid(cpu,1);
    if(!(cpu[3]&(1<<24)) || !IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)) return false;
    Router* expected=nullptr;
    return Published.compare_exchange_strong(expected,&r,std::memory_order_release,std::memory_order_relaxed);
}
extern "C" int __fastcall RoutingProducer(std::uint16_t* p,std::int32_t pitch,std::uint32_t block) {
    Router& r=Current();
    RouteFrame scope(r,{EntryKind::Producer,p,pitch,block,nullptr});
    const auto result=scope.Dispatch()?BoundaryProducer(p,pitch,block):r.Originals().producer(p,pitch,block);
    scope.ProducerReturned(result); return result;
}
extern "C" std::uint32_t __fastcall RoutingStepPriority(void* job,void* edx) {
    Router& r=Current();
    RouteFrame scope(r,{EntryKind::StepPriority,nullptr,0,0,job});
    const auto result=scope.Dispatch()?BoundaryStepPriority(job,edx):r.Originals().step(job);
    scope.Returned(); return result;
}
extern "C" std::uint32_t __fastcall RoutingStepLoop(void* job,void* edx) {
    Router& r=Current();
    RouteFrame scope(r,{EntryKind::StepLoop,nullptr,0,0,job});
    const auto result=scope.Dispatch()?BoundaryStepLoop(job,edx):r.Originals().step(job);
    scope.Returned(); return result;
}
extern "C" std::uint32_t __cdecl RoutingBootstrap() {
    Router& r=Current();
    RouteFrame scope(r,{EntryKind::Bootstrap,nullptr,0,0,nullptr});
    const auto result=r.Originals().initializer(); scope.Returned(); return result;
}
} // namespace bw_terrain_routing
