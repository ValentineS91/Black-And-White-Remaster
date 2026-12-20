#define NOMINMAX
#define _WIN32_WINNT 0x0601
#include "LiveHost.h"
#include "CombinedNativePinsV1.h"
#include "CellDispatch.h"
#include "CellRange.h"
#include <TlHelp32.h>
#include <Psapi.h>
#include <cstring>
#include <cstdio>

extern "C" __declspec(noinline) DWORD WINAPI BWMetadataEntry();
namespace bw_live_metadata {
namespace {
constexpr unsigned Capacity=1024;
volatile LONG Once=0,CellActivationPending=0;
HANDLE Retained[16]={}; unsigned Held=0;
bool Hold(HANDLE h) noexcept { if(h==INVALID_HANDLE_VALUE || !h || Held==16) { if(h!=INVALID_HANDLE_VALUE && h) CloseHandle(h); return false; } Retained[Held++]=h; return true; }
bool Same(const void* a,const void* b,unsigned n) noexcept { return std::memcmp(a,b,n)==0; }
bool Canonical(HANDLE h,wchar_t (&out)[Capacity]) noexcept { const auto n=GetFinalPathNameByHandleW(h,out,Capacity,FILE_NAME_NORMALIZED|VOLUME_NAME_GUID); return n && n<Capacity; }
bool Equal(const wchar_t* a,const wchar_t* b) noexcept { return CompareStringOrdinal(a,-1,b,-1,TRUE)==CSTR_EQUAL; }
bool Child(const wchar_t* parent,const wchar_t* name,wchar_t (&out)[Capacity]) noexcept { return swprintf_s(out,L"%s\\%s",parent,name)>0; }
bool Parent(wchar_t (&path)[Capacity]) noexcept { wchar_t* slash=wcsrchr(path,L'\\'); if(!slash || slash<=path+4) return false; *slash=0; return true; }
bool ReadImage(DWORD base,DWORD size,DWORD address,void* out,unsigned bytes) noexcept {
    if(address<base || std::uint64_t(address)+bytes>std::uint64_t(base)+size) return false;
    DWORD cursor=address; const std::uint64_t end=std::uint64_t(address)+bytes;
    while(cursor<end) {
        MEMORY_BASIC_INFORMATION r={};
        if(VirtualQuery(reinterpret_cast<void*>(cursor),&r,sizeof(r))!=sizeof(r) || r.State!=MEM_COMMIT || r.Type!=MEM_IMAGE || reinterpret_cast<DWORD>(r.AllocationBase)!=base || (r.Protect&(PAGE_GUARD|PAGE_NOACCESS))) return false;
        const auto next=std::uint64_t(reinterpret_cast<DWORD>(r.BaseAddress))+r.RegionSize;
        if(next<=cursor) return false; if(next>=end) break; cursor=static_cast<DWORD>(next);
    }
    return ReadMetadata(address,out,bytes);
}
bool HashImage(DWORD address,DWORD bytes,const unsigned char* expected) noexcept {
    bw_startup_pin::Sha256 hash; hash.Reset(); unsigned char buffer[4096]; DWORD used=0;
    while(used<bytes) { const DWORD n=bytes-used<sizeof(buffer)?bytes-used:sizeof(buffer); if(!ReadImage(GameBase,GameImageBytes,address+used,buffer,n) || !hash.Update(buffer,n)) return false; used+=n; }
    unsigned char actual[32]; hash.Finish(actual); return Same(actual,expected,32);
}
bool Header(DWORD base,DWORD size,IMAGE_NT_HEADERS32& nt) noexcept {
    IMAGE_DOS_HEADER dos={};
    return ReadImage(base,size,base,&dos,sizeof(dos)) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>=64 && dos.e_lfanew<=4096-sizeof(nt) &&
        ReadImage(base,size,base+dos.e_lfanew,&nt,sizeof(nt)) && nt.Signature==IMAGE_NT_SIGNATURE && nt.FileHeader.Machine==IMAGE_FILE_MACHINE_I386 && nt.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR32_MAGIC;
}
bool FileIdentity(HANDLE a,HANDLE b) noexcept {
    BY_HANDLE_FILE_INFORMATION x={},y={};
    return GetFileInformationByHandle(a,&x) && GetFileInformationByHandle(b,&y) && x.dwVolumeSerialNumber==y.dwVolumeSerialNumber && x.nFileIndexHigh==y.nFileIndexHigh && x.nFileIndexLow==y.nFileIndexLow;
}
bool Mapping(HMODULE module,HANDLE pinned) noexcept {
    wchar_t device[Capacity],path[Capacity]; const DWORD n=GetMappedFileNameW(GetCurrentProcess(),module,device,Capacity);
    if(!n || n>=Capacity || swprintf_s(path,L"\\\\?\\GLOBALROOT%s",device)<=0) return false;
    HANDLE mapped=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    const bool result=mapped!=INVALID_HANDLE_VALUE && FileIdentity(mapped,pinned); if(mapped!=INVALID_HANDLE_VALUE) CloseHandle(mapped); return result;
}
bool PinModule(const wchar_t* parent,const wchar_t* name,DWORD expectedBytes,DWORD expectedImage,const unsigned char* digest,ModuleEvidence& out) noexcept {
    wchar_t expected[Capacity],loaded[Capacity],actual[Capacity]; if(!Child(parent,name,expected)) return false;
    HMODULE module=GetModuleHandleW(name); if(!module) return false;
    const auto n=GetModuleFileNameW(module,loaded,Capacity); if(!n || n>=Capacity) return false;
    HANDLE file=CreateFileW(loaded,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(!Hold(file) || !Canonical(file,actual) || !Equal(expected,actual)) return false;
    out.filePin=bw_startup_pin::VerifyFile(actual,expectedBytes,digest);
    out.base=reinterpret_cast<DWORD>(module); out.imageBytes=expectedImage;
    IMAGE_NT_HEADERS32 nt={};
    if(out.filePin.status!=bw_startup_pin::PinStatus::Match || !Header(out.base,expectedImage,nt) || nt.OptionalHeader.SizeOfImage!=expectedImage || !Mapping(module,file)) return false;
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN|GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,reinterpret_cast<LPCWSTR>(module),&pinned) || pinned!=module) return false;
    out.canonicalLocalPathVerified=out.mappedIdentityMatchesPinnedFile=true; return true;
}
bool DeploymentPin(DWORD& bytes,unsigned char (&digest)[32]) noexcept {
    char text[96]={};
    const DWORD count=GetEnvironmentVariableA("BW_TERRAIN_COMBINED_ASI_PIN_V1",text,static_cast<DWORD>(sizeof(text)));
    if(!count || count>=sizeof(text) || text[0]<'1' || text[0]>'9') return false;
    const char* cursor=text; std::uint64_t size=0;
    while(*cursor>='0' && *cursor<='9') {
        size=size*10+static_cast<unsigned>(*cursor++-'0');
        if(size>16*1024*1024) return false;
    }
    if(*cursor++!=':' || text+count-cursor!=64) return false;
    for(unsigned i=0;i<32;++i) {
        unsigned value=0;
        for(unsigned nibble=0;nibble<2;++nibble) {
            const char c=*cursor++; unsigned digit=0;
            if(c>='0' && c<='9') digit=c-'0'; else if(c>='a' && c<='f') digit=c-'a'+10; else return false;
            value=value*16+digit;
        }
        digest[i]=static_cast<unsigned char>(value);
    }
    bytes=static_cast<DWORD>(size); return true;
}
bool OnlyThisAsi(const wchar_t* parent) noexcept {
    wchar_t pattern[Capacity]; if(!Child(parent,L"*.asi",pattern)) return false;
    WIN32_FIND_DATAW data={}; HANDLE search=FindFirstFileW(pattern,&data); if(search==INVALID_HANDLE_VALUE) return false;
    bool okay=true; unsigned count=0;
    do { ++count; if(!Equal(data.cFileName,L"RenderBridge.asi")) okay=false; } while(FindNextFileW(search,&data));
    const DWORD error=GetLastError(); FindClose(search); return okay && count==1 && error==ERROR_NO_MORE_FILES;
}
bool Threads(const char* phase) noexcept {
    DWORD ids[128],count=0,rows=0,error=0; bool complete=false;
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0);
    if(snapshot!=INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry={}; entry.dwSize=sizeof(entry);
        if(Thread32First(snapshot,&entry)) {
            do { if(entry.th32OwnerProcessID==GetCurrentProcessId()) { if(count<128) ids[count]=entry.th32ThreadID; ++count; } ++rows; } while(rows<65536 && Thread32Next(snapshot,&entry));
            error=GetLastError(); complete=rows<65536 && error==ERROR_NO_MORE_FILES;
        } else error=GetLastError();
        CloseHandle(snapshot);
    } else error=GetLastError();
    char list[2048]={}; unsigned used=0;
    for(unsigned i=0;i<count && i<128;++i) { const int n=sprintf_s(list+used,sizeof(list)-used,"%s%lu",i?",":"",ids[i]); if(n<0) return false; used+=static_cast<unsigned>(n); }
    const bool only=complete && count==1 && ids[0]==GetCurrentThreadId();
    Event("\"event\":\"entry-threads\",\"phase\":\"%s\",\"count\":%lu,\"ids\":[%s],\"complete\":%s,\"error\":%lu,\"single_current_thread\":%s",phase,count,list,complete?"true":"false",error,only?"true":"false");
    return only;
}
HANDLE OpenLog(const wchar_t* parent,HANDLE directory) noexcept {
    wchar_t name[100],path[Capacity],actual[Capacity];
    // Windows reuses process ids, and a log of an earlier process with the same
    // id made CREATE_NEW fail, which refused the whole bridge (the run then
    // rendered without world-space terrain or camera: Remix fell back to
    // raster). Take the next free suffix instead; still never overwrite.
    HANDLE output=INVALID_HANDLE_VALUE;
    for(unsigned attempt=0;attempt<64 && output==INVALID_HANDLE_VALUE;++attempt) {
        const int written=attempt ? swprintf_s(name,L"terrain-live-metadata-v6-%lu-%u.jsonl",GetCurrentProcessId(),attempt)
                                  : swprintf_s(name,L"terrain-live-metadata-v6-%lu.jsonl",GetCurrentProcessId());
        if(written<=0 || !Child(parent,name,path)) return INVALID_HANDLE_VALUE;
        output=CreateFileW(path,GENERIC_WRITE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(output==INVALID_HANDLE_VALUE && GetLastError()!=ERROR_FILE_EXISTS) return output;
    }
    if(output==INVALID_HANDLE_VALUE) return output;
    BY_HANDLE_FILE_INFORMATION o={},d={};
    if(!GetFileInformationByHandle(output,&o) || !GetFileInformationByHandle(directory,&d) || (o.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) ||
        o.nNumberOfLinks!=1 || o.dwVolumeSerialNumber!=d.dwVolumeSerialNumber || !Canonical(output,actual) || !Equal(path,actual)) { CloseHandle(output); return INVALID_HANDLE_VALUE; }
    if(!Hold(output)) return INVALID_HANDLE_VALUE; return output;
}
class CellBackend final : public bw_metadata_cells::Backend {
public:
    bool AdmittedReadWriteRange() noexcept override {
        MEMORY_BASIC_INFORMATION r={};
        const auto got=VirtualQuery(reinterpret_cast<void*>(bw_metadata_cells::CellBase),&r,sizeof(r));
        const DWORD error=got==sizeof(r)?0:GetLastError();
        const bw_metadata_cells::RangeObservation seen={static_cast<DWORD>(got),reinterpret_cast<DWORD>(r.BaseAddress),reinterpret_cast<DWORD>(r.AllocationBase),r.AllocationProtect,static_cast<DWORD>(r.RegionSize),r.State,r.Protect,r.Type,error};
        const auto reason=bw_metadata_cells::ClassifyRange(seen);
        Event("\"event\":\"cell-range-observation\",\"returned_bytes\":%lu,\"base\":\"%p\",\"allocation_base\":\"%p\",\"allocation_protect\":%lu,\"region_bytes\":%lu,\"state\":%lu,\"protect\":%lu,\"type\":%lu,\"error\":%lu,\"range_reason\":%u,\"accepted\":%s",seen.returnedBytes,reinterpret_cast<void*>(seen.base),reinterpret_cast<void*>(seen.allocationBase),seen.allocationProtect,seen.regionBytes,seen.state,seen.protect,seen.type,seen.error,static_cast<unsigned>(reason),bw_metadata_cells::RangeAccepted(reason)?"true":"false");
        return bw_metadata_cells::RangeAccepted(reason);
    }
    bool Read(unsigned index,DWORD& value) noexcept override { return index<4 && ReadImage(GameBase,GameImageBytes,bw_metadata_cells::CellBase+index*4,&value,4); }
    bool CompareExchange(unsigned index,DWORD expected,DWORD desired,DWORD& previous) noexcept override {
        if(index>=4) return false;
        __try { previous=reinterpret_cast<DWORD>(InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(bw_metadata_cells::CellBase+index*4),reinterpret_cast<void*>(desired),reinterpret_cast<void*>(expected))); return true; }
        __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
};
[[noreturn]] void FatalDispatch() noexcept { (void)TerminateProcess(GetCurrentProcess(),0xE04D4554); __fastfail(FAST_FAIL_FATAL_APP_EXIT); }
bool Entry(DWORD caller) noexcept {
    if(caller!=0x8A8D51 || reinterpret_cast<DWORD>(GetModuleHandleW(nullptr))!=GameBase) return false;
    wchar_t loaded[Capacity],candidatePath[Capacity],parent[Capacity];
    const auto n=GetModuleFileNameW(nullptr,loaded,Capacity); if(!n || n>=Capacity) return false;
    HANDLE candidate=CreateFileW(loaded,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(!Hold(candidate) || !Canonical(candidate,candidatePath)) return false;
    BY_HANDLE_FILE_INFORMATION fileInfo={};
    if(!GetFileInformationByHandle(candidate,&fileInfo) || (fileInfo.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) || fileInfo.nFileSizeHigh || fileInfo.nFileSizeLow!=8663040) return false;
    const CandidatePin* selected=nullptr; bw_startup_pin::PinResult candidatePin={};
    for(const auto& pin:Candidates) { candidatePin=bw_startup_pin::VerifyFile(candidatePath,8663040,pin.file); if(candidatePin.status==bw_startup_pin::PinStatus::Match) { selected=&pin; break; } }
    if(!selected) return false;
    IMAGE_NT_HEADERS32 nt={};
    if(!Header(GameBase,GameImageBytes,nt) || nt.FileHeader.NumberOfSections!=6 || nt.FileHeader.SizeOfOptionalHeader!=224 || nt.OptionalHeader.ImageBase!=GameBase ||
        nt.OptionalHeader.SizeOfImage!=GameImageBytes || nt.OptionalHeader.AddressOfEntryPoint!=0x4A8D00 || nt.OptionalHeader.SizeOfHeaders!=4096 || nt.OptionalHeader.SectionAlignment!=4096 ||
        nt.OptionalHeader.FileAlignment!=4096 || nt.OptionalHeader.DllCharacteristics || nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].Size || nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC].Size ||
        !HashImage(GameBase,4096,selected->header) || !HashImage(0x8A8D00,512,CaveDigest) || !Mapping(GetModuleHandleW(nullptr),candidate)) return false;
    if(wcscpy_s(parent,candidatePath) || !Parent(parent)) return false;
    HANDLE directory=CreateFileW(parent,FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    BY_HANDLE_FILE_INFORMATION dirInfo={}; wchar_t heldParent[Capacity];
    if(!Hold(directory) || !GetFileInformationByHandle(directory,&dirInfo) || !(dirInfo.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) || (dirInfo.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
        !Canonical(directory,heldParent) || !Equal(parent,heldParent)) return false;
    HANDLE log=OpenLog(parent,directory); if(log==INVALID_HANDLE_VALUE) return false;
    OpenHost(log,0,0,GetCurrentThreadId());
    Event("\"event\":\"entry-candidate-admitted\",\"candidate\":\"%s\",\"caller\":\"0x008a8d51\",\"pixels_read\":false,\"original_entry_unexecuted\":true",selected->label);
    (void)Threads("after-candidate-pin-diagnostic-only");
    struct { ModuleEvidence router,stub,wrapper; } admission;
    DWORD sideBytes=0; unsigned char sideDigest[32];
    if(!DeploymentPin(sideBytes,sideDigest)) { Event("\"event\":\"entry-refused\",\"reason\":\"missing-or-invalid-launcher-ASI-pin\""); return false; }
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&BWMetadataEntry),&self)) return false;
    IMAGE_NT_HEADERS32 selfHeader={}; if(!Header(reinterpret_cast<DWORD>(self),16*1024*1024,selfHeader)) return false;
    if(!PinModule(parent,L"RenderBridge.asi",sideBytes,selfHeader.OptionalHeader.SizeOfImage,sideDigest,admission.router) || admission.router.base!=reinterpret_cast<DWORD>(self) ||
        !PinModule(parent,L"ddraw.dll",LocalStubFileBytes,LocalStubImageBytes,LocalStubDigest,admission.stub) ||
        !PinModule(parent,L"dxwrapper.dll",DxWrapperFileBytes,DxWrapperImageBytes,DxWrapperDigest,admission.wrapper)) { Event("\"event\":\"entry-refused\",\"reason\":\"file-mapping-local-module-pin\""); return false; }
    OpenHost(log,admission.wrapper.base,admission.wrapper.imageBytes,GetCurrentThreadId());
    char selfHex[65],gameHex[65]; const char hex[]="0123456789abcdef";
    for(unsigned i=0;i<32;++i) { selfHex[i*2]=hex[sideDigest[i]>>4]; selfHex[i*2+1]=hex[sideDigest[i]&15]; gameHex[i*2]=hex[selected->file[i]>>4]; gameHex[i*2+1]=hex[selected->file[i]&15]; }
    selfHex[64]=gameHex[64]=0;
    Event("\"event\":\"local-mapped-modules-pinned\",\"game_sha256\":\"%s\",\"ASI_sha256\":\"%s\",\"ASI_base\":\"%p\",\"stub_base\":\"%p\",\"wrapper_base\":\"%p\",\"module_lifetime\":\"PIN-until-process-exit\",\"ASI_pin_source\":\"controlled-launcher-environment\"",gameHex,selfHex,reinterpret_cast<void*>(admission.router.base),reinterpret_cast<void*>(admission.stub.base),reinterpret_cast<void*>(admission.wrapper.base));
    const DWORD rvas[3]={0x40e0,0x40f0,0x40c0};
    const char* names[3]={"DirectDrawCreateEx","DirectDrawEnumerateA","DirectDrawCreate"};
    for(unsigned i=0;i<3;++i) {
        const DWORD slot=0x8A9024+i*4;
        const DWORD expected=admission.stub.base+rvas[i];
        DWORD target=0;
        const bool read=ReadImage(GameBase,GameImageBytes,slot,&target,4);
        const DWORD exported=reinterpret_cast<DWORD>(GetProcAddress(reinterpret_cast<HMODULE>(admission.stub.base),names[i]));
        if(!read || target!=expected || exported!=target) {
            MEMORY_BASIC_INFORMATION region={};
            const bool mapped=read && target && VirtualQuery(reinterpret_cast<void*>(target),&region,sizeof(region))==sizeof(region);
            Event("\"event\":\"entry-refused\",\"reason\":\"DDRAW-IAT\",\"slot\":\"0x%08lx\",\"index\":%u,\"name\":\"%s\",\"read_succeeded\":%s,"
                  "\"actual\":\"0x%08lx\",\"expected\":\"0x%08lx\",\"exported\":\"0x%08lx\",\"target_query_succeeded\":%s,"
                  "\"target_allocation_base\":\"0x%08lx\",\"target_type\":\"0x%08lx\"",
                  slot,i,names[i],read?"true":"false",target,expected,exported,mapped?"true":"false",
                  mapped?reinterpret_cast<DWORD>(region.AllocationBase):0ul,mapped?region.Type:0ul);
            return false;
        }
    }
    for(const auto& pin:NativePins) if(!HashImage(pin.address,pin.bytes,pin.sha)) { Event("\"event\":\"entry-refused\",\"reason\":\"native-body-guard\",\"address\":\"%p\"",reinterpret_cast<void*>(pin.address)); return false; }
    DWORD globals[3]; const DWORD addresses[3]={0xECA638,0xE8507C,0xE85054};
    for(unsigned i=0;i<3;++i) if(!ReadImage(GameBase,GameImageBytes,addresses[i],&globals[i],4) || globals[i]) { Event("\"event\":\"entry-refused\",\"reason\":\"native-initialization-already-observed\""); return false; }
    if(!OnlyThisAsi(parent)) { Event("\"event\":\"entry-refused\",\"reason\":\"additional-or-unenumerable-ASI\""); return false; }
    const auto& originals=NativeRouter().Originals();
    if(reinterpret_cast<DWORD>(originals.producer)!=0x873700 || reinterpret_cast<DWORD>(originals.step)!=0x871E50 || reinterpret_cast<DWORD>(originals.initializer)!=0x85D7F0 ||
        !bw_terrain_routing::PublishOnce(NativeRouter())) return false;
    NativeRouter().SetObservationEnabled(false);
    const DWORD entries[4]={reinterpret_cast<DWORD>(&MetadataProducerEntry),reinterpret_cast<DWORD>(&RoutingStepPriority),reinterpret_cast<DWORD>(&RoutingStepLoop),reinterpret_cast<DWORD>(&RoutingBootstrap)};
    for(DWORD address:entries) if(!IsExecutable(address,admission.router.base,admission.router.imageBytes)) return false;
    for(unsigned i=0;i<4;++i) {
        MEMORY_BASIC_INFORMATION region={};
        if(VirtualQuery(reinterpret_cast<void*>(bw_metadata_cells::Thunk[i]),&region,sizeof(region))!=sizeof(region) || region.State!=MEM_COMMIT || region.Type!=MEM_IMAGE ||
            reinterpret_cast<DWORD>(region.AllocationBase)!=GameBase || region.Protect!=PAGE_EXECUTE_READ) { Event("\"event\":\"entry-refused\",\"reason\":\"thunk-not-immutable-RX\""); return false; }
    }
    (void)Threads("immediately-before-data-publication-diagnostic-only");
    CellBackend backend; CellActivationPending=1;
    const auto result=bw_metadata_cells::Activate(backend,entries,true);
    if(result.outcome==bw_metadata_cells::Outcome::FatalUnknownForwarding) FatalDispatch();
    CellActivationPending=0;
    if(result.outcome==bw_metadata_cells::Outcome::Committed) NativeRouter().SetObservationEnabled(true);
    Event("\"event\":\"cell-publication-result\",\"outcome\":%u,\"reason\":%u,\"exposed_mask\":%u,\"live_instruction_writes\":0,\"observation_enabled\":%s",static_cast<unsigned>(result.outcome),static_cast<unsigned>(result.reason),result.exposed,result.outcome==bw_metadata_cells::Outcome::Committed?"true":"false");
    return result.outcome==bw_metadata_cells::Outcome::Committed;
}
} // namespace
} // namespace bw_live_metadata

