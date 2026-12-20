#include "TerrainBoundaryAdapter.h"
#include <cerrno>
#include <cstring>
#include <intrin.h>
#include <immintrin.h>
#include <limits>
#include <new>

namespace bw_terrain_boundary {
const Guard OriginalGuards[5] = {
    {0x4016E9, {0xC7,0x80,0x34,0x01,0,0,0,0x37,0x87,0}, 10, 6},
    {0x471FD1, {0xE8,0x7A,0xFE,0xFF,0xFF}, 5, 0},
    {0x471FF6, {0xE8,0x55,0xFE,0xFF,0xFF}, 5, 0},
    {0x437911, {0xE8,0xDA,0x5E,0x02,0}, 5, 0},
    {0x437923, {0xE8,0x78,0x1D,0,0}, 5, 0}
};

namespace {
constexpr unsigned LockCapacity = 32, JobCapacity = 16;
// Deliberately POD, constant-initialized TLS: no constructor/library calls on
// entry before the first FP save. Never holds a vector/mapped-pixel ownership.
struct Token { std::uintptr_t surface; std::uint64_t lifetime, epoch; };
struct Identity { std::uint32_t block; std::uintptr_t nativeBlock, producer; };
struct LockRecord {
    bool active, ready;
    Token token;
    const void* data;
    LONG pitch;
    DWORD width, height;
    DDPIXELFORMAT format;
    std::size_t required;
    Identity identity;
    std::uint64_t attachmentEpoch, serial;
};
struct JobFrame { void* job; std::uint64_t ticket; };
struct ThreadState {
    EntryBindings bindings;
    LockRecord locks[LockCapacity];
    JobFrame jobs[JobCapacity];
    unsigned depth, suppressed;
    std::uint64_t nextTicket, nextLock;
};
__declspec(thread) ThreadState State = {};

// Save actual legacy FP state, never a guessed default. Only added observer
// work is enclosed; original-native changes are not rolled back. No array
// zero-initialization or library call is allowed before FXSAVE.
class alignas(16) PreserveFp {
    unsigned char state_[512];
public:
    __declspec(noinline) PreserveFp() noexcept {
        _fxsave(state_);
        // Added helpers get empty, masked working FP state, even if native
        // state was full or contained pending exceptions. FNINIT is nonwaiting.
        __asm fninit
        _mm_setcsr(0x1F80);
    }
    __declspec(noinline) ~PreserveFp() noexcept { _fxrstor(state_); }
    PreserveFp(const PreserveFp&) = delete;
    PreserveFp& operator=(const PreserveFp&) = delete;
};
class PreserveErrors {
    DWORD error_;
    int errno_;
public:
    PreserveErrors() noexcept : error_(GetLastError()), errno_(errno) {}
    ~PreserveErrors() noexcept { errno = errno_; SetLastError(error_); }
};
bool Owner(const Adapter* p) noexcept { return State.bindings.adapter == p; }
Token Plain(ResourceToken t) noexcept { return {t.surface7,t.lifetime,t.writeEpoch}; }
ResourceToken Public(Token t) noexcept { return {t.surface,t.lifetime,t.epoch}; }
bool Same(Token a, ResourceToken b) noexcept {
    return a.surface && a.lifetime && a.epoch && a.surface==b.surface7 && a.lifetime==b.lifetime && a.epoch==b.writeEpoch;
}
bool ValidResource(ResourceInfo i, IDirectDrawSurface7* s) noexcept {
    return i.staging && i.token.surface7==reinterpret_cast<std::uintptr_t>(s) && i.token.lifetime && i.token.writeEpoch;
}
bool Format(const DDPIXELFORMAT& p) noexcept {
    return p.dwSize==sizeof(p) && p.dwFlags==(DDPF_RGB|DDPF_ALPHAPIXELS) && !p.dwFourCC && p.dwRGBBitCount==16 &&
        p.dwRBitMask==0xF00 && p.dwGBitMask==0xF0 && p.dwBBitMask==0xF && p.dwRGBAlphaBitMask==0xF000;
}
bool Descriptor(const DDSURFACEDESC2& d, std::size_t& required) noexcept {
    constexpr DWORD flags = DDSD_WIDTH|DDSD_HEIGHT|DDSD_PITCH|DDSD_PIXELFORMAT;
    if(d.dwSize!=sizeof(d) || (d.dwFlags&flags)!=flags || !d.lpSurface || d.dwWidth!=d.dwHeight ||
        (d.dwWidth!=128 && d.dwWidth!=256) || d.lPitch<=0 || (d.lPitch&1) || d.lPitch>4096 ||
        static_cast<DWORD>(d.lPitch)<d.dwWidth*2 || !Format(d.ddpfPixelFormat)) return false;
    const std::uint64_t extent=static_cast<std::uint64_t>(d.dwHeight-1)*static_cast<unsigned>(d.lPitch)+d.dwWidth*2;
    if(extent>1024*1024 || extent>std::numeric_limits<std::size_t>::max()) return false;
    const auto data=reinterpret_cast<std::uintptr_t>(d.lpSurface);
    if(extent>std::numeric_limits<std::uintptr_t>::max()-data) return false;
    required=static_cast<std::size_t>(extent); return true;
}
void Retire(IDirectDrawSurface7* s) noexcept {
    for(auto& r:State.locks) if(r.active && r.token.surface==reinterpret_cast<std::uintptr_t>(s)) r.active=false;
}
LockRecord* SurfaceLock(IDirectDrawSurface7* s) noexcept {
    LockRecord* found=nullptr;
    for(auto& r:State.locks) if(r.active && r.token.surface==reinterpret_cast<std::uintptr_t>(s)) {
        if(found) return nullptr; found=&r;
    }
    return found;
}
LockRecord* DataLock(const void* data) noexcept {
    LockRecord* found=nullptr;
    for(auto& r:State.locks) if(r.active && r.data==data) { if(found) return nullptr; found=&r; }
    return found;
}
bool IdentityValid(const ProducerIdentity& i, std::uint32_t block) noexcept {
    return i.nativeAssociationVerified && block && i.blockIndex==block && i.nativeBlock && i.producerAddress==0x873700;
}
class JobScope {
    Adapter* adapter_;
    std::uint64_t ticket_=0;
    bool returned_=false;
public:
    explicit JobScope(Adapter* adapter,void* job) noexcept : adapter_(adapter) {
        PreserveFp fp; PreserveErrors errors; ticket_=adapter_->PushJob(job);
    }
    ~JobScope() noexcept { PreserveFp fp; PreserveErrors errors; adapter_->PopJob(ticket_,!returned_); }
    void Returned() noexcept { returned_=true; }
};
std::uint32_t Step(void* job) {
    auto* const adapter=State.bindings.adapter;
    const auto original=State.bindings.step;
    if(!adapter || !original) return 0;
    JobScope scope(adapter,job);
    // No observer lock is held over original, and no catch swallows its errors.
    const auto result=original(job); scope.Returned(); return result;
}
struct Pending { CompletionAttribution attribution; OwnedArgb4444Snapshot snapshot; bool candidate=false; };
class PendingScope {
    Adapter* adapter_;
    IDirectDrawSurface7* surface_;
    Pending* pending_;
    bool returned_=false;
public:
    PendingScope(Adapter* a,IDirectDrawSurface7* s,void* storage) noexcept : adapter_(a),surface_(s),pending_(static_cast<Pending*>(storage)) {
        PreserveFp fp; PreserveErrors errors; new(pending_) Pending;
    }
    ~PendingScope() noexcept {
        PreserveFp fp; PreserveErrors errors;
        if(!returned_) adapter_->BeforeLock(surface_); // exceptional original exit invalidates authority
        pending_->~Pending();
    }
    Pending& Get() noexcept { return *pending_; }
    void Returned() noexcept { returned_=true; }
};
} // namespace

bool MatchesOriginalGuard(const Guard& g,const unsigned char* bytes,std::size_t size) noexcept {
    return bytes && g.length && g.length<=sizeof(g.bytes) && size>=g.length && std::memcmp(bytes,g.bytes,g.length)==0;
}
UnlockSite ClassifyNativeUnlockReturn(std::uintptr_t address,std::uintptr_t base) noexcept {
    if(address<base) return UnlockSite::Other;
    const auto rva=address-base;
    if(rva==0x437F34) return UnlockSite::Synchronous;
    if(rva==0x471DE2) return UnlockSite::Queued;
    return UnlockSite::Other;
}
Adapter::Adapter(Host& h,AttachmentMode m,unsigned maxCopies) noexcept : host_(h),mode_(m),maxCopyAttempts_(maxCopies) {}
void Adapter::SetMode(AttachmentMode m) noexcept {
    PreserveFp fp; PreserveErrors errors;
    mode_.store(m); ++attachmentEpoch_;
    if(Owner(this)) for(auto& r:State.locks) r.active=false;
}
Statistics Adapter::Stats() const noexcept {
    // MSVC x86 /arch:IA32 can implement64-bit atomic loads using FILD/FISTP.
    PreserveFp fp; PreserveErrors errors;
    return {locks_.load(),candidates_.load(),promoted_.load(),refused_.load(),scopeOverflows_.load(),copyAttempts_.load()};
}
unsigned Adapter::ActiveJobDepth() const noexcept { return Owner(this)?State.depth:0; }
bool Adapter::CurrentJob(void*& job,std::uint64_t& ticket) const noexcept {
    if(!Owner(this) || mode_.load()!=AttachmentMode::ObservedResourcesOnly || State.suppressed || State.depth!=1)
        return false;
    job=State.jobs[0].job;
    ticket=State.jobs[0].ticket;
    return job && ticket;
}
unsigned Adapter::ActiveLockCount() const noexcept {
    unsigned count=0; if(Owner(this)) for(const auto& r:State.locks) if(r.active) ++count; return count;
}
void Adapter::BeforeLock(IDirectDrawSurface7* s) noexcept { if(Owner(this)) Retire(s); }
void Adapter::AfterLock(IDirectDrawSurface7* s,RECT* rect,DDSURFACEDESC2* d,DWORD flags,HANDLE event,HRESULT hr) noexcept {
    host_.LockReturned(s,flags,hr);
    if(!Owner(this) || mode_.load()!=AttachmentMode::ObservedResourcesOnly || FAILED(hr) || rect || event || flags!=0x821 || !d) return;
    std::size_t required=0;
    const auto info=host_.Resource(s);
    if(!ValidResource(info,s) || !Descriptor(*d,required)) { ++refused_; return; }
    for(auto& r:State.locks) if(!r.active) {
        r={}; r.active=true; r.token=Plain(info.token); r.data=d->lpSurface; r.pitch=d->lPitch;
        r.width=d->dwWidth; r.height=d->dwHeight; r.format=d->ddpfPixelFormat; r.required=required;
        r.attachmentEpoch=attachmentEpoch_.load(); r.serial=++State.nextLock;
        ++locks_; return;
    }
    ++refused_;
}
bool Adapter::FindLockedPage(const void* data,std::int32_t pitch,LockedPage& page) noexcept {
    if(!Owner(this) || mode_.load()!=AttachmentMode::ObservedResourcesOnly || !data || pitch<=0)
        return false;
    auto* record=DataLock(data);
    if(!record || record->attachmentEpoch!=attachmentEpoch_.load() ||
        static_cast<std::uint64_t>(pitch)*2!=static_cast<unsigned>(record->pitch))
        return false;
    const auto saved=*record;
    auto* receiver=reinterpret_cast<IDirectDrawSurface7*>(saved.token.surface);
    const auto resource=host_.Resource(receiver);
    if(!ValidResource(resource,receiver) || !Same(saved.token,resource.token) || !record->active ||
        record->serial!=saved.serial || record->attachmentEpoch!=attachmentEpoch_.load())
        return false;
    page={Public(saved.token),saved.data,saved.pitch,saved.width,saved.height,saved.format,saved.required};
    return true;
}
void Adapter::AfterProducer(std::uint16_t* data,std::int32_t pitch,std::uint32_t block,int result) noexcept {
    if(!Owner(this) || mode_.load()!=AttachmentMode::ObservedResourcesOnly) return;
    for(auto& existing:State.locks) if(existing.active && existing.data==data) existing.ready=false;
    if(result<=0) return;
    auto* r=DataLock(data);
    const auto serial=r?r->serial:0;
    ProducerIdentity identity;
    if(!r || r->attachmentEpoch!=attachmentEpoch_.load() || pitch<=0 || static_cast<std::uint64_t>(pitch)*2!=static_cast<unsigned>(r->pitch) ||
        !host_.Producer(block,identity) || !IdentityValid(identity,block) ||
        !Same(r->token,host_.Resource(reinterpret_cast<IDirectDrawSurface7*>(r->token.surface)).token) ||
        !r->active || r->serial!=serial) { ++refused_; return; }
    r->identity={block,identity.nativeBlock,identity.producerAddress}; r->ready=true;
}
std::uint64_t Adapter::PushJob(void* job) noexcept {
    if(!Owner(this)) return 0;
    if(State.suppressed || State.depth==JobCapacity || !job) { ++State.suppressed; ++scopeOverflows_; return 0; }
    auto ticket=++State.nextTicket;
    if(!ticket) { ++State.suppressed; ++scopeOverflows_; return 0; }
    State.jobs[State.depth++]={job,ticket}; return ticket;
}
void Adapter::PopJob(std::uint64_t ticket,bool abandoned) noexcept {
    if(!Owner(this)) return;
    if(abandoned) for(auto& r:State.locks) r.active=false;
    if(!ticket) { if(State.suppressed) --State.suppressed; return; }
    if(!State.depth || State.jobs[State.depth-1].ticket!=ticket) {
        State.depth=0; State.suppressed=1; ++refused_; return;
    }
    --State.depth;
}
void Adapter::BeforeUnlock(IDirectDrawSurface7* s,RECT* rect,const void* ret,CompletionAttribution& a,OwnedArgb4444Snapshot& snapshot,bool& candidate) noexcept {
    candidate=false;
    if(!Owner(this) || mode_.load()!=AttachmentMode::ObservedResourcesOnly || rect || State.suppressed) return;
    auto* r=SurfaceLock(s);
    if(!r || r->attachmentEpoch!=attachmentEpoch_.load()) { ++refused_; return; }
    const auto saved=*r;
    const auto before=host_.Resource(s);
    if(!ValidResource(before,s) || !Same(saved.token,before.token)) { ++refused_; return; }
    const auto site=host_.ClassifyUnlockReturn(ret);
    Identity identity={};
    void* job=nullptr;
    if(site==UnlockSite::Synchronous && saved.ready) identity=saved.identity;
    else if(site==UnlockSite::Queued && State.depth) {
        JobView view;
        job=State.jobs[State.depth-1].job;
        if(!host_.Job(job,view) || view.job!=job || view.step!=16 || view.staging!=s || view.pitchPixels<=0 ||
            static_cast<std::uint64_t>(view.pitchPixels)*2!=static_cast<unsigned>(saved.pitch) ||
            !IdentityValid(view.producer,view.producer.blockIndex)) { ++refused_; return; }
        identity={view.producer.blockIndex,view.producer.nativeBlock,view.producer.producerAddress};
    } else return;
    if(!host_.Wants(identity.block)) return;
    auto used=copyAttempts_.load();
    do {
        if(used>=maxCopyAttempts_) { ++refused_; return; }
    } while(!copyAttempts_.compare_exchange_weak(used,used+1));
    const LockedPage page={Public(saved.token),saved.data,saved.pitch,saved.width,saved.height,saved.format,saved.required};
    if(!host_.CopyWhileLocked(page,snapshot) || snapshot.width!=saved.width || snapshot.height!=saved.height ||
        snapshot.pitchBytes!=static_cast<std::size_t>(saved.pitch) || snapshot.bytes.size()<saved.required ||
        snapshot.bytes.size()>1024*1024 || !Format(snapshot.format) ||
        !Same(saved.token,host_.Resource(s).token) || !r->active || r->serial!=saved.serial ||
        r->attachmentEpoch!=attachmentEpoch_.load()) { ++refused_; return; }
    const auto cookie=cookie_.fetch_add(1);
    if(!cookie) { ++refused_; return; }
    a={}; a.boundary=site==UnlockSite::Synchronous?CompletionBoundary::SynchronousAfterPostprocess:CompletionBoundary::QueuedStep16AfterPostprocessBeforeUnlock;
    a.completionCookie=cookie; a.blockIndex=identity.block; a.nativeBlock=identity.nativeBlock;
    a.nativeJob=reinterpret_cast<std::uintptr_t>(job); a.producerAddress=identity.producer;
    a.nativeStep=site==UnlockSite::Queued?16:0; a.staging=Public(saved.token);
    candidate=true; ++candidates_;
}
void Adapter::AfterUnlock(IDirectDrawSurface7* s,HRESULT hr,const CompletionAttribution& a,const OwnedArgb4444Snapshot& snapshot,bool candidate) noexcept {
    const auto* record=Owner(this)?SurfaceLock(s):nullptr;
    const bool ledgerValid=record && record->attachmentEpoch==attachmentEpoch_.load() && Same(record->token,a.staging);
    if(Owner(this)) Retire(s); // Even failed Unlock must never leave reusable mapped-pointer authority.
    host_.UnlockReturned(s,hr);
    if(!candidate || !ledgerValid || FAILED(hr) || mode_.load()!=AttachmentMode::ObservedResourcesOnly) return;
    const auto current=host_.Resource(s);
    if(!ValidResource(current,s) || !Same(Plain(a.staging),current.token)) { ++refused_; return; }
    host_.Completed(a,snapshot); ++promoted_;
}

bool BindThreadForOfflineCalls(const EntryBindings& b) noexcept {
    if(!b.adapter || !b.producer || !b.step || !b.lock || !b.unlock || State.depth || State.suppressed) return false;
    for(const auto& r:State.locks) if(r.active) return false;
    int cpu[4]; __cpuid(cpu,1);
    if(!(cpu[3]&(1<<24)) || !IsProcessorFeaturePresent(PF_XMMI64_INSTRUCTIONS_AVAILABLE)) return false;
    State={}; State.bindings=b; return true;
}
bool UnbindThreadForOfflineCalls() noexcept {
    if(State.depth || State.suppressed) return false;
    for(const auto& r:State.locks) if(r.active) return false;
    State={}; return true;
}
extern "C" int __fastcall BoundaryProducer(std::uint16_t* data,std::int32_t pitch,std::uint32_t block) {
    auto* const adapter=State.bindings.adapter; const auto original=State.bindings.producer;
    if(!adapter || !original) return 0;
    const int result=original(data,pitch,block);
    { PreserveFp fp; PreserveErrors errors; adapter->AfterProducer(data,pitch,block,result); }
    return result;
}
extern "C" std::uint32_t __fastcall BoundaryStepPriority(void* job,void*) { return Step(job); }
extern "C" std::uint32_t __fastcall BoundaryStepLoop(void* job,void*) { return Step(job); }
extern "C" HRESULT STDMETHODCALLTYPE BoundaryLock(IDirectDrawSurface7* s,RECT* rect,DDSURFACEDESC2* d,DWORD flags,HANDLE event) {
    auto* const adapter=State.bindings.adapter; const auto original=State.bindings.lock;
    if(!adapter || !original) return E_UNEXPECTED;
    { PreserveFp fp; PreserveErrors errors; adapter->BeforeLock(s); }
    const auto hr=original(s,rect,d,flags,event);
    { PreserveFp fp; PreserveErrors errors; adapter->AfterLock(s,rect,d,flags,event,hr); }
    return hr;
}
extern "C" HRESULT STDMETHODCALLTYPE BoundaryUnlock(IDirectDrawSurface7* s,RECT* rect) {
    const auto ret=_ReturnAddress();
    auto* const adapter=State.bindings.adapter; const auto original=State.bindings.unlock;
    if(!adapter || !original) return E_UNEXPECTED;
    alignas(Pending) unsigned char storage[sizeof(Pending)]; // intentionally uninitialized
    PendingScope owner(adapter,s,storage); auto& pending=owner.Get();
    { PreserveFp fp; PreserveErrors errors; adapter->BeforeUnlock(s,rect,ret,pending.attribution,pending.snapshot,pending.candidate); }
    const auto hr=original(s,rect); owner.Returned();
    { PreserveFp fp; PreserveErrors errors; adapter->AfterUnlock(s,hr,pending.attribution,pending.snapshot,pending.candidate); }
    return hr;
}
} // namespace bw_terrain_boundary
