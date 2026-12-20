// v3 read-only role instrumentation. Included after the inherited LightPayload.
static constexpr size_t GetRenderState7Slot=21, GetLightEnable7Slot=45;
using GetRenderState7Fn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,D3DRENDERSTATETYPE,LPDWORD);
using GetLightEnable7Fn=HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*,DWORD,BOOL*);
static bool EnableLightRoles=false;
static LONG LightRoleMaxEvents=8192, LightRoleDrawsPerFrame=512, LightRoleStartFrame=0;
static SRWLOCK LightRoleLock=SRWLOCK_INIT;
static IDirect3DDevice7* LightRoleDevice=nullptr;
static volatile LONG LightRoleDrawOrdinal, LightRoleBaselineAttempted;
static LONG LightRoleFrame=0, LightRoleFrameDraws=0, LightRoleReserved=0;
static bool LightRoleFrameCapReported=false, LightRoleGlobalCapReported=false;
struct LightRoleState {
    bool lightKnown=false, enableKnown=false;
    D3DLIGHT7 light={};
    LONG setOrdinal=0, setFrame=0, enableOrdinal=0, enableFrame=0, enableVersion=0;
    void* setCaller=nullptr;
    void* enableCaller=nullptr;
    BOOL enabled=FALSE;
    const char* enableSource="unknown";
};
static LightRoleState LightRoleLatest;
static bool LightRolesActive() {
    return EnableLightRoles && EnableLightDiagnostics && EnableLightBursts;
}
static LONG ClampRoleLimit(UINT value,UINT maximum,bool zeroAllowed=false) {
    return LONG(value<(zeroAllowed?0u:1u)?1u:(value>maximum?maximum:value));
}
static void ObserveRoleSet(IDirect3DDevice7* device,DWORD index,void* caller,
        LONG ordinal,LONG frame,HRESULT result,bool readable,const D3DLIGHT7& light) {
    if(!LightRolesActive() || device!=LightRoleDevice || index || FAILED(result)) return;
    AcquireSRWLockExclusive(&LightRoleLock);
    LightRoleLatest.lightKnown=readable;
    LightRoleLatest.setOrdinal=ordinal; LightRoleLatest.setFrame=frame;
    LightRoleLatest.setCaller=caller;
    if(readable) LightRoleLatest.light=light;
    ReleaseSRWLockExclusive(&LightRoleLock);
}
static void ObserveRoleEnable(IDirect3DDevice7* device,DWORD index,void* caller,
        LONG ordinal,LONG frame,HRESULT result,BOOL enabled) {
    if(!LightRolesActive() || device!=LightRoleDevice || index || FAILED(result)) return;
    AcquireSRWLockExclusive(&LightRoleLock);
    LightRoleLatest.enableKnown=true; LightRoleLatest.enabled=enabled;
    LightRoleLatest.enableOrdinal=ordinal; LightRoleLatest.enableFrame=frame;
    LightRoleLatest.enableCaller=caller; LightRoleLatest.enableSource="LightEnable7";
    ++LightRoleLatest.enableVersion;
    ReleaseSRWLockExclusive(&LightRoleLock);
}
static void QueryRoleEnableBaseline(IDirect3DDevice7* device) {
    if(!LightRolesActive() || !LogFile || device!=LightRoleDevice ||
       InterlockedCompareExchange(&LightRoleBaselineAttempted,1,0)!=0) return;
    const DWORD savedError=GetLastError();
    AcquireSRWLockShared(&LightRoleLock);
    const LONG version=LightRoleLatest.enableVersion;
    ReleaseSRWLockShared(&LightRoleLock);
    BOOL enabled=FALSE;
    SetLastError(savedError);
    const HRESULT result=reinterpret_cast<GetLightEnable7Fn>(OriginalTable[GetLightEnable7Slot])
        (device,0,&enabled);
    bool applied=false;
    AcquireSRWLockExclusive(&LightRoleLock);
    if(SUCCEEDED(result) && version==LightRoleLatest.enableVersion) {
        LightRoleLatest.enableKnown=true; LightRoleLatest.enabled=enabled;
        LightRoleLatest.enableSource="install-baseline";
        LightRoleLatest.enableOrdinal=0; LightRoleLatest.enableCaller=nullptr;
        LightRoleLatest.enableFrame=InterlockedCompareExchange(&Frames,0,0);
        applied=true;
    }
    ReleaseSRWLockExclusive(&LightRoleLock);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile,"{\"event\":\"light-role-enable-baseline\",\"device\":\"%p\","
        "\"slot\":0,\"vtable_index\":45,\"result\":%ld,\"result_hex\":\"%08lx\","
        "\"applied\":%s,\"query_output_known\":%s,\"enable_raw\":",
        device,result,static_cast<unsigned long>(result),applied?"true":"false",SUCCEEDED(result)?"true":"false");
    if(SUCCEEDED(result)) fprintf(LogFile,"%ld",enabled); else fprintf(LogFile,"null");
    fprintf(LogFile,",\"historical_state_known\":false,\"late_attachment\":true}\n");
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    SetLastError(savedError);
}
struct RoleNamedState { const char* name; D3DRENDERSTATETYPE state; };
static const RoleNamedState RoleStates[]={
    {"lighting",D3DRENDERSTATE_LIGHTING},{"colorvertex",D3DRENDERSTATE_COLORVERTEX},
    {"ambient",D3DRENDERSTATE_AMBIENT},{"diffuse_source",D3DRENDERSTATE_DIFFUSEMATERIALSOURCE},
    {"specular_source",D3DRENDERSTATE_SPECULARMATERIALSOURCE},
    {"ambient_source",D3DRENDERSTATE_AMBIENTMATERIALSOURCE},
    {"emissive_source",D3DRENDERSTATE_EMISSIVEMATERIALSOURCE},
    {"specular_enable",D3DRENDERSTATE_SPECULARENABLE}
};
static constexpr size_t RoleStateCount=sizeof(RoleStates)/sizeof(RoleStates[0]);
struct RoleStateValues { HRESULT result[RoleStateCount]={}; DWORD value[RoleStateCount]={}; };
static void ReadRoleStates(IDirect3DDevice7* device,RoleStateValues& values) {
    const DWORD savedError=GetLastError();
    const auto original=reinterpret_cast<GetRenderState7Fn>(OriginalTable[GetRenderState7Slot]);
    for(size_t i=0;i<RoleStateCount;i++) values.result[i]=original(device,RoleStates[i].state,&values.value[i]);
    SetLastError(savedError);
}
static void WriteRoleStates(const RoleStateValues& values) {
    fprintf(LogFile,"{");
    for(size_t i=0;i<RoleStateCount;i++) {
        fprintf(LogFile,"%s\"%s\":{\"state\":%lu,\"result\":%ld,\"value\":",
            i?",":"",RoleStates[i].name,DWORD(RoleStates[i].state),values.result[i]);
        if(SUCCEEDED(values.result[i])) fprintf(LogFile,"%lu",values.value[i]);
        else fprintf(LogFile,"null");
        fprintf(LogFile,"}");
    }
    fprintf(LogFile,"}");
}
struct RoleDrawDiagnostic {
    bool emit=false, fvfKnown=true;
    LONG frame=0, ordinal=0, frameOrdinal=0;
    DWORD thread=0, originalFvf=0, vertices=0, indices=0, flags=0, start=0;
    ULONGLONG tick=0;
    const char* method="unknown";
    void* caller=nullptr;
    const void* input=nullptr;
    const void* indexPointer=nullptr;
    HRESULT vbDescResult=S_FALSE;
    D3DPRIMITIVETYPE type=D3DPT_TRIANGLELIST;
    RoleStateValues originalStates;
};
static RoleDrawDiagnostic BeginRoleDraw(IDirect3DDevice7* device,const char* method,
        D3DPRIMITIVETYPE type,DWORD fvf,DWORD vertices,DWORD indices,DWORD flags,
        void* caller,const void* input,const void* indexPointer=nullptr,DWORD start=0,bool fvfKnown=true) {
    RoleDrawDiagnostic draw;
    if(!LightRolesActive() || !LogFile || device!=LightRoleDevice) return draw;
    const DWORD savedError=GetLastError();
    draw.ordinal=InterlockedIncrement(&LightRoleDrawOrdinal);
    draw.frame=InterlockedCompareExchange(&Frames,0,0);
    if(draw.frame<=0 || draw.frame<LightRoleStartFrame || draw.frame%LightBurstIntervalFrames!=0) {
        SetLastError(savedError); return draw;
    }
    bool frameCap=false,globalCap=false;
    AcquireSRWLockExclusive(&LightRoleLock);
    if(LightRoleReserved>=LightRoleMaxEvents) {
        if(!LightRoleGlobalCapReported) { globalCap=true; LightRoleGlobalCapReported=true; }
    } else if(draw.frame>=LightRoleFrame) {
        if(draw.frame>LightRoleFrame) {
            LightRoleFrame=draw.frame; LightRoleFrameDraws=0; LightRoleFrameCapReported=false;
        }
        draw.frameOrdinal=++LightRoleFrameDraws;
        if(draw.frameOrdinal<=LightRoleDrawsPerFrame) { draw.emit=true; ++LightRoleReserved; }
        else if(!LightRoleFrameCapReported) { frameCap=true; LightRoleFrameCapReported=true; }
    }
    ReleaseSRWLockExclusive(&LightRoleLock);
    if(frameCap || globalCap) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"light-role-%s-cap\",\"frame\":%ld,\"draw_ordinal\":%ld,\"limit\":%ld}\n",
            globalCap?"global":"frame",draw.frame,draw.ordinal,globalCap?LightRoleMaxEvents:LightRoleDrawsPerFrame);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    if(draw.emit) {
        draw.thread=GetCurrentThreadId(); draw.tick=GetTickCount64(); draw.method=method;
        draw.type=type; draw.originalFvf=fvf; draw.fvfKnown=fvfKnown;
        draw.vertices=vertices; draw.indices=indices; draw.flags=flags; draw.start=start;
        draw.caller=caller; draw.input=input; draw.indexPointer=indexPointer;
        ReadRoleStates(device,draw.originalStates);
    }
    SetLastError(savedError);
    return draw;
}
template<class Call> static HRESULT DispatchRoleDraw(RoleDrawDiagnostic& draw,
        IDirect3DDevice7* device,DWORD dispatchedFvf,const void* dispatched,const char* adapter,Call call) {
    const DWORD entryError=GetLastError();
    RoleStateValues currentStates;
    LightRoleState light;
    if(draw.emit) {
        ReadRoleStates(device,currentStates);
        AcquireSRWLockShared(&LightRoleLock); light=LightRoleLatest; ReleaseSRWLockShared(&LightRoleLock);
    }
    // Queries and snapshot locks must not affect the original draw's input error.
    SetLastError(entryError);
    const HRESULT result=call();
    const DWORD resultError=GetLastError();
    if(draw.emit) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"light-role-draw\",\"frame\":%ld,\"draw_ordinal\":%ld,"
            "\"frame_draw_ordinal\":%ld,\"thread\":%lu,\"tick_ms\":%llu,\"device\":\"%p\","
            "\"method\":\"%s\",\"caller\":\"%p\",\"type\":%lu,\"vertices\":%lu,"
            "\"indices\":%lu,\"flags\":%lu,\"start\":%lu,\"input_pointer\":\"%p\","
            "\"dispatch_pointer\":\"%p\",\"indices_pointer\":\"%p\",\"adapter\":\"%s\","
            "\"original_fvf\":",draw.frame,draw.ordinal,draw.frameOrdinal,draw.thread,
            static_cast<unsigned long long>(draw.tick),device,draw.method,draw.caller,DWORD(draw.type),
            draw.vertices,draw.indices,draw.flags,draw.start,draw.input,dispatched,draw.indexPointer,adapter);
        if(draw.fvfKnown) fprintf(LogFile,"%lu",draw.originalFvf); else fprintf(LogFile,"null");
        fprintf(LogFile,",\"dispatched_fvf\":");
        if(draw.fvfKnown) fprintf(LogFile,"%lu",dispatchedFvf); else fprintf(LogFile,"null");
        fprintf(LogFile,",\"vb_desc_result\":%ld,\"result\":%ld,\"original_states\":",draw.vbDescResult,result);
        WriteRoleStates(draw.originalStates); fprintf(LogFile,",\"dispatch_states\":"); WriteRoleStates(currentStates);
        fprintf(LogFile,",\"slot0\":{\"light_known\":%s,\"set_success_ordinal\":%ld,"
            "\"set_frame\":%ld,\"set_caller\":\"%p\",\"light\":",light.lightKnown?"true":"false",
            light.setOrdinal,light.setFrame,light.setCaller);
        if(light.lightKnown) LightPayload(light.light); else fprintf(LogFile,"null");
        fprintf(LogFile,",\"enable_known\":%s,\"enable_raw\":",light.enableKnown?"true":"false");
        if(light.enableKnown) fprintf(LogFile,"%ld",light.enabled); else fprintf(LogFile,"null");
        fprintf(LogFile,",\"enable_source\":\"%s\",\"enable_success_ordinal\":%ld,"
            "\"enable_frame\":%ld,\"enable_caller\":\"%p\"},\"runtime_eligibility\":\"unproven\"}\n",
            light.enableSource,light.enableOrdinal,light.enableFrame,light.enableCaller);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    SetLastError(resultError);
    return result;
}