// [debug] save_root=<folder> (18 Dec 2026, test only, off unless the key is present). Every profile and save
// path of runblack 1.42 is built by one function: the thunk at 0x78EA00 jumps to the fan patch's resolver at
// 0x8A89DD, which asks SHGetFolderPathA(CSIDL_PERSONAL) for "<Documents>\My Games\Black & White" and appends
// this->[+4] ("Profiles"). Callers: 0x78EA20 (profile folder; Saved Games, Pictures, Current and the slot
// .sav paths are built on it), 0x78EE40, 0x78EFC0 (creates the folders at start-up) and 0x53F127. Pointing the
// thunk at SaveRootResolver sends all of them to <folder> instead. Fail closed: when the key is present but the
// folder is not under the development install (the game folder's parent), cannot be created, or the thunk does
// not hold the expected bytes, the process ends before any game code runs, so the real folder is never used.
namespace bw_save_root {
char Root[MAX_PATH] = {};
char Summary[512] = {};
constexpr DWORD Thunk = 0x78EA00, Resolver = 0x8A89DD;
bool Contains(const char* text, const char* lower) noexcept {
    const size_t n = strlen(lower);
    for (; *text; ++text) if (_strnicmp(text, lower, n) == 0) return true;
    return false;
}
void __fastcall SaveRootResolver(void* self, void*, char* out) {
    const char* leaf = *reinterpret_cast<char* const*>(static_cast<unsigned char*>(self) + 4);
    sprintf_s(out, 256, "%s\\%s", Root, leaf ? leaf : "");
}
[[noreturn]] void Refuse(const char* reason) noexcept {
    sprintf_s(Summary, "\"event\":\"save-root\",\"state\":\"refused\",\"reason\":\"%s\",\"root\":\"(see render-bridge.ini)\"", reason);
    bw_live_metadata::Event("%s", Summary);
    char line[600]; sprintf_s(line, "{%s}\n", Summary);
    char path[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    char* slash = n && n < MAX_PATH ? strrchr(path, '\\') : nullptr;
    if (slash && !strcpy_s(slash + 1, MAX_PATH - (slash + 1 - path), "save-root-refused.log")) {
        HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(f, line, DWORD(strlen(line)), &w, nullptr); CloseHandle(f); }
    }
    TerminateProcess(GetCurrentProcess(), 0xE05A7E00);
    __fastfail(FAST_FAIL_FATAL_APP_EXIT);
}
void Apply() noexcept {
    char ini[MAX_PATH] = {}, install[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameA(nullptr, ini, MAX_PATH);
    char* slash = n && n < MAX_PATH ? strrchr(ini, '\\') : nullptr;
    if (!slash) return;
    *slash = 0; strcpy_s(install, ini);                       // ...\game
    char* parent = strrchr(install, '\\'); if (!parent) Refuse("no-install-folder");
    parent[1] = 0;                                            // package root (including separator)
    strcat_s(ini, "\\render-bridge.ini");
    char want[MAX_PATH] = {};
    GetPrivateProfileStringA("debug", "save_root", "", want, MAX_PATH, ini);
    if (!want[0]) return;
    // [debug] save_root_for=<folder> (18 Dec 2026): the install the redirect belongs to (the game folder's parent).
    // render-bridge.dev.ini is also copied into release packages; there the folder differs, so the key is ignored
    // and the game keeps its normal save folder instead of ending at the fail-closed check below.
    char owner[MAX_PATH] = {};
    GetPrivateProfileStringA("debug", "save_root_for", "", owner, MAX_PATH, ini);
    if (owner[0]) {
        size_t o = strlen(owner); while (o > 3 && owner[o - 1] == '\\') owner[--o] = 0;
        const size_t i = strlen(install) - 1;                 // install ends with the backslash
        if (o != i || _strnicmp(owner, install, i) != 0) {
            sprintf_s(Summary, "\"event\":\"save-root\",\"state\":\"not-this-install\"");
            bw_live_metadata::Event("%s", Summary);
            return;
        }
    }
    // [debug] save_root_scope=capture (18 Dec 2026): redirect only launches driven by Capture.ps1 / Tour.ps1, which
    // write capture.ini into the game folder before starting the game and remove it afterwards. The test is that
    // file's presence (GetFileAttributes on <game folder>\capture.ini), made here in the entry hook before any game
    // code runs. A hand launch (no capture.ini) keeps the game's normal folder and the user's own profile. Empty or
    // "all" = every launch (old). Any other value is refused like a bad folder.
    char scope[32] = {};
    GetPrivateProfileStringA("debug", "save_root_scope", "", scope, sizeof(scope), ini);
    if (scope[0] && _stricmp(scope, "all") != 0) {
        if (_stricmp(scope, "capture") != 0) Refuse("unknown-scope");
        char marker[MAX_PATH] = {};
        strcpy_s(marker, ini);                                // <game folder>\render-bridge.ini -> <game folder>\capture.ini
        char* cut = strrchr(marker, '\\');
        if (!cut || strcpy_s(cut + 1, MAX_PATH - (cut + 1 - marker), "capture.ini")) Refuse("bad-or-long-path");
        if (GetFileAttributesA(marker) == INVALID_FILE_ATTRIBUTES) {
            sprintf_s(Summary, "\"event\":\"save-root\",\"state\":\"hand-launch\",\"scope\":\"capture\"");
            bw_live_metadata::Event("%s", Summary);
            return;
        }
    }
    char full[MAX_PATH] = {};
    const DWORD f = GetFullPathNameA(want, MAX_PATH, full, nullptr);
    if (!f || f >= 160) Refuse("bad-or-long-path");          // callers' buffers are 256 bytes with subfolders appended
    while (strlen(full) > 3 && full[strlen(full) - 1] == '\\') full[strlen(full) - 1] = 0;
    if (_strnicmp(full, install, strlen(install)) != 0 || strlen(full) <= strlen(install)) Refuse("outside-development-install");
    if (strstr(full, "..") || Contains(full, "my games") || Contains(full, "onedrive")) Refuse("forbidden-path");
    for (char* p = full + 3; *p; ++p) if (*p == '\\') { *p = 0; CreateDirectoryA(full, nullptr); *p = '\\'; }
    CreateDirectoryA(full, nullptr);
    const DWORD attributes = GetFileAttributesA(full);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) Refuse("folder-unavailable");
    strcpy_s(Root, full);
    unsigned char* thunk = reinterpret_cast<unsigned char*>(Thunk);
    unsigned char expected[5] = {0xE9}; const DWORD oldRel = Resolver - (Thunk + 5); memcpy(expected + 1, &oldRel, 4);
    unsigned char now[5] = {};
    if (!bw_live_metadata::ReadMetadata(Thunk, now, 5) || memcmp(now, expected, 5) != 0) Refuse("thunk-bytes-differ");
    DWORD protect = 0;
    if (!VirtualProtect(thunk, 5, PAGE_EXECUTE_READWRITE, &protect)) Refuse("thunk-protect");
    const DWORD newRel = DWORD(reinterpret_cast<std::uintptr_t>(&SaveRootResolver)) - (Thunk + 5);
    memcpy(thunk + 1, &newRel, 4);
    DWORD ignored = 0; VirtualProtect(thunk, 5, protect, &ignored);
    FlushInstructionCache(GetCurrentProcess(), thunk, 5);
    DWORD check = 0; memcpy(&check, thunk + 1, 4);
    if (thunk[0] != 0xE9 || check != newRel) Refuse("thunk-write-failed");
    char escaped[MAX_PATH * 2] = {}; size_t k = 0;
    for (const char* c = Root; *c && k + 2 < sizeof(escaped); ++c) { if (*c == '\\') escaped[k++] = '\\'; escaped[k++] = *c; }
    sprintf_s(Summary, "\"event\":\"save-root\",\"state\":\"redirected\",\"root\":\"%s\",\"thunk\":\"0x%08lx\"", escaped, Thunk);
    bw_live_metadata::Event("%s", Summary);
}
} // namespace bw_save_root
extern "C" const char* BWSaveRootSummary() { return bw_save_root::Summary; }
extern "C" void BWCaptureInstall();
extern "C" void BWMovieInstall();

extern "C" __declspec(noinline) DWORD WINAPI BWMetadataEntry() {
    const auto caller=reinterpret_cast<DWORD>(_ReturnAddress());
    if(InterlockedCompareExchange(&bw_live_metadata::Once,1,0)) return 0;
    __try { (void)bw_live_metadata::Entry(caller); }
    __except(EXCEPTION_EXECUTE_HANDLER) { if(bw_live_metadata::CellActivationPending) bw_live_metadata::FatalDispatch(); }
    // After the terrain entry's own image checks, before the game reaches game start.
    __try { BWCaptureInstall(); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    __try { BWMovieInstall(); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    bw_save_root::Apply();   // fails closed (ends the process) when asked for and not possible
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE,DWORD,LPVOID) { return TRUE; }
