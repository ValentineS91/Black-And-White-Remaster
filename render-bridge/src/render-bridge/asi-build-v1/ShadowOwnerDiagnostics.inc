// Opt-in read-only owner observation on the existing indexed draw ingress.
#include <cerrno>
#include <initializer_list>
#include "ShadowOwnerIdentity.h"
static bool ShadowOwnerEnabled=false;
static LONG ShadowOwnerStart=0,ShadowOwnerInterval=97,ShadowOwnerMaxEvents=64;
static volatile LONG ShadowOwnerAttempts=0,ShadowOwnerEvents=0;
static SRWLOCK ShadowOwnerLock=SRWLOCK_INIT;
static LONG ShadowOwnerLastAcceptedFrame=-1;
static uint32_t ShadowOwnerSeen[64][3]={};
static unsigned ShadowOwnerSeenCount=0;
static bool ShadowOwnerRefusalSeen[14]={},ShadowOwnerCap=false;
static thread_local unsigned ShadowOwnerDepth=0;
#ifdef BW_SHADOW_TEST
static uint32_t ShadowOwnerRootAddress=0xfaa7e0,ShadowOwnerMaterialAddress=0xeca64c;
#else
static constexpr uint32_t ShadowOwnerRootAddress=0xfaa7e0,ShadowOwnerMaterialAddress=0xeca64c;
#endif
struct ShadowOwnerGuard {
    alignas(16) unsigned char fx[512];DWORD error;int ownErrno;
    __declspec(noinline) ShadowOwnerGuard() {
        _fxsave(fx);error=GetLastError();ownErrno=errno;
        __asm { fninit }
        _mm_setcsr(0x1f80);
    }
    __declspec(noinline) ~ShadowOwnerGuard() { errno=ownErrno;SetLastError(error);_fxrstor(fx); }
};
struct ShadowOwnerScope { ShadowOwnerScope(){++ShadowOwnerDepth;}~ShadowOwnerScope(){--ShadowOwnerDepth;} };
struct ShadowOwnerRead {
    bool operator()(uint32_t address,void* output,size_t size) const {
        if(address<0x10000 || !size || size>2048 || address>UINT32_MAX-size)return false;
        uintptr_t current=address,end=uintptr_t(address)+size;
        while(current<end) {
            MEMORY_BASIC_INFORMATION m={};
            if(VirtualQuery(reinterpret_cast<void*>(current),&m,sizeof(m))!=sizeof(m) ||
               m.State!=MEM_COMMIT || (m.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
            const DWORD p=m.Protect&0xff;
            if(p!=PAGE_READONLY && p!=PAGE_READWRITE && p!=PAGE_WRITECOPY)return false;
            const uintptr_t next=reinterpret_cast<uintptr_t>(m.BaseAddress)+m.RegionSize;
            if(next<=current)return false;current=next<end?next:end;
        }
        __try { std::memcpy(output,reinterpret_cast<void*>(uintptr_t(address)),size);return true; }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
};
static bool ShadowOwnerDescriptor(const DDSURFACEDESC2& d) {
    const auto& p=d.ddpfPixelFormat;
    return d.dwSize==sizeof(d) && d.dwWidth==32 && d.dwHeight==32 &&
        p.dwFlags==(DDPF_RGB|DDPF_ALPHAPIXELS) && !p.dwFourCC && p.dwRGBBitCount==16 &&
        p.dwRBitMask==0xf00 && p.dwGBitMask==0xf0 && p.dwBBitMask==0xf && p.dwRGBAlphaBitMask==0xf000 &&
        (d.ddsCaps.dwCaps&DDSCAPS_TEXTURE);
}
static void ShadowOwnerConfigure(const wchar_t* configuration) {
    ShadowOwnerEnabled=GetPrivateProfileIntW(L"diagnostics",L"shadow_owner_trace",0,configuration)!=0;
    ShadowOwnerStart=LONG(GetPrivateProfileIntW(L"diagnostics",L"shadow_owner_start_scene",0,configuration));
    if(ShadowOwnerStart<0 || ShadowOwnerStart>1000000)ShadowOwnerStart=0;
    ShadowOwnerInterval=LONG(GetPrivateProfileIntW(L"diagnostics",L"shadow_owner_interval",97,configuration));
    if(ShadowOwnerInterval<1 || ShadowOwnerInterval>10000)ShadowOwnerInterval=97;
    ShadowOwnerMaxEvents=LONG(GetPrivateProfileIntW(L"diagnostics",L"shadow_owner_max_events",64,configuration));
    if(ShadowOwnerMaxEvents<1 || ShadowOwnerMaxEvents>64)ShadowOwnerMaxEvents=64;
}
static void ShadowOwnerRecord(shadow_owner::Reason reason,LONG frame,const shadow_owner::Identity& i,
        const shadow_owner::Fingerprint& f,HRESULT textureHr,HRESULT descHr,bool first) {
    if(!LogFile)return;AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile,"{\"event\":\"shadow-owner\",\"scene_request\":%ld,\"reason\":\"%s\",\"first_observed_identity\":%s,"
        "\"first_upload_claim\":false,\"root_global\":\"00FAA7E0\",\"owner_source\":\"native-shadow-list\",\"list_head\":\"%08x\",\"list_count\":%u,\"list_index\":%u,\"record\":\"%08x\","
        "\"material\":\"%08x\",\"current_material\":\"%08x\",\"texture\":\"%08x\",\"cpu_object\":\"%08x\",\"cpu_address_historical\":\"%08x\","
        "\"vram_record\":\"%08x\",\"surface\":\"%08x\",\"pose_object_record464\":\"%08x\",\"active_record08\":%u,\"alpha_scale_record10\":%u,"
        "\"raw_record14\":%u,\"get_texture_hr\":%ld,\"desc_hr\":%ld,\"packed_fnv64\":\"%016llx\","
        "\"canonical_rgba_fnv64\":\"%016llx\",\"fingerprint_is_remix_hash\":false,\"nonzero_rgb_texels\":%u,"
        "\"nonzero_border_texels\":%u,\"alpha_nibble_histogram\":[",
        frame,shadow_owner::Name(reason),first?"true":"false",i.listHead,i.listCount,i.listIndex,i.record,i.material,i.currentMaterial,i.texture,i.memory,i.pixels,
        i.vram,i.surface,i.poseObject,i.active,i.opacity,i.attenuation,textureHr,descHr,
        static_cast<unsigned long long>(f.packedFnv),static_cast<unsigned long long>(f.rgbaFnv),f.nonzeroRgb,f.nonzeroBorder);
    for(unsigned n=0;n<16;n++)fprintf(LogFile,"%s%u",n?",":"",f.alpha[n]);
    fputs("],\"shadow_projection_float_bits\":[",LogFile);
    for(unsigned n=0;n<12;n++)fprintf(LogFile,"%s%u",n?",":"",i.shadowProjectionBits[n]);
    fputs("]}\n",LogFile);fflush(LogFile);ReleaseSRWLockExclusive(&LogLock);
}
static __declspec(noinline) void ShadowOwnerObserve(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,
        const void* vertices,DWORD count,DWORD indexCount,void* caller) {
    if(!ShadowOwnerEnabled)return;
    // First added call in enabled path: save legacy FP before getters, queries, hashing or logging.
    ShadowOwnerGuard guard;
    if(ShadowOwnerDepth || !LogFile || !device || type!=D3DPT_TRIANGLELIST ||
       reinterpret_cast<uintptr_t>(caller)!=0x82f919 || reinterpret_cast<uintptr_t>(vertices)!=0xe437e0 ||
       fvf!=0x1c4 || !count || count>4096 || !indexCount || indexCount>65536)return;
    ShadowOwnerScope scope;const LONG frame=InterlockedCompareExchange(&Frames,0,0);
    if(frame<ShadowOwnerStart || ((frame-ShadowOwnerStart)%ShadowOwnerInterval)!=0)return;
    AcquireSRWLockExclusive(&ShadowOwnerLock);
    const bool skip=ShadowOwnerEvents>=ShadowOwnerMaxEvents || ShadowOwnerAttempts>=4096 || ShadowOwnerLastAcceptedFrame==frame;
    const bool capped=ShadowOwnerEvents>=ShadowOwnerMaxEvents || ShadowOwnerAttempts>=4096;
    const bool capEvent=capped && !ShadowOwnerCap;
    if(capEvent)ShadowOwnerCap=true;
    if(!skip)++ShadowOwnerAttempts;
    const LONG attempts=ShadowOwnerAttempts,events=ShadowOwnerEvents;
    ReleaseSRWLockExclusive(&ShadowOwnerLock);
    if(capEvent) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"shadow-owner-cap\",\"attempts\":%ld,\"accepted_events\":%ld,\"coverage_incomplete\":true}\n",attempts,events);
        fflush(LogFile);ReleaseSRWLockExclusive(&LogLock);
    }
    if(skip)return;
    ShadowOwnerRead read;shadow_owner::Identity identity;shadow_owner::Fingerprint fingerprint;
    auto reason=shadow_owner::Identify(read,ShadowOwnerRootAddress,ShadowOwnerMaterialAddress,identity);
    HRESULT textureHr=E_FAIL,descHr=E_FAIL;
    if(reason==shadow_owner::Reason::Accepted) {
        IDirectDrawSurface7* bound=nullptr;textureHr=device->GetTexture(0,&bound);
        if(FAILED(textureHr) || !bound || reinterpret_cast<uintptr_t>(bound)!=identity.surface)
            reason=shadow_owner::Reason::SurfaceMismatch;
        else {
            DDSURFACEDESC2 desc={};desc.dwSize=sizeof(desc);descHr=bound->GetSurfaceDesc(&desc);
            if(FAILED(descHr) || !ShadowOwnerDescriptor(desc))reason=shadow_owner::Reason::Descriptor;
        }
        // Typed getter's successful reference only; do not retain a COM receiver or mapped pointer.
        if(SUCCEEDED(textureHr) && bound)bound->Release();
        if(reason==shadow_owner::Reason::Accepted)
            reason=shadow_owner::CopyFingerprint(read,identity,ShadowOwnerRootAddress,ShadowOwnerMaterialAddress,fingerprint);
    }
    bool emit=false,first=false;AcquireSRWLockExclusive(&ShadowOwnerLock);
    if(reason==shadow_owner::Reason::Accepted && ShadowOwnerEvents<ShadowOwnerMaxEvents && ShadowOwnerLastAcceptedFrame!=frame) {
        first=true;for(unsigned n=0;n<ShadowOwnerSeenCount;n++)
            if(ShadowOwnerSeen[n][0]==identity.record && ShadowOwnerSeen[n][1]==identity.texture && ShadowOwnerSeen[n][2]==identity.surface)first=false;
        if(first && ShadowOwnerSeenCount<64) {
            auto& s=ShadowOwnerSeen[ShadowOwnerSeenCount++];s[0]=identity.record;s[1]=identity.texture;s[2]=identity.surface;
        }
        ShadowOwnerLastAcceptedFrame=frame;++ShadowOwnerEvents;emit=true;
    } else if(reason!=shadow_owner::Reason::Accepted && unsigned(reason)<14 && !ShadowOwnerRefusalSeen[unsigned(reason)]) {
        ShadowOwnerRefusalSeen[unsigned(reason)]=true;emit=true;
    }
    ReleaseSRWLockExclusive(&ShadowOwnerLock);
    if(emit)ShadowOwnerRecord(reason,frame,identity,fingerprint,textureHr,descHr,first);
}
