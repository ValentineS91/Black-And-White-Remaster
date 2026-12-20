// Included inside surface_field. Keep both the weather planes and their offsets
// intact. The spare words in the seqlocked header advertise a separate immutable
// stream list for the verified landscape only. World axes are X and Z.
namespace script_streams {
static constexpr DWORD magic=0x31535742u; // BWS1
static constexpr size_t limit=1024;
struct Segment { float x0,z0,x1,z1; };
struct Shared {
    DWORD tag,version;
    volatile LONG seq;
    DWORD land,generation,count,reserved[10];
    Segment lines[limit];
};
static_assert(offsetof(Shared,lines)==64 && sizeof(Shared)==16448, "BWStreamV1 layout");
struct Map {
    ground_cover::Habitat signature;
    std::vector<Segment> lines;
    bool Parse(FILE* f,int land) {
        char expected[96],line[1024];
        sprintf_s(expected,"LOAD_LANDSCAPE(\".\\DATA\\LANDSCAPE\\Land%d.lnd\")",land);
        bool matched=false,hasPoint=false;
        int current=-1;
        float px=0,pz=0;
        while (fgets(line,sizeof(line),f)) {
            if (!strchr(line,'\n') && !feof(f)) return false;
            line[strcspn(line,"\r\n")]=0;
            const char* s=line+strspn(line," \t");
            if (strncmp(s,"LOAD_LANDSCAPE",14)==0) {
                if (matched || strcmp(s,expected)!=0) return false;
                matched=true;
            } else if (strncmp(s,"CREATE_STREAM",13)==0) {
                int id=-1;
                char end=0,quote=0,extra=0;
                if (sscanf_s(s,"CREATE_STREAM(%d%c %c",&id,&end,1u,&extra,1u)==2 && end==')') {
                    if (id<0 || id<=current) return false;
                    current=id; hasPoint=false; // Land 4 also has a final empty stream.
                    continue;
                }
                float x=0,z=0;
                if (sscanf_s(s,"CREATE_STREAM_POINT(%d, \"%f,%f%c%c %c",&id,&x,&z,&quote,1u,&end,1u,&extra,1u)!=5 ||
                    quote!='"' || end!=')' || id<0 || id!=current ||
                    !(x>0 && x<5120 && z>0 && z<5120)) return false;
                if (hasPoint) {
                    const float d2=(x-px)*(x-px)+(z-pz)*(z-pz);
                    if (!(d2>0 && d2<=128.f*128.f) || lines.size()>=limit) return false;
                    lines.push_back({px,pz,x,z});
                }
                px=x; pz=z; hasPoint=true;
            }
        }
        return matched && !ferror(f);
    }
};
static Map maps[5];
static bool enabled=false;
static Shared* shared=nullptr;
static HANDLE mapping=nullptr;
static DWORD generation=0,active=0,firstBlock=0;
static void Load(const wchar_t* dir) {
    for (int i=1;i<=5;++i) {
        Map m;
        wchar_t path[MAX_PATH];
        FILE* f=nullptr;
        swprintf_s(path,L"%lsData\\Landscape\\Land%d.lnd",dir,i);
        if (_wfopen_s(&f,path,L"rb")) continue;
        const bool valid=m.signature.Landscape(f); fclose(f);
        if (!valid) continue;
        swprintf_s(path,L"%lsScripts\\Land%d.txt",dir,i);
        if (_wfopen_s(&f,path,L"rt")) continue;
        const bool parsed=m.Parse(f,i); fclose(f);
        if (parsed) maps[i-1]=std::move(m);
    }
}
static void Configure(const wchar_t* path) {
    enabled=GetPrivateProfileIntW(L"weather",L"script_streams",0,path)==1;
    if (!enabled) return;
    wchar_t dir[MAX_PATH]={};
    if (GetModuleFileNameW(nullptr,dir,MAX_PATH)>=MAX_PATH-32) return;
    if (auto slash=wcsrchr(dir,L'\\')) {
        slash[1]=0;
        try { Load(dir); } catch (...) { enabled=false; }
    }
}
static bool Open() {
    if (shared) return true;
    mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(Shared),L"Local\\BWStreamV1");
    if (!mapping) return false;
    if (GetLastError()!=ERROR_ALREADY_EXISTS)
        shared=static_cast<Shared*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(Shared)));
    if (!shared) { CloseHandle(mapping); mapping=nullptr; return false; }
    return true;
}
static DWORD Identify() {
    DWORD found=0;
    for (DWORD i=0;i<5;++i) if (maps[i].signature.Matches()) {
        if (found) return 0; // ambiguous map
        found=i+1;
    }
    return found;
}
// Called under the weather writer's seqlock. Publish the segment snapshot
// first, then the tuple consumed by the renderer. Ignore stale terrain caches
// on map switches, including the frame before terrain_heights gets refreshed.
static void Update(Header* h,bool off) {
    if (!enabled) return;
    using namespace terrain_heights;
    h->pad[0]=h->pad[1]=h->pad[2]=0;
    if (off || !filledFirst || weather_tools::Dword(0x00e9cd70)!=DWORD(filledCount) ||
        weather_tools::Dword(0x00e9c564+4)!=filledFirst) return;
    const DWORD id=Identify();
    if (!id || maps[id-1].lines.empty()) { active=0; return; }
    if (id!=active || firstBlock!=filledFirst) {
        if (!Open()) return;
        const auto& lines=maps[id-1].lines;
        if (!++generation) ++generation;
        InterlockedIncrement(&shared->seq);
        MemoryBarrier();
        shared->tag=magic; shared->version=1;
        shared->land=id; shared->generation=generation; shared->count=DWORD(lines.size());
        memcpy(shared->lines,lines.data(),lines.size()*sizeof(Segment));
        MemoryBarrier();
        InterlockedIncrement(&shared->seq);
        active=id; firstBlock=filledFirst;
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile,"{\"event\":\"script-streams\",\"land\":%lu,\"generation\":%lu,\"segments\":%zu}\n",id,generation,lines.size());
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    h->pad[0]=magic; h->pad[1]=id; h->pad[2]=generation;
}
} // namespace script_streams
