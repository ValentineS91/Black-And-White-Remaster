// Diagnostic only. Included after existing Sample() and ShadowOwnerGuard definitions.
#ifdef BW_LABEL_TRACE
#include <climits>
namespace label_trace_v1 {
static bool enabled=false;
static wchar_t phasePath[MAX_PATH]={};
static uintptr_t nativeBase=0;
static SRWLOCK stateLock=SRWLOCK_INIT;
static unsigned completed=0,pending=0,active=0,statusEvents=0;
static bool initialIdleObserved=false;
static LONG requestedFrame=0,captureFrame=0;
static unsigned observed=0,admitted=0,posts=0,unsupported=0,inflight=0;
static bool ioFailed=false,beginSucceeded=false,threadMismatch=false;
static DWORD captureThread=0;
static IDirect3DDevice7* captureDevice=nullptr;
static int lastStatus=999;
struct Token { bool emit=false; unsigned phase=0,sequence=0; LONG frame=0; DWORD thread=0; ULONGLONG tick=0; };
static __declspec(noinline) bool CopyRange(void* to,const void* from,size_t bytes) {
    if(!to || !from || !bytes || reinterpret_cast<uintptr_t>(from)>UINTPTR_MAX-bytes)return false;
    return bw_safe_read::Copy(to,from,bytes,_ReturnAddress());
}
static void LogStatus(const char* reason,int code) {
    if(statusEvents>=16 || code==lastStatus)return;
    lastStatus=code;++statusEvents;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile,"{\"event\":\"label-trace-status\",\"reason\":\"%s\",\"code\":%d,\"completed\":%u}\n",reason,code,completed);
    if(fflush(LogFile)!=0)ioFailed=true;
    ReleaseSRWLockExclusive(&LogLock);
}
static int ReadPhase() {
    HANDLE h=CreateFileW(phasePath,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(h==INVALID_HANDLE_VALUE)return -1;
    BY_HANDLE_FILE_INFORMATION info={};LARGE_INTEGER size={};char data[3]={};DWORD got=0;
    bool ok=GetFileInformationByHandle(h,&info)!=0 && !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) &&
        GetFileSizeEx(h,&size)!=0 && size.QuadPart==2 && ReadFile(h,data,3,&got,nullptr)!=0 && got==2;
    CloseHandle(h);
    if(!ok || data[1]!='\n' || data[0]<'0' || data[0]>'3')return -2;
    return data[0]-'0';
}
static void Configure(const wchar_t* configuration) {
    ShadowOwnerGuard guard;
    if(GetPrivateProfileIntW(L"diagnostics",L"label_trace",0,configuration)!=1)return;
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&Configure),&self))return;
    DWORD n=GetModuleFileNameW(self,phasePath,MAX_PATH);
    if(!n || n>=MAX_PATH)return;
    wchar_t* name=wcsrchr(phasePath,L'\\');if(!name)return;
    if(wcscpy_s(name+1,MAX_PATH-size_t(name+1-phasePath),L"label-trace-v1.phase")!=0)return;
    nativeBase=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));enabled=LogFile!=nullptr;
    native_landscape_trace_v1::Configure(enabled,nativeBase);
    if(enabled){AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"label-trace-config\",\"schema\":\"BW_LABEL_TRACE_V1\",\"poll_begin_interval\":30,\"phase_limit\":3,\"draw_limit_per_phase\":4096,\"vertex_limit\":4096,\"index_limit\":12288,\"coverage\":\"IndexedAtCaller only\"}\n");
        fflush(LogFile);ReleaseSRWLockExclusive(&LogLock);}
}
static void Begin(IDirect3DDevice7* device,LONG frame,HRESULT result) {
    if(!enabled)return;
    ShadowOwnerGuard guard;AcquireSRWLockExclusive(&stateLock);
    if(active && frame>captureFrame){
        const bool complete=beginSucceeded && observed<=4096 && unsupported==0 && inflight==0 && !ioFailed && !threadMismatch;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"label-trace-end\",\"phase\":%u,\"frame\":%ld,\"next_begin_frame\":%ld,\"observed_indexed_draws\":%u,\"records\":%u,\"post_records\":%u,\"unsupported\":%u,\"inflight\":%u,\"cap_reached\":%s,\"begin_succeeded\":%s,\"thread_mismatch\":%s,\"coverage_complete\":%s,\"coverage_scope\":\"IndexedAtCaller frame interval; other draw methods unobserved\"}\n",
            active,captureFrame,frame,observed,admitted,posts,unsupported,inflight,observed>4096?"true":"false",beginSucceeded?"true":"false",threadMismatch?"true":"false",complete?"true":"false");
        fflush(LogFile);ReleaseSRWLockExclusive(&LogLock);completed=active;active=0;
    }
    if(pending && frame>=requestedFrame){
        active=pending;pending=0;captureFrame=frame;captureDevice=device;captureThread=GetCurrentThreadId();
        observed=admitted=posts=unsupported=inflight=0;ioFailed=false;threadMismatch=false;beginSucceeded=SUCCEEDED(result);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"label-trace-begin\",\"phase\":%u,\"frame\":%ld,\"tick_ms\":%llu,\"thread\":%lu,\"begin_result\":%ld}\n",active,frame,GetTickCount64(),captureThread,result);
        if(fflush(LogFile)!=0)ioFailed=true;ReleaseSRWLockExclusive(&LogLock);
    }
    if(!active && !pending && completed<3 && frame>0 && frame%30==0){
        const int phase=ReadPhase();
        if(phase==0 && completed==0)initialIdleObserved=true;
        if(initialIdleObserved && phase==int(completed+1)){pending=unsigned(phase);requestedFrame=frame+1;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"label-trace-armed\",\"phase\":%u,\"poll_frame\":%ld,\"requested_frame\":%ld}\n",pending,frame,requestedFrame);
            if(fflush(LogFile)!=0)ioFailed=true;ReleaseSRWLockExclusive(&LogLock);
        }else if(phase!=int(completed) && !(completed==0 && phase==0)){LogStatus("phase_not_next_or_invalid",phase);}
    }
    ReleaseSRWLockExclusive(&stateLock);
}
struct Vertex { unsigned index=0;float x=0,y=0,z=0,rhw=0;DWORD diffuse=0,specular=0;float uv[4]={}; };
struct Geometry { bool valid=false,constantDepth=false;const char* reason="unsupported";double lo[4]={},hi[4]={};unsigned unique=0,sampleCount=0,indexSampleCount=0,uvSets=0;Vertex sample[12];WORD indexSample[12]={}; };
static Geometry ReadGeometry(DWORD fvf,const void* vertices,DWORD count,const WORD* indices,DWORD indexCount) {
    Geometry g;const DWORD stride=TlStride(fvf);
    if(!stride || !vertices || !indices || !count || count>4096 || !indexCount || indexCount>12288){g.reason="geometry_or_count_not_supported";return g;}
    try {
        std::vector<unsigned char> v(size_t(count)*stride);std::vector<WORD> ix(indexCount);
        if(!CopyRange(v.data(),vertices,v.size()) || !CopyRange(ix.data(),indices,ix.size()*sizeof(WORD))){g.reason="provided_buffer_unreadable";return g;}
        bool seen[4096]={};g.uvSets=(fvf&D3DFVF_TEXCOUNT_MASK)>>D3DFVF_TEXCOUNT_SHIFT;
        const size_t uvOffset=20+((fvf&D3DFVF_SPECULAR)?4:0);bool first=true;double firstZ=0,firstRhw=0;g.constantDepth=true;
        for(DWORD k=0;k<indexCount;++k){
            const WORD idx=ix[k];if(idx>=count){g.reason="index_out_of_range";return g;}
            if(g.indexSampleCount<12)g.indexSample[g.indexSampleCount++]=idx;
            if(seen[idx])continue;seen[idx]=true;++g.unique;
            const unsigned char* p=v.data()+size_t(idx)*stride;Vertex value;value.index=idx;
            memcpy(&value.x,p,16);memcpy(&value.diffuse,p+16,4);
            if(fvf&D3DFVF_SPECULAR)memcpy(&value.specular,p+20,4);
            if(g.uvSets)memcpy(value.uv,p+uvOffset,size_t(g.uvSets)*8);
            const float a[]={value.x,value.y,value.z,value.rhw};
            for(unsigned j=0;j<4;++j)if(!std::isfinite(a[j])){g.reason="nonfinite_position";return g;}
            for(unsigned j=0;j<g.uvSets*2;++j)if(!std::isfinite(value.uv[j])){g.reason="nonfinite_uv";return g;}
            if(first){for(unsigned j=0;j<4;++j)g.lo[j]=g.hi[j]=a[j];firstZ=value.z;firstRhw=value.rhw;first=false;}
            else{for(unsigned j=0;j<4;++j){if(a[j]<g.lo[j])g.lo[j]=a[j];if(a[j]>g.hi[j])g.hi[j]=a[j];}
                if(std::abs(double(value.z)-firstZ)>1e-5 || std::abs(double(value.rhw)-firstRhw)>1e-5)g.constantDepth=false;}
            if(g.sampleCount<12)g.sample[g.sampleCount++]=value;
        }
        g.valid=!first;g.reason=g.valid?"finite_referenced_vertices":"no_referenced_vertices";return g;
    }catch(...){g.reason="copy_allocation_failed";return g;}
}
static bool WriteOriginalState(IDirect3DDevice7* device) {
    bool ok=true;
    const D3DRENDERSTATETYPE states[]={D3DRENDERSTATE_CULLMODE,D3DRENDERSTATE_ZENABLE,D3DRENDERSTATE_ZWRITEENABLE,D3DRENDERSTATE_ZFUNC,
        D3DRENDERSTATE_ALPHABLENDENABLE,D3DRENDERSTATE_ALPHATESTENABLE,D3DRENDERSTATE_SRCBLEND,D3DRENDERSTATE_DESTBLEND,
        D3DRENDERSTATE_ALPHAREF,D3DRENDERSTATE_ALPHAFUNC,D3DRENDERSTATE_TEXTUREFACTOR,D3DRENDERSTATE_LIGHTING};
    fprintf(LogFile,",\"states\":[");
    for(unsigned i=0;i<sizeof(states)/sizeof(states[0]);++i){DWORD value=0;const HRESULT hr=device->GetRenderState(states[i],&value);ok=ok&&SUCCEEDED(hr);
        fprintf(LogFile,"%s[%lu,%ld,%lu]",i?",":"",DWORD(states[i]),hr,value);}
    fprintf(LogFile,"],\"stages\":[");
    const D3DTEXTURESTAGESTATETYPE stageStates[]={D3DTSS_COLOROP,D3DTSS_COLORARG1,D3DTSS_COLORARG2,D3DTSS_ALPHAOP,D3DTSS_ALPHAARG1,D3DTSS_ALPHAARG2,D3DTSS_TEXCOORDINDEX};
    for(DWORD stage=0;stage<2;++stage){fprintf(LogFile,"%s[",stage?",":"");
        for(unsigned i=0;i<sizeof(stageStates)/sizeof(stageStates[0]);++i){DWORD value=0;HRESULT hr=device->GetTextureStageState(stage,stageStates[i],&value);ok=ok&&SUCCEEDED(hr);fprintf(LogFile,"%s[%lu,%ld,%lu]",i?",":"",DWORD(stageStates[i]),hr,value);}fprintf(LogFile,"]");}
    fprintf(LogFile,"],\"resources\":[");
    for(DWORD stage=0;stage<2;++stage){IDirectDrawSurface7* texture=nullptr;HRESULT get=device->GetTexture(stage,&texture);DDSURFACEDESC2 desc={};desc.dwSize=sizeof(desc);HRESULT dh=S_FALSE;
        if(SUCCEEDED(get)&&texture){dh=texture->GetSurfaceDesc(&desc);}
        fprintf(LogFile,"%s{\"stage\":%lu,\"get\":%ld,\"pointer\":\"%p\",\"descriptor\":%ld,\"width\":%lu,\"height\":%lu,\"pixel_flags\":%lu,\"bits\":%lu,\"fourcc\":%lu}",stage?",":"",stage,get,SUCCEEDED(get)?texture:nullptr,dh,desc.dwWidth,desc.dwHeight,desc.ddpfPixelFormat.dwFlags,desc.ddpfPixelFormat.dwRGBBitCount,desc.ddpfPixelFormat.dwFourCC);
        if(SUCCEEDED(get)&&texture)texture->Release();ok=ok&&SUCCEEDED(get)&&SUCCEEDED(dh);}
    fprintf(LogFile,"],\"render_target\":{");
    IDirectDrawSurface7* target=nullptr;const HRESULT targetGet=device->GetRenderTarget(&target);
    DDSURFACEDESC2 targetDesc={};targetDesc.dwSize=sizeof(targetDesc);HRESULT targetDescriptor=S_FALSE;
    if(SUCCEEDED(targetGet)&&target)targetDescriptor=target->GetSurfaceDesc(&targetDesc);
    fprintf(LogFile,"\"get\":%ld,\"pointer\":\"%p\",\"descriptor\":%ld,\"width\":%lu,\"height\":%lu,\"caps\":%lu,\"caps2\":%lu,\"pixel_flags\":%lu,\"bits\":%lu,\"fourcc\":%lu",
        targetGet,SUCCEEDED(targetGet)?target:nullptr,targetDescriptor,targetDesc.dwWidth,targetDesc.dwHeight,targetDesc.ddsCaps.dwCaps,targetDesc.ddsCaps.dwCaps2,targetDesc.ddpfPixelFormat.dwFlags,targetDesc.ddpfPixelFormat.dwRGBBitCount,targetDesc.ddpfPixelFormat.dwFourCC);
    ok=ok&&SUCCEEDED(targetGet)&&target!=nullptr&&SUCCEEDED(targetDescriptor);
    if(SUCCEEDED(targetGet)&&target)target->Release();
    fprintf(LogFile,"},\"viewport\":{");D3DVIEWPORT7 vp={};HRESULT vh=device->GetViewport(&vp);ok=ok&&SUCCEEDED(vh)&&std::isfinite(vp.dvMinZ)&&std::isfinite(vp.dvMaxZ);
    fprintf(LogFile,"\"result\":%ld,\"xywh\":[%lu,%lu,%lu,%lu],\"depth\":",vh,vp.dwX,vp.dwY,vp.dwWidth,vp.dwHeight);
    if(std::isfinite(vp.dvMinZ)&&std::isfinite(vp.dvMaxZ))fprintf(LogFile,"[%.9g,%.9g]",vp.dvMinZ,vp.dvMaxZ);else fprintf(LogFile,"null");
    D3DMATRIX projection={};HRESULT ph=device->GetTransform(D3DTRANSFORMSTATE_PROJECTION,&projection);const float* q=reinterpret_cast<const float*>(&projection);bool finite=SUCCEEDED(ph);
    for(unsigned i=0;i<16;++i)finite=finite&&std::isfinite(q[i]);ok=ok&&finite;
    fprintf(LogFile,"},\"projection_result\":%ld,\"projection\":",ph);
    if(finite){fprintf(LogFile,"[");for(unsigned i=0;i<16;++i)fprintf(LogFile,"%s%.9g",i?",":"",q[i]);fprintf(LogFile,"]");}else fprintf(LogFile,"null");
    return ok;
}
static Token Before(IDirect3DDevice7* device,D3DPRIMITIVETYPE type,DWORD fvf,const void* vertices,DWORD count,const WORD* indices,DWORD indexCount,DWORD flags,void* caller) {
    Token token;if(!enabled)return token;
    ShadowOwnerGuard guard;AcquireSRWLockExclusive(&stateLock);
    if(!active || captureFrame!=InterlockedCompareExchange(&Frames,0,0) || !beginSucceeded){ReleaseSRWLockExclusive(&stateLock);return token;}
    if(observed<UINT_MAX)++observed;
    if(observed>4096){ReleaseSRWLockExclusive(&stateLock);return token;}
    token.emit=true;token.phase=active;token.frame=captureFrame;token.sequence=++admitted;token.thread=GetCurrentThreadId();token.tick=GetTickCount64();++inflight;
    if(token.thread!=captureThread || device!=captureDevice)threadMismatch=true;
    const Geometry g=ReadGeometry(fvf,vertices,count,indices,indexCount);if(!g.valid)++unsupported;
    AcquireSRWLockExclusive(&LogLock);
    const uintptr_t address=reinterpret_cast<uintptr_t>(caller);HMODULE callerModule=nullptr;
    const bool callerKnown=GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(caller),&callerModule)!=0;
    const bool rvaKnown=callerKnown && reinterpret_cast<uintptr_t>(callerModule)==nativeBase && address>=nativeBase && address-nativeBase<=UINT32_MAX;
    fprintf(LogFile,"{\"event\":\"label-trace-before\",\"phase\":%u,\"frame\":%ld,\"sequence\":%u,\"tick_ms\":%llu,\"thread\":%lu,\"device\":\"%p\",\"caller\":\"%p\",\"caller_rva\":",token.phase,token.frame,token.sequence,token.tick,token.thread,device,caller);
    if(rvaKnown)fprintf(LogFile,"%lu",DWORD(address-nativeBase));else fprintf(LogFile,"null");
    fprintf(LogFile,",\"fvf\":%lu,\"type\":%lu,\"vertices\":%lu,\"indices\":%lu,\"flags\":%lu,\"geometry_valid\":%s,\"geometry_reason\":\"%s\",\"bounds\":",fvf,DWORD(type),count,indexCount,flags,g.valid?"true":"false",g.reason);
    if(g.valid){fprintf(LogFile,"[[%.9g,%.9g,%.9g,%.9g],[%.9g,%.9g,%.9g,%.9g]],\"constant_depth\":%s",g.lo[0],g.lo[1],g.lo[2],g.lo[3],g.hi[0],g.hi[1],g.hi[2],g.hi[3],g.constantDepth?"true":"false");}else fprintf(LogFile,"null,\"constant_depth\":null");
    fprintf(LogFile,",\"referenced_unique\":%u,\"sample_vertices\":[",g.unique);
    if(g.valid)for(unsigned i=0;i<g.sampleCount;++i){const Vertex& v=g.sample[i];fprintf(LogFile,"%s{\"index\":%u,\"xyzrhw\":[%.9g,%.9g,%.9g,%.9g],\"diffuse\":%lu,\"specular\":%lu,\"uv\":[",i?",":"",v.index,v.x,v.y,v.z,v.rhw,v.diffuse,v.specular);
        for(unsigned k=0;k<g.uvSets*2;++k)fprintf(LogFile,"%s%.9g",k?",":"",v.uv[k]);fprintf(LogFile,"]}");}
    fprintf(LogFile,"],\"sample_indices\":[");if(g.valid)for(unsigned i=0;i<g.indexSampleCount;++i)fprintf(LogFile,"%s%u",i?",":"",unsigned(g.indexSample[i]));fprintf(LogFile,"]");
    native_landscape_trace_v1::WriteParent(device,caller);
    if(!WriteOriginalState(device))++unsupported;
    fprintf(LogFile,"}\n");if(fflush(LogFile)!=0 || ferror(LogFile))ioFailed=true;
    ReleaseSRWLockExclusive(&LogLock);ReleaseSRWLockExclusive(&stateLock);return token;
}
static void After(const Token& token,const char* adapter,HRESULT result) {
    if(!token.emit)return;
    ShadowOwnerGuard guard;AcquireSRWLockExclusive(&stateLock);
    const bool current=active==token.phase && captureFrame==token.frame;
    if(current){if(inflight)--inflight;++posts;}else{ioFailed=true;}
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile,"{\"event\":\"label-trace-after\",\"phase\":%u,\"frame\":%ld,\"sequence\":%u,\"tick_ms\":%llu,\"thread\":%lu,\"adapter\":\"%s\",\"result\":%ld,\"result_last_error\":%lu}\n",token.phase,token.frame,token.sequence,GetTickCount64(),GetCurrentThreadId(),adapter,result,guard.error);
    if(fflush(LogFile)!=0 || ferror(LogFile))ioFailed=true;
    ReleaseSRWLockExclusive(&LogLock);ReleaseSRWLockExclusive(&stateLock);
}
} // namespace label_trace_v1
#endif
