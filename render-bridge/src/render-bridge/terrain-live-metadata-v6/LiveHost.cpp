#include "LiveHost.h"
#include "CloneArena.h"
#include "StagingQuota.h"
#include "LiveHostGenerationV1.h"
#include "RenderBridgeDevice7ComposeV1.h"
#include "CombinedWeightBridgeV1.h"
#include "NativeLand1ActivationV1.h"
#include "QueuedGenerationProofV1.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>

namespace bw_live_metadata {
namespace {
constexpr unsigned SurfaceCapacity=SurfaceRecordCapacity,EventCapacity=16384,ProducerEventCapacity=8;
namespace generation_v1 = bw_primary_generation_v1;
namespace compose_v1 = bw_generation_device7_v1;
generation_v1::SynchronousGenerationJoin GenerationJoin;
generation_v1::QueuedGenerationProof QueuedProof;
static_assert(ClonePageCapacity==SurfaceRecordCapacity+2);
generation_v1::NativeLand1Activation LandActivation;
generation_v1::LandInputs ActiveLand;
GenerationBackendQuery GenerationQuery=nullptr;
std::uint64_t GenerationLandKey=0, NextGenerationBindStamp=1, LastGenerationBindStamp=0;
unsigned GenerationStageZeroCalls=0;
__declspec(thread) std::uint32_t CompletedRecipeTicket=0;
struct Mutex {
    SRWLOCK* lock;
    explicit Mutex(SRWLOCK& value) noexcept : lock(&value) { AcquireSRWLockExclusive(lock); }
    ~Mutex() noexcept { ReleaseSRWLockExclusive(lock); }
};
struct Surface {
    IDirectDrawSurface7* receiver=nullptr;
    void* original[49]={}; void** routed=nullptr;
    std::uint64_t lifetime=0,epoch=1,completed=0,uploaded=0,lastBound=0;
    std::uintptr_t blockAddress=0,texture=0,job=0,queuedJob=0;
    DWORD producerCallback=0,queuedCallback=0;
    std::uint32_t block=0;
    DWORD lockThread=0,pendingThread=0;
    std::uintptr_t pendingDataAddress=0; LONG pendingPitch=0; UnlockSite pendingSite=UnlockSite::Other;
    std::uint64_t pendingEpoch=0;
    std::uint32_t pendingRecipeTicket=0;
    bool published=false,trusted=false,locked=false,pending=false;
    DDSURFACEDESC2 description={};
};
struct Factory { IDirectDraw7* receiver=nullptr; void* original[30]={}; void** routed=nullptr; std::atomic<bool> trusted{false}; };
struct Device { IDirect3DDevice7* receiver=nullptr; void* original[49]={}; void** routed=nullptr; std::atomic<bool> trusted{false}; };
struct PlainToken { std::uintptr_t surface; std::uint64_t lifetime,epoch; };
struct ThreadHints { UnlockSite site; std::uint32_t block; std::uintptr_t nativeBlock,texture,job; DWORD callback; };
__declspec(thread) ThreadHints Hints={};
SRWLOCK StateLock=SRWLOCK_INIT,LogLock=SRWLOCK_INIT;
Surface Surfaces[SurfaceCapacity]; Factory Draw; Device DeviceState;
unsigned SurfaceCount=0,SurfaceAttempts=0,Events=0;
unsigned StagingAttempts[StagingRoleCount]={};
unsigned QueueConstructorEvidence[2]={};
std::atomic<unsigned> ProducerEntries{0};
#ifdef BW_METADATA_TEST
CloneFailure TestFailure=CloneFailure::None;
LPVOID WINAPI HostTestAllocate(LPVOID address,SIZE_T bytes,DWORD type,DWORD protect) {
    if(type==MEM_COMMIT && TestFailure==CloneFailure::Commit) { TestFailure=CloneFailure::None; SetLastError(ERROR_COMMITMENT_LIMIT); return nullptr; }
    return VirtualAlloc(address,bytes,type,protect);
}
BOOL WINAPI HostTestProtect(LPVOID address,SIZE_T bytes,DWORD protect,PDWORD previous) {
    if(TestFailure==CloneFailure::SealProtect) { TestFailure=CloneFailure::None; SetLastError(ERROR_ACCESS_DENIED); return FALSE; }
    return VirtualProtect(address,bytes,protect,previous);
}
CloneArena Tables({&HostTestAllocate,&HostTestProtect,&VirtualQuery,&GetSystemInfo});
#else
CloneArena Tables;
#endif
enum class Refusal : unsigned { None,NullReceiver,DiscoveryBudget,ReusedReceiver,Table,Query,Description,RecordBudget,Lifetime,Clone,Publish,Exception,StagingPair,StagingThread,StagingBudget,Count };
unsigned RefusalCounts[static_cast<unsigned>(Refusal::Count)]={};
struct CaptureDiagnostic { Refusal stage=Refusal::None; const char* reason="none"; DWORD lastError=0; HRESULT observerHr=S_OK; };
void Refused(CaptureDiagnostic& d,Refusal stage,const char* reason,DWORD lastError=0,HRESULT hr=S_OK) noexcept {
    d={stage,reason,lastError,hr};
}
void LogRefusal(IDirectDrawSurface7* receiver,const void* caller,const CaptureDiagnostic& d,HRESULT nativeHr) noexcept {
    unsigned stageCount=0,attempts=0,records=0,staging0=0,staging1=0;
    { Mutex guard(StateLock); auto& counter=RefusalCounts[static_cast<unsigned>(d.stage)]; if(counter!=0xFFFFFFFFu) ++counter; stageCount=counter; attempts=SurfaceAttempts; records=SurfaceCount; staging0=StagingAttempts[0]; staging1=StagingAttempts[1]; }
    const auto a=Tables.Stats();
    Event("\"event\":\"surface-refused\",\"reason\":\"%s\",\"reason_id\":%u,\"reason_count\":%u,\"attempts\":%u,\"staging_474_attempts\":%u,\"staging_478_attempts\":%u,\"records\":%u,\"surface\":\"%p\",\"factory_return\":\"%p\",\"native_hr\":%ld,\"observer_hr\":%ld,\"observer_last_error\":%lu,\"arena_base\":\"%p\",\"arena_reserved_bytes\":%u,\"arena_reserve_attempts\":%u,\"arena_slots\":%u,\"arena_committed\":%u,\"arena_sealed\":%u",d.reason,static_cast<unsigned>(d.stage),stageCount,attempts,staging0,staging1,records,receiver,caller,nativeHr,d.observerHr,d.lastError,reinterpret_cast<void*>(a.base),a.reserveBytes,a.reserveAttempts,a.slots,a.committed,a.sealed);
}
std::uint64_t NextLifetime=1,NextGeneration=1;
HANDLE Log=INVALID_HANDLE_VALUE;
DWORD WrapperBase=0,WrapperBytes=0,EntryThread=0;
std::atomic<bool> Ready{false},BootstrapAttempted{false};
using QueryFn=HRESULT (STDMETHODCALLTYPE*)(void*,REFIID,void**);
using ReleaseFn=ULONG (STDMETHODCALLTYPE*)(void*);
using DescFn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,DDSURFACEDESC2*);
void RevokeAll(const char* reason) noexcept {
    Ready=false;
    NativeRouter().SetObservationEnabled(false);
    { Mutex guard(StateLock); GenerationJoin.revoke(); QueuedProof.clear(); for(unsigned i=0;i<SurfaceCount;++i) { Surfaces[i].trusted=false; Surfaces[i].pending=Surfaces[i].locked=false; Surfaces[i].completed=Surfaces[i].uploaded=0; Surfaces[i].pendingRecipeTicket=0; Surfaces[i].pendingDataAddress=0; Surfaces[i].pendingPitch=0; Surfaces[i].pendingSite=UnlockSite::Other; } }
    Event("\"event\":\"lineage-revoked\",\"reason\":\"%s\",\"producer_entries\":%u",reason,ProducerEntries.load());
}

void Invalidate(Surface* s,const char* reason,bool queuedRelock=false) noexcept {
    if(!s) return;
    Mutex guard(StateLock); ++s->epoch; s->completed=s->uploaded=0; s->pending=s->locked=false;
    GenerationJoin.invalidate(reinterpret_cast<std::uintptr_t>(s->receiver));
    if(!queuedRelock) QueuedProof.invalidate(reinterpret_cast<std::uintptr_t>(s->receiver));
    s->pendingRecipeTicket=0;
    s->pendingDataAddress=0; s->pendingPitch=0; s->pendingSite=UnlockSite::Other;
    if(!s->epoch) s->trusted=false;
    (void)reason;
}
Surface* Find(IDirectDrawSurface7* receiver) noexcept {
    void** table=nullptr; (void)ReadMetadata(reinterpret_cast<std::uintptr_t>(receiver),&table,sizeof(table));
    Mutex guard(StateLock); Surface* unique=nullptr;
    for(unsigned i=0;i<SurfaceCount;++i) if(Surfaces[i].published && Surfaces[i].receiver==receiver) {
        if(Surfaces[i].routed==table) return &Surfaces[i];
        if(unique) return nullptr; unique=&Surfaces[i];
    }
    if(unique) {
        unique->trusted=false; // A later foreign clone can still forward.
        GenerationJoin.invalidate(reinterpret_cast<std::uintptr_t>(receiver));
        QueuedProof.invalidate(reinterpret_cast<std::uintptr_t>(receiver));
    }
    return unique;
}
Surface& Required(IDirectDrawSurface7* receiver) noexcept {
    auto* value=Find(receiver); if(!value) __fastfail(FAST_FAIL_INVALID_ARG); return *value;
}
ResourceToken Token(Surface& s) noexcept { return {reinterpret_cast<std::uintptr_t>(s.receiver),s.lifetime,s.epoch}; }
bool Same(ResourceToken a,ResourceToken b) noexcept { return a.surface7==b.surface7 && a.lifetime==b.lifetime && a.writeEpoch==b.writeEpoch; }
PlainToken Plain(ResourceToken a) noexcept { return {a.surface7,a.lifetime,a.writeEpoch}; }
bool Same(PlainToken a,ResourceToken b) noexcept { return a.surface==b.surface7 && a.lifetime==b.lifetime && a.epoch==b.writeEpoch; }
bool Page(const DDSURFACEDESC2& d) noexcept {
    const auto& p=d.ddpfPixelFormat;
    return d.dwSize==sizeof(d) && (d.ddsCaps.dwCaps&DDSCAPS_TEXTURE) && d.dwWidth==d.dwHeight && (d.dwWidth==128 || d.dwWidth==256) &&
        p.dwSize==sizeof(p) && p.dwFlags==(DDPF_RGB|DDPF_ALPHAPIXELS) && !p.dwFourCC && p.dwRGBBitCount==16 &&
        p.dwRBitMask==0xF00 && p.dwGBitMask==0xF0 && p.dwBBitMask==0xF && p.dwRGBAlphaBitMask==0xF000;
}
DWORD ExpectedProducerCallback() noexcept {
#ifdef BW_METADATA_TEST
    return reinterpret_cast<DWORD>(&MetadataProducerEntry);
#else
    return 0x8A8D80;
#endif
}
enum class ProducerAssociation { Synchronous, Queued };
bool Identity(std::uint32_t block,ProducerIdentity& result,std::uintptr_t* texture=nullptr,
              ProducerAssociation route=ProducerAssociation::Synchronous,DWORD* observedCallback=nullptr) noexcept {
    if(!block || block>=512) return false;
    DWORD b=0,t=0,k=0,callback=0;
    if(!ReadMetadata(0xE9C564+block*4,&b,4) || !b || b>0xFFFFFFFFu-0x944 || !ReadMetadata(b+0x944,&t,4) || !t || t>0xFFFFFFFFu-0x138 ||
        !ReadMetadata(t+0x18,&k,4) || k!=block || !ReadMetadata(t+0x134,&callback,4)) return false;
    if(observedCallback) *observedCallback=callback;
    // The queued Step calls the guarded row compositor directly. Both native
    // loaders may supply its original callback family; only synchronous
    // callback attribution requires the installed thunk.
    const bool exactQueuedOriginal=route==ProducerAssociation::Queued && block==generation_v1::Block36 && callback==0x873700;
    if(callback!=ExpectedProducerCallback() && !exactQueuedOriginal) return false;
    result={block,b,0x873700,true}; if(texture) *texture=t; return true;
}
struct NativeJobFields { DWORD block,row,staging,pitch,next; };
static_assert(sizeof(NativeJobFields)==20);
bool ReadNativeJobFields(void* job,NativeJobFields& fields) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(job);
    return address && !(address&3u) && address<=0xFFFFFFFFu-0x24 && ReadMetadata(address+0x10,&fields,sizeof(fields));
}
bool ReadNativeJob(void* job,JobView& out,std::uintptr_t* texture=nullptr,DWORD* callback=nullptr) noexcept {
    NativeJobFields fields={};
    ProducerIdentity identity;
    if(!ReadNativeJobFields(job,fields) || !Identity(fields.block,identity,texture,ProducerAssociation::Queued,callback)) return false;
    out={job,reinterpret_cast<IDirectDrawSurface7*>(fields.staging),static_cast<std::int32_t>(fields.pitch),fields.row,identity};
    return true;
}
bool CurrentIdentity(Surface& s) noexcept {
    ProducerIdentity now; std::uintptr_t texture=0; DWORD callback=0;
    const auto route=s.job?ProducerAssociation::Queued:ProducerAssociation::Synchronous;
    // The typed job is retained on the uploaded destination as identity data.
    return Identity(s.block,now,&texture,route,&callback) && now.nativeBlock==s.blockAddress &&
        texture==s.texture && callback==s.producerCallback;
}
bool Table(void* receiver,void** out,unsigned count) noexcept {
    void** table=nullptr;
    if(!ReadMetadata(reinterpret_cast<std::uintptr_t>(receiver),&table,4) || !table ||
        !ReadMetadata(reinterpret_cast<std::uintptr_t>(table),out,count*4)) return false;
    for(unsigned i=0;i<count;++i) if(!IsExecutable(reinterpret_cast<std::uintptr_t>(out[i]),WrapperBase,WrapperBytes)) return false;
    MEMORY_BASIC_INFORMATION region={};
    return !(reinterpret_cast<std::uintptr_t>(receiver)&3) && VirtualQuery(receiver,&region,sizeof(region))==sizeof(region) && region.State==MEM_COMMIT &&
        !(region.Protect&(PAGE_GUARD|PAGE_NOACCESS)) && ((region.Protect&0xff)==PAGE_READWRITE || (region.Protect&0xff)==PAGE_WRITECOPY);
}
bool ExactQuery(void* receiver,void** original,REFIID iid,HRESULT* observed=nullptr) {
    void* queried=nullptr;
    const auto result=reinterpret_cast<QueryFn>(original[0])(receiver,iid,&queried);
    if(observed) *observed=result;
    const bool equal=SUCCEEDED(result) && queried==receiver;
    if(SUCCEEDED(result) && queried) {
        if(queried==receiver) { reinterpret_cast<ReleaseFn>(original[2])(queried); return equal; }
        void** table=nullptr; ReleaseFn release=nullptr;
        if(ReadMetadata(reinterpret_cast<std::uintptr_t>(queried),&table,4) &&
            ReadMetadata(reinterpret_cast<std::uintptr_t>(table)+8,&release,4) && IsExecutable(reinterpret_cast<std::uintptr_t>(release),WrapperBase,WrapperBytes)) release(queried);
        else { Event("\"event\":\"discovery-refused-reference-retained\",\"reason\":\"unverified-QI-output-release\",\"output\":\"%p\"",queried); return false; }
    }
    return equal;
}
void** CopyTable(void** original,unsigned count,CaptureDiagnostic* diagnostic=nullptr) noexcept {
    const auto result=Tables.Copy(original,count);
    if(!result.table && diagnostic) Refused(*diagnostic,Refusal::Clone,CloneFailureName(result.reason),result.lastError);
    return result.table;
}
bool PublishTable(void* receiver,void** original,void** routed,CaptureDiagnostic* diagnostic=nullptr,bool combinedDevice=false) noexcept {
    const auto sealed=Tables.Seal(routed);
    if(!sealed.table) { if(diagnostic) Refused(*diagnostic,Refusal::Publish,CloneFailureName(sealed.reason),sealed.lastError); return false; }
    if(combinedDevice && (receiver!=DeviceState.receiver ||
        !compose_v1::armRenderBridgeDevice7(DeviceState.receiver,sealed.table))) {
        if(diagnostic) Refused(*diagnostic,Refusal::Publish,"bridge-device-arm");
        return false;
    }
    void** current=nullptr;
    if(!ReadMetadata(reinterpret_cast<std::uintptr_t>(receiver),&current,4) || !current) { if(diagnostic) Refused(*diagnostic,Refusal::Publish,"publish-receiver-read"); return false; }
    // All callers already verified a complete original table. The expected
    // pointer is re-read and checked immediately before this aligned CAS.
    void* check[49];
    const unsigned count=receiver==Draw.receiver?30u:49u;
    if(!ReadMetadata(reinterpret_cast<std::uintptr_t>(current),check,count*4)) { if(diagnostic) Refused(*diagnostic,Refusal::Publish,"publish-table-read"); return false; }
    if(std::memcmp(check,original,count*4)) { if(diagnostic) Refused(*diagnostic,Refusal::Publish,"publish-table-changed"); return false; }
    const bool published=InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(receiver),routed,current)==current;
    if(!published && diagnostic) Refused(*diagnostic,Refusal::Publish,"publish-receiver-CAS");
    return published;
}

