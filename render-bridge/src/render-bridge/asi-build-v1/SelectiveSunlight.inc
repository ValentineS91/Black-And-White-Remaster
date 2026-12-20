// Exact early-campaign F-only appearance experiment; default off.
static bool EnableSelectiveSunlight=false;
static IDirect3DDevice7* SunlightDevice=nullptr;
static LONG SunlightMaxEvents=1024,SunlightEvents=0;
static bool SunlightCapReported=false;
static volatile LONG SunlightGetCalls;
static SRWLOCK SunlightLock=SRWLOCK_INIT;
using GetLight7Fn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,DWORD,LPD3DLIGHT7);
struct SunlightShadow {
    bool active=false;
    LONG version=0;
    D3DLIGHT7 native={},submitted={};
};
static SunlightShadow SunlightLast;
static bool SunlightFiniteColor(const D3DCOLORVALUE& c) {
    return std::isfinite(c.r)&&std::isfinite(c.g)&&std::isfinite(c.b)&&std::isfinite(c.a);
}
static bool SunlightZeroColor(const D3DCOLORVALUE& c) {
    return c.r==0 && c.g==0 && c.b==0 && c.a==0;
}
static bool SunlightMatches(IDirect3DDevice7* device,DWORD index,void* caller,
        bool readable,const D3DLIGHT7& light) {
    DWORD rangeBits=0; memcpy(&rangeBits,&light.dvRange,sizeof(rangeBits));
    return EnableSelectiveSunlight && device==SunlightDevice && index==0 && readable &&
        (caller==reinterpret_cast<void*>(0x0082f24b) || caller==reinterpret_cast<void*>(0x0081e230)) &&
        light.dltType==D3DLIGHT_POINT &&
        light.dvPosition.x==-500000 && light.dvPosition.y==500000 && light.dvPosition.z==-500000 &&
        rangeBits==0x5f7fffff && light.dvAttenuation0==1 && light.dvAttenuation1==0 && light.dvAttenuation2==0 &&
        light.dvDirection.x==0 && light.dvDirection.y==0 && light.dvDirection.z==0 &&
        SunlightZeroColor(light.dcvSpecular) && SunlightFiniteColor(light.dcvDiffuse) && SunlightFiniteColor(light.dcvAmbient) &&
        light.dvFalloff==0 && light.dvTheta==0 && light.dvPhi==0;
}
static D3DLIGHT7 SunlightTranslated(const D3DLIGHT7& native) {
    D3DLIGHT7 submitted=native;
    submitted.dltType=D3DLIGHT_DIRECTIONAL;
    // normalize(-F) at world origin. Exact F predicate makes this constant
    // (unless [sky] sun=1).
    constexpr float axis=0.5773502691896257645f;
    submitted.dvDirection={axis,-axis,axis};
    if(sky_time::driveSun) {
        // [sky] sun=1: direction and colour from the game's clock (SkyTime.inc).
        float toward[3], colour[3];
        sky_time::Sun(toward,colour);
        submitted.dvDirection={-toward[0],-toward[1],-toward[2]};
        submitted.dcvDiffuse={colour[0],colour[1],colour[2],1.f};
    }
    return submitted;
}
static void UpdateSunlightShadow(IDirect3DDevice7* device,DWORD index,HRESULT result,
        bool translated,const D3DLIGHT7& native,const D3DLIGHT7& submitted) {
    if(!EnableSelectiveSunlight || device!=SunlightDevice || index || FAILED(result)) return;
    AcquireSRWLockExclusive(&SunlightLock);
    ++SunlightLast.version;
    // Only a proven S_OK translated submission permits later restoration.
    SunlightLast.active=translated && result==S_OK;
    if(SunlightLast.active) { SunlightLast.native=native; SunlightLast.submitted=submitted; }
    ReleaseSRWLockExclusive(&SunlightLock);
}
static bool ReserveSunlightLog() {
    // Called while holding LogLock; cap affects logging only, never dispatch.
    if(SunlightEvents>=SunlightMaxEvents) {
        if(!SunlightCapReported) {
            fprintf(LogFile,"{\"event\":\"sunlight-log-cap\",\"max_events\":%ld}\n",SunlightMaxEvents);
            SunlightCapReported=true; fflush(LogFile);
        }
        return false;
    }
    ++SunlightEvents; return true;
}
static void LogSunlightSet(IDirect3DDevice7* device,DWORD index,void* caller,LONG ordinal,
        HRESULT result,bool readable,bool translated,const D3DLIGHT7& native,const D3DLIGHT7& submitted,
        const void* originalPointer,const void* submittedPointer) {
    if(!EnableSelectiveSunlight || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    if(ReserveSunlightLog()) {
        fprintf(LogFile,"{\"event\":\"sunlight-set\",\"frame\":%ld,\"device\":\"%p\","
            "\"slot\":%lu,\"caller\":\"%p\",\"set_ordinal\":%ld,\"result\":%ld,"
            "\"translated\":%s,\"original_pointer\":\"%p\",\"submitted_pointer\":\"%p\",\"native\":",
            InterlockedCompareExchange(&Frames,0,0),device,index,caller,ordinal,result,
            translated?"true":"false",originalPointer,submittedPointer);
        if(readable) LightPayload(native); else fprintf(LogFile,"null");
        fprintf(LogFile,",\"submitted\":");
        if(readable) LightPayload(submitted); else fprintf(LogFile,"null");
        fprintf(LogFile,"}\n"); fflush(LogFile);
    }
    ReleaseSRWLockExclusive(&LogLock);
}
static HRESULT STDMETHODCALLTYPE TraceGetLight7(IDirect3DDevice7* device,DWORD index,LPD3DLIGHT7 light) {
    if(bw_compare::Original()) return reinterpret_cast<GetLight7Fn>(OriginalTable[19])(device,index,light);
    void* caller=_ReturnAddress();
    const DWORD entryError=GetLastError();
    const LONG ordinal=InterlockedIncrement(&SunlightGetCalls);
    SunlightShadow before;
    if(EnableSelectiveSunlight && device==SunlightDevice && !index) {
        AcquireSRWLockShared(&SunlightLock); before=SunlightLast; ReleaseSRWLockShared(&SunlightLock);
    }
    SetLastError(entryError);
    const HRESULT result=reinterpret_cast<GetLight7Fn>(OriginalTable[19])(device,index,light);
    const DWORD resultError=GetLastError();
    D3DLIGHT7 actual={}; SIZE_T bytes=0;
    const bool readable=result==S_OK && light && ReadProcessMemory(GetCurrentProcess(),light,&actual,sizeof(actual),&bytes) && bytes==sizeof(actual);
    bool restored=false,versionUnchanged=false;
    if(before.active && readable && memcmp(&actual,&before.submitted,sizeof(actual))==0) {
        AcquireSRWLockShared(&SunlightLock);
        versionUnchanged=SunlightLast.version==before.version;
        // The original S_OK getter has already written this caller output.
        // Concurrent caller buffer lifetime/re-entrant D3D mutation is outside
        // this single-thread observed experiment's roundtrip guarantee.
        if(versionUnchanged) { memcpy(light,&before.native,sizeof(*light)); restored=true; }
        ReleaseSRWLockShared(&SunlightLock);
    }
    if(EnableSelectiveSunlight && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        if(ReserveSunlightLog()) {
            fprintf(LogFile,"{\"event\":\"sunlight-get\",\"device\":\"%p\",\"slot\":%lu,"
                "\"caller\":\"%p\",\"get_ordinal\":%ld,\"result\":%ld,\"native_output_restored\":%s,"
                "\"shadow_version_unchanged\":%s,\"returned_payload\":",device,index,caller,ordinal,result,
                restored?"true":"false",versionUnchanged?"true":"false");
            if(readable) LightPayload(restored?before.native:actual); else fprintf(LogFile,"null");
            fprintf(LogFile,"}\n"); fflush(LogFile);
        }
        ReleaseSRWLockExclusive(&LogLock);
    }
    SetLastError(resultError); return result;
}