extern "C" HRESULT STDMETHODCALLTYPE SurfaceQuery(IDirectDrawSurface7*,REFIID,void**);
extern "C" ULONG STDMETHODCALLTYPE SurfaceRelease(IDirectDrawSurface7*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceRestore(IDirectDrawSurface7*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceBltFast(IDirectDrawSurface7*,DWORD,DWORD,IDirectDrawSurface7*,RECT*,DWORD);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceBltBatch(IDirectDrawSurface7*,DDBLTBATCH*,DWORD,DWORD);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceGetDc(IDirectDrawSurface7*,HDC*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceReleaseDc(IDirectDrawSurface7*,HDC);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceSetDesc(IDirectDrawSurface7*,DDSURFACEDESC2*,DWORD);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceFlip(IDirectDrawSurface7*,IDirectDrawSurface7*,DWORD);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceSetPalette(IDirectDrawSurface7*,IDirectDrawPalette*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceInitialize(IDirectDrawSurface7*,IDirectDraw*,DDSURFACEDESC2*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceColorKey(IDirectDrawSurface7*,DWORD,DDCOLORKEY*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceGetAttached(IDirectDrawSurface7*,DDSCAPS2*,IDirectDrawSurface7**);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceAddAttached(IDirectDrawSurface7*,IDirectDrawSurface7*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceDeleteAttached(IDirectDrawSurface7*,DWORD,IDirectDrawSurface7*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceEnumAttached(IDirectDrawSurface7*,void*,LPDDENUMSURFACESCALLBACK7);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceOverlay(IDirectDrawSurface7*,RECT*,IDirectDrawSurface7*,RECT*,DWORD,DDOVERLAYFX*);
extern "C" HRESULT STDMETHODCALLTYPE SurfaceParent(IDirectDrawSurface7*,void**);
extern "C" HRESULT STDMETHODCALLTYPE FactoryCreate(IDirectDraw7*,DDSURFACEDESC2*,IDirectDrawSurface7**,IUnknown*);
extern "C" HRESULT STDMETHODCALLTYPE FactoryQuery(IDirectDraw7*,REFIID,void**);
extern "C" ULONG STDMETHODCALLTYPE FactoryRelease(IDirectDraw7*);
extern "C" HRESULT STDMETHODCALLTYPE FactoryRestore(IDirectDraw7*);
extern "C" HRESULT STDMETHODCALLTYPE FactoryDuplicate(IDirectDraw7*,IDirectDrawSurface7*,IDirectDrawSurface7**);
extern "C" HRESULT STDMETHODCALLTYPE DeviceQuery(IDirect3DDevice7*,REFIID,void**);
extern "C" ULONG STDMETHODCALLTYPE DeviceRelease(IDirect3DDevice7*);
extern "C" HRESULT STDMETHODCALLTYPE DeviceTexture(IDirect3DDevice7*,DWORD,IDirectDrawSurface7*);
extern "C" HRESULT STDMETHODCALLTYPE DeviceRenderTarget(IDirect3DDevice7*,IDirectDrawSurface7*,DWORD);
extern "C" HRESULT STDMETHODCALLTYPE DeviceLoad(IDirect3DDevice7*,IDirectDrawSurface7*,POINT*,IDirectDrawSurface7*,RECT*,DWORD);

bool ObserveQueueConstructor(IDirectDrawSurface7* receiver,std::uintptr_t outputSlot,
                             std::uintptr_t& queuedJob,DWORD& queuedCallback) noexcept {
    const auto jobAddress=outputSlot>=0x18?outputSlot-0x18:0;
    NativeJobFields fields={}; DWORD callback=0;
    const bool owner=GetCurrentThreadId()==EntryThread;
    const bool read=owner && ReadNativeJobFields(reinterpret_cast<void*>(jobAddress),fields);
    const char* reason="job-unreadable";
    bool eligible=false;
    if(!owner) reason="outside-owner-thread";
    else if(read) {
        if(fields.staging!=reinterpret_cast<DWORD>(receiver)) reason="output-receiver-mismatch";
        else if(fields.row) reason="nonzero-constructor-row";
        else if(fields.block!=generation_v1::Block36) reason="other-block";
        else {
            ProducerIdentity identity;
            eligible=Identity(fields.block,identity,nullptr,ProducerAssociation::Queued,&callback);
            reason=eligible?"reserved-candidate":"identity-refused";
        }
    }
    bool record=false;
    {
        Mutex guard(StateLock);
        const unsigned group=read && fields.block==generation_v1::Block36?1u:0u;
        auto& count=QueueConstructorEvidence[group];
        if(count<(group?16u:64u)) { ++count; record=true; }
    }
    if(record) {
        DWORD half=0,accelerated=0;
        const bool modes=owner && ReadMetadata(0xEDD470,&half,4) && ReadMetadata(0xEA9EB4,&accelerated,4);
        Event("\"event\":\"queue-staging-constructor\",\"reason\":\"%s\",\"job_read\":%s,\"block\":%lu,\"row\":%lu,\"job\":\"%p\",\"surface\":\"%p\",\"callback\":%lu,\"modes_read\":%s,\"half_resolution\":%lu,\"accelerated\":%lu",reason,read?"true":"false",fields.block,fields.row,reinterpret_cast<void*>(jobAddress),receiver,callback,modes?"true":"false",half,accelerated);
    }
    if(eligible) { queuedJob=jobAddress; queuedCallback=callback; }
    return eligible;
}

bool CaptureSurface(IDirectDrawSurface7* receiver,const void* factoryCaller,std::uintptr_t outputSlot,CaptureDiagnostic& diagnostic) {
    if(!receiver) { Refused(diagnostic,Refusal::NullReceiver,"null-receiver"); return false; }
    const auto caller=reinterpret_cast<std::uintptr_t>(factoryCaller);
    int role=StagingRole(caller,outputSlot);
    std::uintptr_t queuedJob=0; DWORD queuedCallback=0;
    // The guarded constructor exposes job+0x18 after setting block and row zero.
    if(role==-1 && caller==0x87216A && ObserveQueueConstructor(receiver,outputSlot,queuedJob,queuedCallback))
        role=QueuedBlock36StagingRole;
    { Mutex guard(StateLock);
      if(role==-2) { Refused(diagnostic,Refusal::StagingPair,"staging-pair-mismatch"); return false; }
      if(role>=0) {
          if(GetCurrentThreadId()!=EntryThread) { Refused(diagnostic,Refusal::StagingThread,"staging-entry-thread-required"); return false; }
          if(StagingAttempts[role]==StagingAttemptsPerRole) { Refused(diagnostic,Refusal::StagingBudget,"staging-role-budget"); return false; }
          ++StagingAttempts[role];
      } else {
          if(SurfaceAttempts==GenericAttemptCapacity) { Refused(diagnostic,Refusal::DiscoveryBudget,"discovery-budget"); return false; } ++SurfaceAttempts;
      }
      for(unsigned i=0;i<SurfaceCount;++i) if(Surfaces[i].published && Surfaces[i].receiver==receiver) {
          Surfaces[i].trusted=false;
          GenerationJoin.invalidate(reinterpret_cast<std::uintptr_t>(receiver));
          QueuedProof.invalidate(reinterpret_cast<std::uintptr_t>(receiver));
          Refused(diagnostic,Refusal::ReusedReceiver,"reused-receiver");
          return false;
      }
    }
    void* original[49]; if(!Table(receiver,original,49)) { Refused(diagnostic,Refusal::Table,"table-validation"); return false; }
    HRESULT query=S_OK;
    if(!ExactQuery(receiver,original,IID_IDirectDrawSurface7,&query)) { Refused(diagnostic,Refusal::Query,"exact-Surface7-QI",0,query); return false; }
    DDSURFACEDESC2 desc={}; desc.dwSize=sizeof(desc);
    const HRESULT described=reinterpret_cast<DescFn>(original[22])(receiver,&desc);
    if(FAILED(described) || desc.dwSize!=sizeof(desc) || (queuedJob && (!Page(desc) || desc.dwWidth!=256))) { Refused(diagnostic,Refusal::Description,"surface-description",0,described); return false; }
    Surface* record=nullptr;
    { Mutex guard(StateLock); if(SurfaceCount==SurfaceCapacity) { Refused(diagnostic,Refusal::RecordBudget,"record-budget"); return false; } if(!NextLifetime) { Refused(diagnostic,Refusal::Lifetime,"lifetime-exhausted"); return false; } record=&Surfaces[SurfaceCount++]; record->receiver=receiver; record->lifetime=NextLifetime++; record->queuedJob=queuedJob; record->queuedCallback=queuedCallback; record->description=desc; std::memcpy(record->original,original,sizeof(original)); }
    record->routed=CopyTable(original,49,&diagnostic); if(!record->routed) return false;
    auto** t=record->routed;
    t[0]=reinterpret_cast<void*>(&SurfaceQuery); t[2]=reinterpret_cast<void*>(&SurfaceRelease); t[5]=reinterpret_cast<void*>(&MetadataSurfaceBlt);
    t[3]=reinterpret_cast<void*>(&SurfaceAddAttached); t[8]=reinterpret_cast<void*>(&SurfaceDeleteAttached); t[9]=reinterpret_cast<void*>(&SurfaceEnumAttached);
    t[6]=reinterpret_cast<void*>(&SurfaceBltBatch); t[7]=reinterpret_cast<void*>(&SurfaceBltFast); t[11]=reinterpret_cast<void*>(&SurfaceFlip);
    t[12]=reinterpret_cast<void*>(&SurfaceGetAttached); t[17]=reinterpret_cast<void*>(&SurfaceGetDc); t[23]=reinterpret_cast<void*>(&SurfaceInitialize);
    t[25]=reinterpret_cast<void*>(&MetadataSurfaceLock); t[26]=reinterpret_cast<void*>(&SurfaceReleaseDc); t[27]=reinterpret_cast<void*>(&SurfaceRestore);
    t[29]=reinterpret_cast<void*>(&SurfaceColorKey); t[31]=reinterpret_cast<void*>(&SurfaceSetPalette); t[32]=reinterpret_cast<void*>(&MetadataSurfaceUnlock); t[39]=reinterpret_cast<void*>(&SurfaceSetDesc);
    t[33]=reinterpret_cast<void*>(&SurfaceOverlay); t[36]=reinterpret_cast<void*>(&SurfaceParent);
    { Mutex guard(StateLock); record->published=true; record->trusted=true; }
    if(!PublishTable(receiver,record->original,record->routed,&diagnostic)) { Mutex guard(StateLock); record->published=record->trusted=false; return false; }
    const auto& p=desc.ddpfPixelFormat;
    Event("\"event\":\"surface-created\",\"factory_return\":\"%p\",\"surface\":\"%p\",\"lifetime\":%llu,\"width\":%lu,\"height\":%lu,\"surface_flags\":%lu,\"pitch_bytes\":%ld,\"caps\":%lu,\"caps2\":%lu,\"caps3\":%lu,\"caps4\":%lu,\"pf_size\":%lu,\"pf_flags\":%lu,\"fourcc\":%lu,\"bits\":%lu,\"r\":%lu,\"g\":%lu,\"b\":%lu,\"alpha\":%lu",factoryCaller,receiver,record->lifetime,desc.dwWidth,desc.dwHeight,desc.dwFlags,desc.lPitch,desc.ddsCaps.dwCaps,desc.ddsCaps.dwCaps2,desc.ddsCaps.dwCaps3,desc.ddsCaps.dwCaps4,p.dwSize,p.dwFlags,p.dwFourCC,p.dwRGBBitCount,p.dwRBitMask,p.dwGBitMask,p.dwBBitMask,p.dwRGBAlphaBitMask);
    return true;
}

class MetadataHost final : public Host {
public:
    ResourceInfo Resource(IDirectDrawSurface7* receiver) noexcept override {
        auto* s=Find(receiver); if(!s) return {}; Mutex guard(StateLock);
        return s->trusted && Page(s->description)?ResourceInfo{Token(*s),true}:ResourceInfo{};
    }
    void LockReturned(IDirectDrawSurface7*,DWORD,HRESULT) noexcept override {}
    void UnlockReturned(IDirectDrawSurface7* receiver,HRESULT result) noexcept override {
        auto* s=Find(receiver); if(!s) return;
        bool complete=false,recipeCompleted=false; std::uint64_t generation=0,lifetime=0,epoch=0; std::uint32_t block=0; std::uintptr_t job=0;
        std::uintptr_t dataAddress=0; LONG pitch=0; UnlockSite site=UnlockSite::Other;
        {
            Mutex guard(StateLock);
            complete=SUCCEEDED(result) && s->trusted && s->locked && s->pending && s->pendingEpoch==s->epoch && s->pendingThread==GetCurrentThreadId() && CurrentIdentity(*s);
            s->locked=s->pending=false;
            if(complete && NextGeneration) { s->completed=NextGeneration++; generation=s->completed; lifetime=s->lifetime; epoch=s->epoch; block=s->block; job=s->job; dataAddress=s->pendingDataAddress; pitch=s->pendingPitch; site=s->pendingSite; }
            if(s->pendingRecipeTicket) {
                const HRESULT recipeResult=s->pendingSite==UnlockSite::Queued && result!=S_OK?E_FAIL:result;
                recipeCompleted=GenerationJoin.finishUnlock(s->pendingRecipeTicket,Token(*s),recipeResult,generation);
                s->pendingRecipeTicket=0;
            }
            s->pendingDataAddress=0; s->pendingPitch=0; s->pendingSite=UnlockSite::Other;
        }
        if(generation) Event("\"event\":\"producer-staging-unlocked\",\"pixels_read\":false,\"producer\":\"%s\",\"boundary\":\"%s\",\"recipe_completed\":%s,\"native_step\":%u,\"surface\":\"%p\",\"lifetime\":%llu,\"epoch\":%llu,\"generation\":%llu,\"block\":%u,\"job\":\"%p\",\"locked_data_address_only\":\"%p\",\"pitch_bytes\":%ld,\"hr\":%ld",site==UnlockSite::Queued?"0x00871E50":"0x00873700",site==UnlockSite::Queued?"queued-step16":"synchronous-callback",recipeCompleted?"true":"false",site==UnlockSite::Queued?16u:0u,receiver,lifetime,epoch,generation,block,reinterpret_cast<void*>(job),reinterpret_cast<void*>(dataAddress),pitch,result);
    }
    bool Producer(std::uint32_t block,ProducerIdentity& out) noexcept override { return Identity(block,out); }
    bool Job(void* job,JobView& out) noexcept override {
        if(!ReadNativeJob(job,out)) return false;
        Hints.job=reinterpret_cast<std::uintptr_t>(job); return true;
    }
    bool Wants(std::uint32_t block) noexcept override {
        ProducerIdentity identity; std::uintptr_t texture=0; DWORD callback=0;
        const auto route=Hints.site==UnlockSite::Queued && Hints.job?ProducerAssociation::Queued:ProducerAssociation::Synchronous;
        if(!Identity(block,identity,&texture,route,&callback)) return false;
        Hints.block=block; Hints.nativeBlock=identity.nativeBlock; Hints.texture=texture; Hints.callback=callback; return true;
    }
    UnlockSite ClassifyUnlockReturn(const void* caller) noexcept override { Hints={}; Hints.site=ClassifyNativeUnlockReturn(reinterpret_cast<std::uintptr_t>(caller),GameBase); return Hints.site; }
    bool CopyWhileLocked(const LockedPage& page,OwnedArgb4444Snapshot&) noexcept override {
        auto* s=Find(reinterpret_cast<IDirectDrawSurface7*>(page.token.surface7)); if(!s) return false;
        Mutex guard(StateLock);
        if(!s->trusted || !s->locked || s->lockThread!=GetCurrentThreadId() || !Same(Token(*s),page.token) || !Hints.block || Hints.site==UnlockSite::Other) return false;
        s->pending=true; s->pendingEpoch=s->epoch; s->pendingThread=GetCurrentThreadId(); s->block=Hints.block;
        s->blockAddress=Hints.nativeBlock; s->texture=Hints.texture; s->job=Hints.site==UnlockSite::Queued?Hints.job:0;
        s->producerCallback=Hints.callback;
        s->pendingDataAddress=reinterpret_cast<std::uintptr_t>(page.data); s->pendingPitch=page.pitchBytes; s->pendingSite=Hints.site;
        if(Hints.site==UnlockSite::Synchronous && CompletedRecipeTicket) {
            const auto ticket=CompletedRecipeTicket;
            CompletedRecipeTicket=0;
            const ProducerIdentity identity={Hints.block,Hints.nativeBlock,0x873700u,true};
            if(generation_v1::verifyBeforeUnlock(GenerationJoin,ticket,Hints.site,page,
                    identity,Hints.texture,&ReadMetadata))
                s->pendingRecipeTicket=ticket;
        } else if(Hints.site==UnlockSite::Queued && Hints.job==s->queuedJob &&
                  Hints.callback==s->queuedCallback && QueuedProof.finalFor(Hints.job,page.token)) {
            const ProducerIdentity identity={Hints.block,Hints.nativeBlock,0x873700u,true};
            s->pendingRecipeTicket=GenerationJoin.prepareQueuedUnlock(identity,Hints.texture,page,
                GenerationLandKey,QueuedProof.corners());
        }
        // Metadata authority is retained independently. Deliberately return
        // false: the protected adapter must never promote a pixel snapshot.
        return false;
    }
    void Completed(const CompletionAttribution&,const OwnedArgb4444Snapshot&) noexcept override { __fastfail(FAST_FAIL_INVALID_ARG); }
};
MetadataHost HostState;
Adapter MainAdapter(HostState,AttachmentMode::ObservedResourcesOnly,EventCapacity);
#include "LiveHostGenerationV1.inc"
#include "QueuedLiveHostV1.inc"
HRESULT STDMETHODCALLTYPE OriginalLockDispatch(IDirectDrawSurface7* s,RECT* r,DDSURFACEDESC2* d,DWORD f,HANDLE e) {
    LockSurfaceFn original;
    { FpGuard fp; ErrorGuard errors; original=reinterpret_cast<LockSurfaceFn>(Required(s).original[25]); }
    return original(s,r,d,f,e);
}
HRESULT STDMETHODCALLTYPE OriginalUnlockDispatch(IDirectDrawSurface7* s,RECT* r) {
    UnlockFn original;
    { FpGuard fp; ErrorGuard errors; original=reinterpret_cast<UnlockFn>(Required(s).original[32]); }
    return original(s,r);
}
bool Admit(void*,const EntryView& view) {
    if(view.kind==EntryKind::Bootstrap) return GetCurrentThreadId()==EntryThread;
    return Ready && GetCurrentThreadId()==EntryThread;
}
bool Bootstrap(void*) {
    DWORD draw=0,device=0;
    if(BootstrapAttempted.exchange(true) || GetCurrentThreadId()!=EntryThread || !ReadMetadata(0xE8507C,&draw,4) || !ReadMetadata(0xECA638,&device,4) || !draw || !device) { Event("\"event\":\"bootstrap-refused\",\"reason\":\"missing-or-repeated-native-receiver\""); return false; }
    Draw.receiver=reinterpret_cast<IDirectDraw7*>(draw); DeviceState.receiver=reinterpret_cast<IDirect3DDevice7*>(device);
    if(!Table(Draw.receiver,Draw.original,30) || !Table(DeviceState.receiver,DeviceState.original,49) ||
        !ExactQuery(Draw.receiver,Draw.original,IID_IDirectDraw7) || !ExactQuery(DeviceState.receiver,DeviceState.original,IID_IDirect3DDevice7)) { Event("\"event\":\"bootstrap-refused\",\"reason\":\"native-interface-table-or-QI\""); return false; }
    IDirectDrawSurface7* target=nullptr;
    using TargetFn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,IDirectDrawSurface7**);
    const HRESULT targetResult=reinterpret_cast<TargetFn>(DeviceState.original[9])(DeviceState.receiver,&target);
    bool parentMatches=false;
    if(SUCCEEDED(targetResult) && target) {
        void* table[49];
        if(Table(target,table,49)) {
            using ParentFn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,void**);
            void* parent=nullptr;
            if(SUCCEEDED(reinterpret_cast<ParentFn>(table[36])(target,&parent)) && parent) {
                void* parentTable[30];
                if(Table(parent,parentTable,30)) {
                    void* dd7=nullptr; const HRESULT qi=reinterpret_cast<QueryFn>(parentTable[0])(parent,IID_IDirectDraw7,&dd7);
                    parentMatches=SUCCEEDED(qi) && dd7==Draw.receiver;
                    if(SUCCEEDED(qi) && dd7) {
                        if(dd7==Draw.receiver) reinterpret_cast<ReleaseFn>(Draw.original[2])(dd7);
                        else { void** vt=nullptr; ReleaseFn release=nullptr; if(ReadMetadata(reinterpret_cast<std::uintptr_t>(dd7),&vt,4) && ReadMetadata(reinterpret_cast<std::uintptr_t>(vt)+8,&release,4) && IsExecutable(reinterpret_cast<std::uintptr_t>(release),WrapperBase,WrapperBytes)) release(dd7);
                            else { parentMatches=false; Event("\"event\":\"discovery-refused-reference-retained\",\"reason\":\"unverified-DD7-parent-QI-release\",\"output\":\"%p\"",dd7); } }
                    }
                    reinterpret_cast<ReleaseFn>(parentTable[2])(parent);
                } else Event("\"event\":\"discovery-refused-reference-retained\",\"reason\":\"unverified-render-target-parent-release\",\"output\":\"%p\"",parent);
            }
            reinterpret_cast<ReleaseFn>(table[2])(target);
        } else Event("\"event\":\"discovery-refused-reference-retained\",\"reason\":\"unverified-render-target-release\",\"output\":\"%p\"",target);
    }
    if(!parentMatches) { Event("\"event\":\"bootstrap-refused\",\"reason\":\"render-target-DD7-parent\""); return false; }
    if(!compose_v1::prepareRenderBridgeConfiguration()) {
        Event("\"event\":\"bootstrap-refused\",\"reason\":\"bridge-configuration\"");
        return false;
    }
    compose_v1::Device7Table composed;
    std::memcpy(composed,DeviceState.original,sizeof(composed));
    composed[0]=reinterpret_cast<void*>(&DeviceQuery); composed[2]=reinterpret_cast<void*>(&DeviceRelease); composed[8]=reinterpret_cast<void*>(&DeviceRenderTarget);
    composed[35]=reinterpret_cast<void*>(&DeviceTexture); composed[43]=reinterpret_cast<void*>(&DeviceLoad);
    if(!compose_v1::composeRenderBridgeDevice7(DeviceState.receiver,DeviceState.original,composed)) {
        Event("\"event\":\"bootstrap-refused\",\"reason\":\"bridge-device-compose\"");
        return false;
    }
    CaptureDiagnostic diagnostic;
    Draw.routed=CopyTable(Draw.original,30,&diagnostic); DeviceState.routed=CopyTable(composed,49,&diagnostic);
    if(!Draw.routed || !DeviceState.routed) { Event("\"event\":\"bootstrap-refused\",\"reason\":\"%s\",\"observer_last_error\":%lu",diagnostic.reason,diagnostic.lastError); return false; }
    Draw.routed[0]=reinterpret_cast<void*>(&FactoryQuery); Draw.routed[2]=reinterpret_cast<void*>(&FactoryRelease); Draw.routed[6]=reinterpret_cast<void*>(&FactoryCreate);
    Draw.routed[7]=reinterpret_cast<void*>(&FactoryDuplicate); Draw.routed[25]=reinterpret_cast<void*>(&FactoryRestore);
    // Retained storage/originals are ready before either publication. Partial
    // discovery/publication is safe forwarding with metadata disabled.
    if(!PublishTable(Draw.receiver,Draw.original,Draw.routed,&diagnostic) || !PublishTable(DeviceState.receiver,DeviceState.original,DeviceState.routed,&diagnostic,true)) { Event("\"event\":\"bootstrap-refused\",\"reason\":\"%s\",\"observer_last_error\":%lu",diagnostic.reason,diagnostic.lastError); return false; }
    void** installed=nullptr;
    if(!ReadMetadata(reinterpret_cast<std::uintptr_t>(DeviceState.receiver),&installed,sizeof(installed)) ||
        !compose_v1::finishRenderBridgeDevice7(DeviceState.receiver,installed)) {
        RevokeAll("bridge-post-publication");
        return false;
    }
    if(!NativeRouter().BindCurrentThread(MainAdapter,&OriginalLockDispatch,&OriginalUnlockDispatch)) return false;
    Draw.trusted=true; DeviceState.trusted=true; Ready=true;
    (void)configureSynchronousGeneration(compose_v1::weightedTerrainBackend());
    const auto arena=Tables.Stats();
    Event("\"event\":\"bootstrap-installed\",\"factory\":\"%p\",\"device\":\"%p\",\"thread_scope\":\"entry-thread-only\",\"pixels_read\":false,\"arena_base\":\"%p\",\"arena_reserved_bytes\":%u,\"arena_capacity\":%u,\"arena_committed\":%u,\"arena_sealed\":%u",Draw.receiver,DeviceState.receiver,reinterpret_cast<void*>(arena.base),arena.reserveBytes,arena.capacity,arena.committed,arena.sealed); return true;
}
#ifdef BW_METADATA_TEST
Router RouterState({&TestProducer,&TestStep,&TestInitializer},{nullptr,&Admit,&Bootstrap});
#else
Router RouterState({reinterpret_cast<ProducerFn>(0x873700),reinterpret_cast<StepFn>(0x871E50),reinterpret_cast<InitializerFn>(0x85D7F0)},{nullptr,&Admit,&Bootstrap,&CaptureGenerationProducer,&FinishGenerationProducer});
#endif
class ExceptionalOriginal {
    Surface* surface_; bool returned_=false;
public:
    explicit ExceptionalOriginal(Surface* value) noexcept : surface_(value) {}
    void Returned() noexcept { returned_=true; }
    ~ExceptionalOriginal() noexcept { if(!returned_) { FpGuard fp; ErrorGuard errors; Invalidate(surface_,"exceptional-original"); if(GetCurrentThreadId()==EntryThread) MainAdapter.BeforeLock(surface_->receiver); } }
};
HRESULT UnlockAt(IDirectDrawSurface7* receiver,RECT* rect,const void* caller) {
    Surface* s; UnlockFn original;
    alignas(OwnedArgb4444Snapshot) unsigned char snapshotStorage[sizeof(OwnedArgb4444Snapshot)];
    alignas(CompletionAttribution) unsigned char attributionStorage[sizeof(CompletionAttribution)];
    bool candidate;
    std::uint64_t queuedStep=0;
    {
        FpGuard fp; ErrorGuard errors; s=&Required(receiver); original=reinterpret_cast<UnlockFn>(s->original[32]);
        { Mutex guard(StateLock); s->pending=false; s->pendingRecipeTicket=0; s->pendingDataAddress=0; s->pendingPitch=0; s->pendingSite=UnlockSite::Other; }
        queuedStep=PrepareQueuedUnlock(s,rect,caller);
        new(snapshotStorage) OwnedArgb4444Snapshot; new(attributionStorage) CompletionAttribution; candidate=false;
        if(Ready && GetCurrentThreadId()==EntryThread) MainAdapter.BeforeUnlock(receiver,rect,caller,*reinterpret_cast<CompletionAttribution*>(attributionStorage),*reinterpret_cast<OwnedArgb4444Snapshot*>(snapshotStorage),candidate);
        else Invalidate(s,"unobserved-thread-unlock");
    }
    ExceptionalOriginal scope(s);
    const HRESULT result=original(receiver,rect); scope.Returned();
    {
        FpGuard fp; ErrorGuard errors;
        auto* snapshot=reinterpret_cast<OwnedArgb4444Snapshot*>(snapshotStorage);
        if(Ready && GetCurrentThreadId()==EntryThread) MainAdapter.AfterUnlock(receiver,result,*reinterpret_cast<CompletionAttribution*>(attributionStorage),*snapshot,candidate);
        else HostState.UnlockReturned(receiver,result);
        FinishQueuedUnlock(queuedStep,result);
        snapshot->~OwnedArgb4444Snapshot();
    }
    return result;
}
HRESULT BltAt(IDirectDrawSurface7* destination,RECT* destinationRect,IDirectDrawSurface7* source,RECT* sourceRect,DWORD flags,DDBLTFX* effects,const void* caller) {
    Surface *d,*s; BltFn original; PlainToken sb,db; std::uint64_t generation;
    {
        FpGuard fp; ErrorGuard errors; d=&Required(destination); s=Find(source); original=reinterpret_cast<BltFn>(d->original[5]); Invalidate(d,"Blt");
        Mutex guard(StateLock); db=Plain(Token(*d)); sb={}; generation=0; if(s) { sb=Plain(Token(*s)); generation=s->completed; }
    }
    ExceptionalOriginal scope(d);
    const HRESULT result=original(destination,destinationRect,source,sourceRect,flags,effects); scope.Returned();
    bool uploaded=false; std::uint32_t block=0;
    {
        FpGuard fp; ErrorGuard errors;
        {
            Mutex guard(StateLock);
            uploaded=Ready && SUCCEEDED(result) && reinterpret_cast<std::uintptr_t>(caller)==0x85DC18 && !destinationRect && !sourceRect && flags==DDBLT_WAIT && !effects &&
                s && d!=s && d->trusted && s->trusted && generation && s->completed==generation && Same(db,Token(*d)) && Same(sb,Token(*s)) &&
                Page(d->description) && Page(s->description) && d->description.dwWidth==s->description.dwWidth && CurrentIdentity(*s);
            if(uploaded) {
                d->uploaded=generation; d->block=s->block; d->blockAddress=s->blockAddress;
                d->texture=s->texture; d->job=s->job; d->producerCallback=s->producerCallback; block=d->block;
                GenerationJoin.verifiedUpload(Token(*s),Token(*d),generation);
            }
        }
        if(uploaded) Event("\"event\":\"staging-uploaded\",\"source\":\"%p\",\"source_lifetime\":%llu,\"source_epoch\":%llu,\"destination\":\"%p\",\"destination_lifetime\":%llu,\"destination_epoch\":%llu,\"generation\":%llu,\"block\":%u,\"hr\":%ld",source,sb.lifetime,sb.epoch,destination,db.lifetime,db.epoch,generation,block,result);
    }
    return result;
}
} // namespace

bool ReadMetadata(std::uintptr_t address,void* output,unsigned bytes) noexcept {
    if(!bytes) return true;
#ifdef BW_METADATA_TEST
    if(TestReadMetadata(address,output,bytes)) return true;
#endif
    if(!address || !output || std::uint64_t(address)+bytes>0x100000000ULL) return false;
    SIZE_T got=0; return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),output,bytes,&got) && got==bytes;
}
bool IsExecutable(std::uintptr_t address,DWORD base,DWORD bytes) noexcept {
    if(address<base || address>=std::uint64_t(base)+bytes) return false;
    MEMORY_BASIC_INFORMATION r={}; if(VirtualQuery(reinterpret_cast<void*>(address),&r,sizeof(r))!=sizeof(r) || r.State!=MEM_COMMIT || r.Type!=MEM_IMAGE || reinterpret_cast<std::uintptr_t>(r.AllocationBase)!=base || (r.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
    const auto p=r.Protect&0xff; return p==PAGE_EXECUTE || p==PAGE_EXECUTE_READ || p==PAGE_EXECUTE_READWRITE || p==PAGE_EXECUTE_WRITECOPY;
}
void Event(const char* format,...) noexcept {
    if(Log==INVALID_HANDLE_VALUE) return;
    char body[4096],line[4352]; va_list args; va_start(args,format);
    const int n=vsnprintf_s(body,sizeof(body),_TRUNCATE,format,args); va_end(args); if(n<0) return;
    LARGE_INTEGER qpc; QueryPerformanceCounter(&qpc);
    const int count=sprintf_s(line,"{\"tid\":%lu,\"qpc\":%lld,%s}\n",GetCurrentThreadId(),qpc.QuadPart,body); if(count<0) return;
    Mutex guard(LogLock); if(Events==EventCapacity) return; ++Events;
    DWORD written=0; (void)WriteFile(Log,line,static_cast<DWORD>(count),&written,nullptr);
}
void OpenHost(HANDLE log,DWORD wrapperBase,DWORD wrapperBytes,DWORD entryThread) noexcept { Log=log; WrapperBase=wrapperBase; WrapperBytes=wrapperBytes; EntryThread=entryThread; }
Router& NativeRouter() noexcept { return RouterState; }
bool HostReady() noexcept { return Ready; }

bool configureSynchronousGeneration(GenerationBackendQuery query) noexcept {
    FpGuard fp; ErrorGuard errors;
    if(GetCurrentThreadId()!=EntryThread) return false;
    const bool valid=query &&
        IsExecutable(reinterpret_cast<std::uintptr_t>(query),WrapperBase,WrapperBytes);
    Mutex guard(StateLock);
    GenerationJoin.revoke(); QueuedProof.clear();
    GenerationQuery=valid && Ready && DeviceState.trusted?query:nullptr;
    GenerationLandKey=0;
    ActiveLand.landKey=0;
    return GenerationQuery || !query;
}

bool readSynchronousGeneration(IDirect3DDevice7* device,IDirectDrawSurface7* receiver,
                               IDirect3DTexture9* backend,std::uintptr_t canonicalBlock,
                               generation_v1::Recipe& owned,generation_v1::LandInputs* land) noexcept {
    FpGuard fp; ErrorGuard errors;
    auto* surface=Find(receiver);
    Mutex guard(StateLock);
    generation_v1::CurrentStageZeroProof proof={};
    generation_v1::Recipe candidate={};
    if(!CurrentGenerationProofLocked(device,surface,backend,canonicalBlock,proof) ||
        !GenerationJoin.readyRecipe(proof,candidate) || candidate.identity.landKey!=ActiveLand.landKey) return false;
    if(land) *land=ActiveLand;
    owned=candidate;
    return true;
}

bool linkSynchronousGeneration(IDirect3DDevice7* device,IDirectDrawSurface7* receiver,
                               IDirect3DTexture9* backend,std::uintptr_t canonicalBlock,
                               generation_v1::GenerationIdentity registered,
                               bw_primary_terrain_v2::Context& context) noexcept {
    FpGuard fp; ErrorGuard errors;
    auto* surface=Find(receiver);
    Mutex guard(StateLock);
    generation_v1::CurrentStageZeroProof proof={};
    return CurrentGenerationProofLocked(device,surface,backend,canonicalBlock,proof) &&
        GenerationJoin.linkRegistered(proof,registered,context);
}

extern "C" HRESULT STDMETHODCALLTYPE MetadataSurfaceLock(IDirectDrawSurface7* receiver,RECT* rect,DDSURFACEDESC2* desc,DWORD flags,HANDLE event) {
    const auto caller=_ReturnAddress();
    Surface* s; LockSurfaceFn original;
    { FpGuard fp; ErrorGuard errors; s=&Required(receiver); original=reinterpret_cast<LockSurfaceFn>(s->original[25]);
      Invalidate(s,"Lock",s->queuedJob && reinterpret_cast<std::uintptr_t>(caller)==QueueLockReturn); if(Ready && GetCurrentThreadId()==EntryThread) MainAdapter.BeforeLock(receiver); }
    ExceptionalOriginal scope(s); const HRESULT result=original(receiver,rect,desc,flags,event); scope.Returned();
    {
        FpGuard fp; ErrorGuard errors; DDSURFACEDESC2 copy={};
        const bool hasDescription=SUCCEEDED(result) && desc && ReadMetadata(reinterpret_cast<std::uintptr_t>(desc),&copy,sizeof(copy));
        if(hasDescription) {
            { Mutex guard(StateLock); s->locked=!rect && !event && flags==0x821 && Page(copy); s->lockThread=GetCurrentThreadId(); }
            if(Ready && GetCurrentThreadId()==EntryThread) MainAdapter.AfterLock(receiver,rect,&copy,flags,event,result);
        }
        ObserveQueuedLock(s,caller,hasDescription?&copy:nullptr,result);
    }
    return result;
}
extern "C" HRESULT STDMETHODCALLTYPE MetadataSurfaceUnlock(IDirectDrawSurface7* s,RECT* rect) { const auto caller=_ReturnAddress(); return UnlockAt(s,rect,caller); }
extern "C" HRESULT STDMETHODCALLTYPE MetadataSurfaceBlt(IDirectDrawSurface7* d,RECT* dr,IDirectDrawSurface7* s,RECT* sr,DWORD f,DDBLTFX* fx) { const auto caller=_ReturnAddress(); return BltAt(d,dr,s,sr,f,fx,caller); }

namespace {
extern "C" HRESULT STDMETHODCALLTYPE SurfaceQuery(IDirectDrawSurface7* receiver,REFIID iid,void** output) {
    Surface* s; QueryFn original;
    { FpGuard fp; ErrorGuard errors; s=&Required(receiver); original=reinterpret_cast<QueryFn>(s->original[0]); }
    const HRESULT result=original(receiver,iid,output);
    { FpGuard fp; ErrorGuard errors; void* value=nullptr; if(SUCCEEDED(result) && output && ReadMetadata(reinterpret_cast<std::uintptr_t>(output),&value,4) && value && !(IsEqualIID(iid,IID_IDirectDrawSurface7) && value==receiver)) { Invalidate(s,"unknown-QI-alias"); Mutex guard(StateLock); s->trusted=false; } }
    return result;
}
extern "C" ULONG STDMETHODCALLTYPE SurfaceRelease(IDirectDrawSurface7* receiver) {
    Surface* s; ReleaseSurfaceFn original;
    { FpGuard fp; ErrorGuard errors; s=&Required(receiver); original=reinterpret_cast<ReleaseSurfaceFn>(s->original[2]); }
    const ULONG result=original(receiver);
    { FpGuard fp; ErrorGuard errors; if(!result) { Invalidate(s,"zero-selected-interface-count"); Mutex guard(StateLock); s->trusted=false; } }
    return result;
}
#define SURFACE_MUTATOR(Name,Slot,Signature,Arguments) \
    extern "C" HRESULT STDMETHODCALLTYPE Name Signature { \
        using Fn=HRESULT (STDMETHODCALLTYPE*) Signature; Fn original; Surface* record; \
        { FpGuard fp; ErrorGuard errors; record=&Required(s); original=reinterpret_cast<Fn>(record->original[Slot]); Invalidate(record,#Name); if(Slot==23 || Slot==39 || Slot==12 || Slot==9) { Mutex guard(StateLock); record->trusted=false; } } \
        ExceptionalOriginal scope(record); const HRESULT result=original Arguments; scope.Returned(); return result; }
SURFACE_MUTATOR(SurfaceRestore,27,(IDirectDrawSurface7* s),(s))
SURFACE_MUTATOR(SurfaceBltFast,7,(IDirectDrawSurface7* s,DWORD x,DWORD y,IDirectDrawSurface7* source,RECT* rect,DWORD flags),(s,x,y,source,rect,flags))
SURFACE_MUTATOR(SurfaceBltBatch,6,(IDirectDrawSurface7* s,DDBLTBATCH* batch,DWORD count,DWORD flags),(s,batch,count,flags))
SURFACE_MUTATOR(SurfaceGetDc,17,(IDirectDrawSurface7* s,HDC* dc),(s,dc))
SURFACE_MUTATOR(SurfaceReleaseDc,26,(IDirectDrawSurface7* s,HDC dc),(s,dc))
SURFACE_MUTATOR(SurfaceSetDesc,39,(IDirectDrawSurface7* s,DDSURFACEDESC2* desc,DWORD flags),(s,desc,flags))
SURFACE_MUTATOR(SurfaceSetPalette,31,(IDirectDrawSurface7* s,IDirectDrawPalette* palette),(s,palette))
SURFACE_MUTATOR(SurfaceInitialize,23,(IDirectDrawSurface7* s,IDirectDraw* draw,DDSURFACEDESC2* desc),(s,draw,desc))
SURFACE_MUTATOR(SurfaceColorKey,29,(IDirectDrawSurface7* s,DWORD flags,DDCOLORKEY* key),(s,flags,key))
SURFACE_MUTATOR(SurfaceGetAttached,12,(IDirectDrawSurface7* s,DDSCAPS2* caps,IDirectDrawSurface7** attached),(s,caps,attached))
SURFACE_MUTATOR(SurfaceEnumAttached,9,(IDirectDrawSurface7* s,void* context,LPDDENUMSURFACESCALLBACK7 callback),(s,context,callback))
#undef SURFACE_MUTATOR
void RevokeSurfaceAlias(Surface* s) noexcept { Invalidate(s,"surface-alias-or-storage-relation"); if(s) { Mutex guard(StateLock); s->trusted=false; } }
extern "C" HRESULT STDMETHODCALLTYPE SurfaceAddAttached(IDirectDrawSurface7* s,IDirectDrawSurface7* attached) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,IDirectDrawSurface7*); Fn original;
    { FpGuard fp; ErrorGuard errors; auto& record=Required(s); original=reinterpret_cast<Fn>(record.original[3]); RevokeSurfaceAlias(&record); RevokeSurfaceAlias(Find(attached)); }
    return original(s,attached);
}
extern "C" HRESULT STDMETHODCALLTYPE SurfaceDeleteAttached(IDirectDrawSurface7* s,DWORD flags,IDirectDrawSurface7* attached) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,DWORD,IDirectDrawSurface7*); Fn original;
    { FpGuard fp; ErrorGuard errors; auto& record=Required(s); original=reinterpret_cast<Fn>(record.original[8]); RevokeSurfaceAlias(&record); RevokeSurfaceAlias(Find(attached)); }
    return original(s,flags,attached);
}
extern "C" HRESULT STDMETHODCALLTYPE SurfaceFlip(IDirectDrawSurface7* s,IDirectDrawSurface7* target,DWORD flags) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,IDirectDrawSurface7*,DWORD); Fn original;
    { FpGuard fp; ErrorGuard errors; auto& record=Required(s); original=reinterpret_cast<Fn>(record.original[11]); RevokeSurfaceAlias(&record); RevokeSurfaceAlias(Find(target)); }
    return original(s,target,flags);
}
extern "C" HRESULT STDMETHODCALLTYPE SurfaceOverlay(IDirectDrawSurface7* s,RECT* sr,IDirectDrawSurface7* d,RECT* dr,DWORD flags,DDOVERLAYFX* effects) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,RECT*,IDirectDrawSurface7*,RECT*,DWORD,DDOVERLAYFX*); Fn original;
    { FpGuard fp; ErrorGuard errors; auto& record=Required(s); original=reinterpret_cast<Fn>(record.original[33]); RevokeSurfaceAlias(&record); RevokeSurfaceAlias(Find(d)); }
    return original(s,sr,d,dr,flags,effects);
}
extern "C" HRESULT STDMETHODCALLTYPE SurfaceParent(IDirectDrawSurface7* s,void** output) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDrawSurface7*,void**); Fn original;
    { FpGuard fp; ErrorGuard errors; original=reinterpret_cast<Fn>(Required(s).original[36]); }
    const HRESULT result=original(s,output);
    { FpGuard fp; ErrorGuard errors; void* parent=nullptr; if(SUCCEEDED(result) && output && ReadMetadata(reinterpret_cast<std::uintptr_t>(output),&parent,4) && parent && parent!=Draw.receiver) RevokeAll("unknown-surface-parent-factory-alias"); }
    return result;
}
extern "C" HRESULT STDMETHODCALLTYPE FactoryCreate(IDirectDraw7* draw,DDSURFACEDESC2* desc,IDirectDrawSurface7** output,IUnknown* outer) {
    const auto caller=_ReturnAddress();
    CreateSurfaceFn original; DDSURFACEDESC2 request; bool ownedBacking;
    { FpGuard fp; ErrorGuard errors; if(draw!=Draw.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<CreateSurfaceFn>(Draw.original[6]);
      request={};
      ownedBacking=desc && ReadMetadata(reinterpret_cast<std::uintptr_t>(desc),&request,sizeof(request)) && request.dwSize==sizeof(request) && !(request.dwFlags&DDSD_LPSURFACE); }
    const HRESULT result=original(draw,desc,output,outer);
    { FpGuard fp; ErrorGuard errors; const DWORD nativeError=GetLastError(); IDirectDrawSurface7* s=nullptr;
      if(Ready && Draw.trusted && ownedBacking && FAILED(result)) Event("\"event\":\"native-create-failed\",\"factory_return\":\"%p\",\"native_hr\":%ld,\"native_last_error\":%lu,\"request_flags\":%lu,\"width\":%lu,\"height\":%lu,\"caps\":%lu,\"bits\":%lu",caller,result,nativeError,request.dwFlags,request.dwWidth,request.dwHeight,request.ddsCaps.dwCaps,request.ddpfPixelFormat.dwRGBBitCount);
      if(Ready && Draw.trusted && ownedBacking && SUCCEEDED(result) && !outer && output && ReadMetadata(reinterpret_cast<std::uintptr_t>(output),&s,4) && s) {
          CaptureDiagnostic diagnostic;
          try { if(!CaptureSurface(s,caller,reinterpret_cast<std::uintptr_t>(output),diagnostic)) LogRefusal(s,caller,diagnostic,result); }
          catch(...) { Refused(diagnostic,Refusal::Exception,"observer-discovery-exception",GetLastError()); LogRefusal(s,caller,diagnostic,result); }
      } }
    return result;
}
extern "C" HRESULT STDMETHODCALLTYPE FactoryQuery(IDirectDraw7* draw,REFIID iid,void** output) {
    QueryFn original; { FpGuard fp; ErrorGuard errors; if(draw!=Draw.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<QueryFn>(Draw.original[0]); }
    const HRESULT result=original(draw,iid,output);
    { FpGuard fp; ErrorGuard errors; void* value=nullptr; if(SUCCEEDED(result) && output && ReadMetadata(reinterpret_cast<std::uintptr_t>(output),&value,4) && value && !(IsEqualIID(iid,IID_IDirectDraw7) && value==draw)) { Draw.trusted=false; RevokeAll("unknown-factory-QI-alias"); } }
    return result;
}
extern "C" ULONG STDMETHODCALLTYPE FactoryRelease(IDirectDraw7* draw) {
    ReleaseFn original; { FpGuard fp; ErrorGuard errors; if(draw!=Draw.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<ReleaseFn>(Draw.original[2]); }
    const ULONG result=original(draw); { FpGuard fp; ErrorGuard errors; if(!result) { Draw.trusted=false; RevokeAll("factory-selected-interface-zero-count"); } } return result;
}
extern "C" HRESULT STDMETHODCALLTYPE FactoryRestore(IDirectDraw7* draw) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDraw7*); Fn original;
    { FpGuard fp; ErrorGuard errors; if(draw!=Draw.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<Fn>(Draw.original[25]); unsigned count; { Mutex guard(StateLock); count=SurfaceCount; } for(unsigned i=0;i<count;++i) Invalidate(&Surfaces[i],"RestoreAllSurfaces"); }
    return original(draw);
}
extern "C" HRESULT STDMETHODCALLTYPE FactoryDuplicate(IDirectDraw7* draw,IDirectDrawSurface7* source,IDirectDrawSurface7** output) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirectDraw7*,IDirectDrawSurface7*,IDirectDrawSurface7**); Fn original;
    { FpGuard fp; ErrorGuard errors; if(draw!=Draw.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<Fn>(Draw.original[7]); auto* s=Find(source); Invalidate(s,"DuplicateSurface"); if(s) { Mutex guard(StateLock); s->trusted=false; } }
    return original(draw,source,output);
}
extern "C" HRESULT STDMETHODCALLTYPE DeviceQuery(IDirect3DDevice7* device,REFIID iid,void** output) {
    QueryFn original; { FpGuard fp; ErrorGuard errors; if(device!=DeviceState.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<QueryFn>(DeviceState.original[0]); }
    const HRESULT result=original(device,iid,output);
    { FpGuard fp; ErrorGuard errors; void* value=nullptr; if(SUCCEEDED(result) && output && ReadMetadata(reinterpret_cast<std::uintptr_t>(output),&value,4) && value && !(IsEqualIID(iid,IID_IDirect3DDevice7) && value==device)) { DeviceState.trusted=false; RevokeAll("unknown-device-QI-alias"); } }
    return result;
}
extern "C" ULONG STDMETHODCALLTYPE DeviceRelease(IDirect3DDevice7* device) {
    ReleaseFn original; { FpGuard fp; ErrorGuard errors; if(device!=DeviceState.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<ReleaseFn>(DeviceState.original[2]); }
    const ULONG result=original(device); { FpGuard fp; ErrorGuard errors; if(!result) { DeviceState.trusted=false; RevokeAll("device-selected-interface-zero-count"); } } return result;
}
extern "C" HRESULT STDMETHODCALLTYPE DeviceTexture(IDirect3DDevice7* device,DWORD stage,IDirectDrawSurface7* receiver) {
    SetTextureFn original; Surface* s; PlainToken token; std::uint64_t generation;
    GenerationStageZeroCall generationCall;
    { FpGuard fp; ErrorGuard errors; token={}; generation=0; if(device!=DeviceState.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<SetTextureFn>(DeviceState.original[35]); generationCall.Begin(stage); s=Find(receiver); if(s) { Mutex guard(StateLock); token=Plain(Token(*s)); generation=s->uploaded; } }
    const HRESULT result=original(device,stage,receiver);
    generationCall.Returned();
    {
        FpGuard fp; ErrorGuard errors; bool bound=false; std::uint32_t block=0;
        { Mutex guard(StateLock); bound=Ready && DeviceState.trusted && SUCCEEDED(result) && s && s->trusted && generation && generation==s->uploaded && Same(token,Token(*s)) && CurrentIdentity(*s) && generation!=s->lastBound;
          if(bound) { s->lastBound=generation; block=s->block; } }
        if(bound) Event("\"event\":\"bound-terrain-lineage\",\"surface\":\"%p\",\"lifetime\":%llu,\"epoch\":%llu,\"generation\":%llu,\"block\":%u,\"stage\":%lu,\"hr\":%ld,\"pixels_read\":false",receiver,token.lifetime,token.epoch,generation,block,stage,result);
        if(!stage && SUCCEEDED(result))
            ObserveGenerationStageZero(device,receiver,s,token,generation,result,generationCall);
    }
    return result;
}
extern "C" HRESULT STDMETHODCALLTYPE DeviceRenderTarget(IDirect3DDevice7* device,IDirectDrawSurface7* target,DWORD flags) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,IDirectDrawSurface7*,DWORD); Fn original;
    { FpGuard fp; ErrorGuard errors; if(device!=DeviceState.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<Fn>(DeviceState.original[8]); auto* s=Find(target); Invalidate(s,"render-target"); if(s) { Mutex guard(StateLock); s->trusted=false; } }
    return original(device,target,flags);
}
extern "C" HRESULT STDMETHODCALLTYPE DeviceLoad(IDirect3DDevice7* device,IDirectDrawSurface7* destination,POINT* point,IDirectDrawSurface7* source,RECT* rect,DWORD flags) {
    using Fn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,IDirectDrawSurface7*,POINT*,IDirectDrawSurface7*,RECT*,DWORD); Fn original;
    { FpGuard fp; ErrorGuard errors; if(device!=DeviceState.receiver) __fastfail(FAST_FAIL_INVALID_ARG); original=reinterpret_cast<Fn>(DeviceState.original[43]); Invalidate(Find(destination),"DeviceLoad"); }
    return original(device,destination,point,source,rect,flags);
}
} // namespace
extern "C" __declspec(noinline) int __fastcall MetadataProducerEntry(std::uint16_t* data,std::int32_t pitch,std::uint32_t block) {
    const auto caller=_ReturnAddress();
    {
        FpGuard fp; ErrorGuard errors;
        auto count=ProducerEntries.load();
        while(count!=0xFFFFFFFFu && !ProducerEntries.compare_exchange_weak(count,count+1)) {}
        if(count<ProducerEventCapacity) {
            const unsigned phase=!Ready?0u:GetCurrentThreadId()==EntryThread?1u:2u;
            Event("\"event\":\"producer-router-entry\",\"count\":%u,\"phase_id\":%u,\"caller\":\"%p\",\"pixels_read\":false",count+1,phase,caller);
        }
    }
    // Restore incoming FP/errors before entering the immutable router. It owns
    // original-once routing. Its result/FP/errors leave this boundary unchanged.
    return RoutingProducer(data,pitch,block);
}
#ifdef BW_METADATA_TEST
bool BootstrapForTest() noexcept { return Bootstrap(nullptr); }
CloneStats CloneStatsForTest() noexcept { return Tables.Stats(); }
void CloneFailureForTest(CloneFailure value) noexcept { TestFailure=value; }
unsigned SurfaceAttemptsForTest() noexcept { Mutex guard(StateLock); return SurfaceAttempts; }
unsigned StagingAttemptsForTest(unsigned role) noexcept { Mutex guard(StateLock); return role<StagingRoleCount?StagingAttempts[role]:0; }
bool CaptureSurfaceForSiteForTest(IDirectDrawSurface7* receiver,std::uintptr_t caller,std::uintptr_t slot) {
    FpGuard fp; ErrorGuard errors; CaptureDiagnostic diagnostic;
    const bool captured=CaptureSurface(receiver,reinterpret_cast<void*>(caller),slot,diagnostic);
    if(!captured) LogRefusal(receiver,reinterpret_cast<void*>(caller),diagnostic,S_OK);
    return captured;
}
HRESULT UnlockAtForTest(IDirectDrawSurface7* s,RECT* r,const void* caller) { return UnlockAt(s,r,caller); }
HRESULT BltAtForTest(IDirectDrawSurface7* d,RECT* dr,IDirectDrawSurface7* s,RECT* sr,DWORD f,DDBLTFX* fx,const void* caller) { return BltAt(d,dr,s,sr,f,fx,caller); }
#endif
} // namespace bw_live_metadata
