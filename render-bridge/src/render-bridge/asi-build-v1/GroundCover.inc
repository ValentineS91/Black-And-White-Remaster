// Opt-in [ground_cover] decoration. Observe only drawn terrain cells, keep
// sampled page colours on the render thread and submit one opaque batch just
// before the foreground depth reset. One generated colour ramp. No physics or save data.
namespace ground_cover {
static bool enabled = false;
static float radius = 90.f, density = 1.f, size = 1.f;
// These are initial woodland habitats. Cleared groves retain their litter.
// Match the installed script's landscape, block count and interior elevations
// before using it, so a map switch cannot carry over previous placements.
struct Habitat {
    struct Sample { int x, z; unsigned char h; };
    LONG blocks=0;
    std::vector<Sample> elevations;
    std::vector<std::pair<float,float>> trees;
    bool Matches() const {
        using namespace terrain_heights;
        if (blocks!=filledCount || elevations.size()<8 || !(filledScale>0)) return false;
        size_t ok=0;
        for (auto q:elevations) if (std::abs(At(q.x,q.z)-q.h*filledScale)<.05f) ++ok;
        return ok*10>=elevations.size()*9;
    }
    // Same layout as tools/terrain/lnd.py. Only read block centres.
    bool Landscape(FILE* f) {
        DWORD header[263]={};
        if (fread(header,sizeof(header),1,f)!=1 || header[0]<9 || header[0]>1025 ||
            header[259]!=2520 || header[262]>4096) return false;
        blocks=LONG(header[0]);
        for (DWORD i=0;i<header[262];++i) {
            DWORD desc[5]={};
            if (fread(desc,sizeof(desc),1,f)!=1 || desc[4]<4 || desc[4]>(1u<<25) ||
                fseek(f,LONG(desc[4])-4,SEEK_CUR)) return false;
        }
        for (LONG i=1;i<blocks;++i) {
            unsigned char data[2520];
            if (fread(data,sizeof(data),1,f)!=1) return false;
            DWORD bx,bz;
            memcpy(&bx,data+2324,4); memcpy(&bz,data+2328,4);
            if (bx>=32 || bz>=32) return false;
            const unsigned char h=data[8*(8*17+8)+4];
            if (h>=8) elevations.push_back({int(16*bx+8),int(16*bz+8),h});
        }
        return elevations.size()>=8;
    }
    bool Script(FILE* f,int land) {
        char line[1024];
        bool match=false;
        while (trees.size()<8192 && fgets(line,sizeof(line),f)) {
            int id=0;
            if (sscanf_s(line," LOAD_LANDSCAPE(\".\\DATA\\LANDSCAPE\\Land%d",&id)==1) match=id==land;
            float x=0,z=0;
            if (sscanf_s(line," CREATE_NEW_TREE( %*d, \"%f,%f",&x,&z)==2 &&
                x>0 && x<5120 && z>0 && z<5120) trees.emplace_back(x,z);
        }
        return match && !trees.empty();
    }
};
static Habitat maps[5];
static void LoadWoods(const wchar_t* dir) {
    for (int i=1;i<=5;++i) {
        Habitat map;
        wchar_t path[MAX_PATH]={};
        FILE* f=nullptr;
        swprintf_s(path,L"%lsData\\Landscape\\Land%d.lnd",dir,i);
        if (_wfopen_s(&f,path,L"rb")) continue;
        const bool landscape=map.Landscape(f); fclose(f);
        if (!landscape) continue;
        swprintf_s(path,L"%lsScripts\\Land%d.txt",dir,i);
        if (_wfopen_s(&f,path,L"rt")) continue;
        const bool script=map.Script(f,i); fclose(f);
        if (script) maps[i-1]=std::move(map);
    }
}
static void Configure(const wchar_t* path) {
    enabled = GetPrivateProfileIntW(L"ground_cover", L"enabled", 0, path) == 1;
    if (!enabled) return;
    if (GetPrivateProfileIntW(L"ground_cover", L"script_woods", 0, path)==1) {
        wchar_t file[MAX_PATH]={};
        if (GetModuleFileNameW(nullptr,file,MAX_PATH)<MAX_PATH-32) {
            if (auto slash=wcsrchr(file,L'\\')) { slash[1]=0; LoadWoods(file); }
        }
    }
    auto setting = [&](const wchar_t* key, int fallback, int lo, int hi) {
        return float((std::clamp)(int(GetPrivateProfileIntW(L"ground_cover", key, fallback, path)), lo, hi));
    };
    radius = setting(L"radius", 90, 20, 140);
    size = setting(L"size", 100, 25, 250) * .01f;
    density = setting(L"density", 100, 0, 200) * .01f;
}
struct Random {
    DWORD s;
    float next() {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        return float(s >> 8) * (1.f / 16777216.f);
    }
};
struct Point { float x, y, z; };
struct Root {
    Point p;
    float dx, dz;             // actual plane, y change per horizontal unit
    DWORD seed;
    bool green, sand;
};
struct Patch {
    const void* block = nullptr;
    const void* page = nullptr;
    LONG version = 0, stamp = -1;
    DWORD hash = 0;
    int bx = 0, bz = 0;
    float map[6] = {};
    std::vector<Root> roots;
    unsigned first[257] = {};
};
struct Box { float x0, z0, x1, z1; };
struct Site { Root root; float fade; };
static Patch patches[16];
static std::vector<Box> fitted;
static std::vector<std::pair<float,float>> closeTrees;
static size_t treeCount=0;
static std::vector<Site> sites;
static std::unordered_set<DWORD> cells;
static LONG frame = -1, drawn = -1;
static DWORD reads = 0, misses = 0, budget = 0;
static Point eye = {};
static void Begin() {
    if (frame == Frames) return;
    sites.clear(); fitted.clear(); cells.clear(); closeTrees.clear(); budget = 2;
    frame = Frames;
}
static void TreeAt(float x,float z) {
    Begin();
    if (closeTrees.size()<512) closeTrees.emplace_back(x,z);
}

// Static y-fitted primitives are used for buildings, fields and similar
// footprints. Never plant inside them. Their margins get short worn cover.
static void Footprint(const D3DMATRIX& w, const unsigned char* vb, DWORD n, DWORD stride) {
    if (!enabled || !n || bw_compare::Original() || BWTourGameColour) return;
    Begin();
    if (fitted.size() >= 256) return;
    Box b = {1.e9f,1.e9f,-1.e9f,-1.e9f};
    for (DWORD i=0; i<n; ++i) {
        float v[3]; memcpy(v, vb + size_t(i) * stride, sizeof(v));
        const float x=w._41+v[0]*w._11+v[1]*w._21+v[2]*w._31, z=w._43+v[0]*w._13+v[1]*w._23+v[2]*w._33;
        b.x0=(std::min)(b.x0,x); b.z0=(std::min)(b.z0,z);
        b.x1=(std::max)(b.x1,x); b.z1=(std::max)(b.z1,z);
    }
    if (b.x1-b.x0>1.f && b.z1-b.z0>1.f && b.x1-b.x0<75.f && b.z1-b.z0<75.f) fitted.push_back(b);
}

// UV maps are per draw and textures are pooled. Use a non-blocking read only
// on a cache miss. Copy the native A4R4G4B4 page and release it before doing math.
static bool Page(IDirect3DDevice7* d, const void* expected, WORD* pixels) {
    IDirectDrawSurface7* tex=nullptr;
    if (FAILED(d->GetTexture(0,&tex)) || !tex) return false;
    DDSURFACEDESC2 desc={}; desc.dwSize=sizeof(desc);
    bool ok=false;
    if (tex==expected && SUCCEEDED(tex->Lock(nullptr,&desc,DDLOCK_READONLY|DDLOCK_DONOTWAIT|DDLOCK_NOSYSLOCK,nullptr))) {
        const auto& fmt=desc.ddpfPixelFormat;
        ok=desc.lpSurface && desc.dwWidth==256 && desc.dwHeight==256 && desc.lPitch>=512 &&
            fmt.dwRGBBitCount==16 && fmt.dwRBitMask==0xf00 && fmt.dwGBitMask==0xf0 && fmt.dwBBitMask==15;
        if (ok) for (unsigned y=0; y<256; ++y)
            memcpy(pixels+256*y, static_cast<const unsigned char*>(desc.lpSurface)+size_t(y)*desc.lPitch,512);
        tex->Unlock(nullptr);
    }
    tex->Release();
    return ok;
}

template<class Mesh, class Variant>
static Patch* Lookup(IDirect3DDevice7* d, const Mesh& e, const Variant& w) {
    Patch* slot=&patches[0];
    for (Patch& p : patches) {
        if (p.block==e.block && p.bx==e.bx && p.bz==e.bz) {
            bool same=p.version==e.version && p.hash==e.hash && p.page==w.texture;
            for (int i=0; same && i<6; ++i) same=std::abs(p.map[i]-w.map[i])<1.e-5f;
            if (same && frame-p.stamp<600) return &p;
            slot=&p; break;
        }
        if (p.stamp<slot->stamp) slot=&p;
    }
    if (!budget) return nullptr;
    --budget;
    static WORD pixels[256*256];
    if (!Page(d,w.texture,pixels)) { ++misses; return nullptr; }
    ++reads;
    Patch& p=*slot;
    p.block=e.block; p.bx=e.bx; p.bz=e.bz; p.page=w.texture; p.hash=e.hash; p.version=e.version;
    memcpy(p.map,w.map,sizeof(p.map)); p.stamp=frame; p.roots.clear();
    for (unsigned cell=0; cell<256; ++cell) {
        p.first[cell]=unsigned(p.roots.size());
        const DWORD gx=DWORD(e.bx)+(cell&15), gz=DWORD(e.bz)+(cell>>4);
        for (unsigned k=e.cellStart[cell]; k+2<e.cellStart[cell+1]; k+=3) {
            const auto& a=e.vertices[e.indices[k]];
            const auto& b=e.vertices[e.indices[k+1]];
            const auto& c=e.vertices[e.indices[k+2]];
            const float bx=b.x-a.x,bz=b.z-a.z,cx=c.x-a.x,cz=c.z-a.z,det=bx*cz-bz*cx;
            if (std::abs(det)<1.e-5f) continue;
            // Probability scales with projected triangle area, independent of tessellation.
            Random r{(gx*73856093u ^ gz*19349663u ^ (1+k-e.cellStart[cell])*83492791u) | 1u};
            if (r.next()>.052f*std::abs(det)*density) continue;
            const float dx=((b.y-a.y)*cz-(c.y-a.y)*bz)/det, dz=(bx*(c.y-a.y)-cx*(b.y-a.y))/det;
            if (!(dx*dx+dz*dz<.38f)) continue;
            float f=r.next(), g=r.next();
            if (f+g>1.f) { f=1.f-f; g=1.f-g; }
            const float h=1.f-f-g;
            const Point q={a.x+f*bx+g*cx,h*a.y+f*b.y+g*c.y,a.z+f*bz+g*cz};
            if (!(q.y>sea_surface::level+.08f && q.y<90.f)) continue;
            const float u=h*a.u+f*b.u+g*c.u, v=h*a.v+f*b.v+g*c.v;
            if (!(u>=0.f && u<1.f && v>=0.f && v<1.f)) continue;
            const WORD texel=pixels[int(v*256.f)*256+int(u*256.f)];
            const int red=(texel>>8)&15, green=(texel>>4)&15, blue=texel&15;
            if ((texel>>12)<6 || green<3 || blue>=green || blue>=red || blue>10) continue;
            const bool meadow=green>=red && green-blue>=2;
            const bool sand=red>=green && green>=blue+2 && red>=7;
            if (!meadow && !sand) continue;
            p.roots.push_back({q,dx,dz,r.s,meadow,sand});
        }
    }
    p.first[256]=unsigned(p.roots.size());
    return &p;
}

template<class Mesh, class Variant>
static void Collect(IDirect3DDevice7* d, const Mesh& e, const Variant& w, const bool* covered, const CpuCamera& cam) {
    if (!enabled || !cam.valid || bw_compare::Original() || BWTourGameColour || !w.texture || interior::Inside()) return;
    Begin();
    auto axis = [&](int j) { return -(cam.t[0]*cam.inv[j]+cam.t[1]*cam.inv[j+3]+cam.t[2]*cam.inv[j+6]); };
    eye={axis(0),axis(1),axis(2)};
    if (eye.y>90.f+radius || eye.x<10.f*e.bx-radius || eye.x>10.f*(e.bx+16)+radius ||
        eye.z<10.f*e.bz-radius || eye.z>10.f*(e.bz+16)+radius) return;
    // Native ground maps one 160-unit block to 1/4, 1/2 or 1 page. Reject decals.
    if (std::abs(w.map[0])>.0001f || std::abs(w.map[4])>.0001f ||
        w.map[1]<.0014f || w.map[1]>.0064f || std::abs(w.map[1]-w.map[3])>.0001f) return;
    const Patch* p=Lookup(d,e,w);
    if (!p) return;
    for (unsigned i=0; i<256; ++i) {
        if (!covered[i] || p->first[i]==p->first[i+1]) continue;
        if (!cells.insert(((DWORD(e.bz)+(i>>4))<<16)|(DWORD(e.bx)+(i&15))).second) continue;
        for (unsigned j=p->first[i]; j<p->first[i+1]; ++j) {
            const Root& plant=p->roots[j]; const Point q=plant.p;
            const float dx=q.x-eye.x, dy=q.y-eye.y, dz=q.z-eye.z, r2=dx*dx+dy*dy+dz*dz;
            if (!(r2<radius*radius)) continue;
            auto view = [&](int n) { return dx*cam.r[n]+dy*cam.r[n+3]+dz*cam.r[n+6]; };
            const float depth=view(2);
            if (depth< -3.f || std::abs(view(0)*cam.cotX)>depth+6.f || std::abs(view(1)*cam.cotY)>depth+6.f) continue;
            const float f=(std::min)(1.f,(1.f-std::sqrt(r2)/radius)*2.6f);
            sites.push_back({plant,f*f*(3.f-2.f*f)});
        }
    }
}

// Shapes use the local terrain plane. Tapered bent leaves carry darker
// bases. Faceted mounds, folded fallen leaves and petals share the batch.
// Remix brightens untextured diffuse geometry. Put albedo in a single
// immutable 64x128 ARGB texture, with a separate ramp per material and
// vertical padding so linear filtering cannot mix neighbouring colours.
static constexpr DWORD colours[]={
    0x9ec12fu,0x8eb22au,0x78652bu,0x536224u, // two grasses, rush, moss
    0x796441u,0x77491fu,0x573b1du,0x455825u, // stone, oak litter, stem
    0xbca778u,0xcd8e21u,0xb06e11u,0x826627u,0x633517u
};
struct Shade { int row; float light; };
static Shade Tint(Shade col,float light) { return {col.row,col.light*light}; }
static DWORD Texel(int row,float light) {
    const DWORD rgb=colours[row];
    auto channel=[&](int shift){return DWORD((std::min)(255.f,light*float((rgb>>shift)&255)))<<shift;};
    return 0xff000000u|channel(16)|channel(8)|channel(0);
}
struct Vertex { Point p; DWORD colour; float u,v; };
static std::vector<Vertex> vertices;
static std::vector<WORD> indices;
static int counts[7]={};
static void Tri(int a,int b,int c) {
    indices.push_back(WORD(a)); indices.push_back(WORD(b)); indices.push_back(WORD(c));
}
struct Sprig {
    Root r;
    float scale;
    Random rng;
    void V(float x,float y,float z,Shade col) const {
        vertices.push_back({{r.p.x+scale*x,r.p.y+scale*(y+x*r.dx+z*r.dz),r.p.z+scale*z},
            0xffffffffu,(.5f+42.f*col.light)/64.f,(col.row+.5f+.11f*std::sin(7.f*x+3.f*z))/16.f});
    }
    void Blade(float angle,float width,float height,float reach,Shade col,float base=0.f,float x=0.f,float z=0.f,bool meadow=false) {
        const float u=std::cos(angle), v=std::sin(angle), a=width*v,b=-width*u;
        int n=int(vertices.size());
        const Shade lo=Tint(col,meadow?.72f:.53f), mid=Tint(col,meadow?.98f:.89f);
        V(x+a+.06f*u,base-.04f,z+b+.06f*v,lo); V(x-a+.06f*u,base-.04f,z-b+.06f*v,lo);
        V(x+a*.68f+.35f*reach*u,base+height*.67f,z+b*.68f+.35f*reach*v,mid);
        V(x-a*.68f+.35f*reach*u,base+height*.67f,z-b*.68f+.35f*reach*v,mid);
        V(x+reach*u,base+height,z+reach*v,Tint(col,meadow?1.12f:1.2f));
        Tri(n,n+1,n+2); Tri(n+2,n+1,n+3); Tri(n+2,n+3,n+4);
    }
    void Mound(float x,float y,float z,float rad,float height,Shade col) {
        const int n=int(vertices.size());
        V(x+.08f*rad,y+height,z,Tint(col,1.07f));
        for (int j=0;j<6;++j) {
            const float a=1.04719755f*j, u=rad*std::cos(a), v=rad*.74f*std::sin(a);
            const float h=height*(.47f+.39f*rng.next());
            V(x+u*.76f,y+h,z+v*.76f,Tint(col,.78f+.24f*rng.next()));
            V(x+u,y-.06f,z+v,Tint(col,.56f));
            const int k=n+1+j*2, m=n+1+((j+1)%6)*2;
            Tri(n,m,k); Tri(k,m,m+1); Tri(k,m+1,k+1);
        }
    }
    void Draw(int type) {
        ++counts[type];
        const float a=6.2831853f*rng.next();
        if (type==2 || type==3 || type==6) {
            const float rad=.14f+.27f*rng.next();
            const Shade col={type==3?3:4,.72f+.36f*rng.next()};
            Mound(0,0,0,rad,rad*(type==3?.21f:.53f),col);
            Mound(std::cos(a)*rad*1.15f,0,std::sin(a)*rad*1.15f,rad*.47f,rad*.22f,col);
        } else if (type==4) {
            for (int j=0;j<4;++j) {
                const float b=a+2.4f*j, u=.34f*std::cos(b), v=.34f*std::sin(b);
                const Shade col={j%2?5:6,.77f+.31f*rng.next()};
                const int n=int(vertices.size());
                V(u,.016f,v,col); V(u*1.5f-v*.2f,.041f,v*1.5f+u*.2f,col);
                V(u*1.5f+v*.2f,.028f,v*1.5f-u*.2f,col); V(2*u,.019f,2*v,Tint(col,1.15f));
                Tri(n,n+1,n+2); Tri(n+2,n+1,n+3);
            }
        } else {
            const bool reed=type==5;
            const Shade col={reed?2:(rng.next()<.5f?0:1),.81f+.31f*rng.next()};
            if (reed) {
                for (int j=0;j<7;++j) {
                    const float height=1.05f*(.54f+.52f*rng.next()), reach=.15f+.32f*rng.next();
                    Blade(a+2.39996f*j,.054f,height,reach,col);
                }
            } else {
                // A low fan or several small crowns per root. Keep the whole tuft
                // on its original plane, with deterministic sub-clump offsets.
                const bool low=rng.next()<.61f;
                const int crowns=type==0 && rng.next()<.32f ? 2+int(rng.next()*2.f) : 1;
                for (int i=0;i<crowns;++i) {
                    const float yaw=a+i*2.4f, dist=i ? .24f+.19f*rng.next() : 0.f;
                    const float x=dist*std::cos(yaw), z=dist*std::sin(yaw);
                    const float k=i ? .62f : 1.f;
                    const int blades=(crowns>1 ? 3 : 5)+int(rng.next()*4.f);
                    const float h=k*(low?.19f:.32f)*(.75f+.50f*rng.next());
                    for (int j=0;j<blades;++j) {
                        const float height=h*(.57f+.5f*rng.next());
                        const float reach=k*(low?.28f:.17f)+.22f*rng.next();
                        Blade(yaw+2.4f*j+.46f*rng.next(),k*(low?.059f:.043f),height,reach,col,0.f,x,z,true);
                    }
                }
            }
            if (type==1) {
                const Shade petal={rng.next()<.54f?8:9,1.f};
                Blade(a,.026f,.53f,.02f,{7,1.f});
                for (int j=0;j<5;++j) Blade(a+1.256637f*j,.05f,.066f,.16f,petal,.49f);
                Mound(0,.477f,0,.064f,.069f,{10,1.f});
            }
            if (reed) {
                Blade(a,.026f,1.18f,.023f,{11,1.f});
                Mound(.02f,1.f,0,.054f,.225f,{12,1.f});
            }
        }
    }
};

static void Build() {
    vertices.clear(); indices.clear(); memset(counts,0,sizeof(counts));
    static std::vector<std::pair<float,float>> trees;
    trees.clear();
    auto tree=[&](float x,float z) {
        if (std::abs(x-eye.x)<radius+7.f && std::abs(z-eye.z)<radius+7.f) trees.emplace_back(x,z);
    };
    for (const auto& map : maps) if (map.Matches()) {
        for (const auto& t : map.trees) tree(t.first,t.second);
        break;
    }
    for (const auto& t : closeTrees) tree(t.first,t.second);
    for (const auto& d : forest_trees::donors) for (const auto& t : d.seenAt) tree(t.first,t.second);
    for (const auto& entry : forest_trees::cache) if (entry.second.lastFrame==frame)
        for (const auto& t : entry.second.trees) tree(t.x,t.z);
    treeCount=trees.size();
    for (const Site& site : sites) {
        if (vertices.size()>60000) break;
        const Root& r=site.root;
        const float x=r.p.x, z=r.p.z;
        float dist=10.f;
        for (const Box& b : fitted) {
            const float d=(std::max)((std::max)(b.x0-x,x-b.x1),(std::max)(b.z0-z,z-b.z1));
            dist=(std::min)(dist,d);
        }
        if (dist<.18f) continue;
        bool woods=false;
        for (const auto& t : trees) {
            const float dx=t.first-x, dz=t.second-z;
            if (dx*dx+dz*dz<36.f) { woods=true; break; }
        }
        Random rng{r.seed};
        const float roll=rng.next();
        const float height=r.p.y-sea_surface::level;
        int type=0; // grass, flower, pebble, moss, leaf, reed, fitted-edge gravel
        if (dist<1.55f) type=6;
        else if (height<3.8f && (r.sand || r.green)) {
            // The dry lip on a sloped shore is often 3–5 altitude steps
            // above water. Preserve open sand between small reed clumps.
            if (r.dx*r.dx+r.dz*r.dz<.12f && roll<.29f && std::cos(x*.49f+z*.35f)>.06f) type=5;
            else if (roll>.83f) type=2;
            else continue;
        }
        else if (woods && r.green) type=roll<.46f?4:3;
        else if (r.green) {
            const float patch=std::sin(x*.24f+z*.13f)*std::sin(z*.31f-x*.12f);
            if (patch<-.23f || height<2.f) continue;
            type=roll<.065f && patch>.17f ? 1 : (roll>.95f?2:0);
        } else if (roll<.15f) type=2;
        else continue;
        const float s=site.fade*size*(.65f+.75f*rng.next())*(type==6?.64f:1.f);
        if (s<.07f) continue;
        Sprig plant{r,s,rng}; plant.Draw(type);
    }
}

static DWORD unavailable=0;
static HRESULT textureRead=S_OK;
static IDirectDrawSurface7* Ramp(IDirect3DDevice7* d) {
    static IDirectDrawSurface7* ramp=nullptr;
    static IDirect3DDevice7* owner=nullptr;
    if (ramp && owner==d && ramp->IsLost()==DD_OK) return ramp;
    if (ramp) { ramp->Release(); ramp=nullptr; }
    IDirect3D7* d3d=nullptr; IDirectDraw7* dd=nullptr;
    if (FAILED(d->GetDirect3D(&d3d)) || !d3d) return nullptr;
    const HRESULT query=d3d->QueryInterface(IID_IDirectDraw7,reinterpret_cast<void**>(&dd));
    d3d->Release();
    if (FAILED(query) || !dd) return nullptr;
    DDSURFACEDESC2 sd={}; sd.dwSize=sizeof(sd);
    sd.dwFlags=DDSD_CAPS|DDSD_HEIGHT|DDSD_WIDTH|DDSD_PIXELFORMAT;
    sd.dwWidth=64; sd.dwHeight=128;
    sd.ddsCaps.dwCaps=DDSCAPS_TEXTURE; sd.ddsCaps.dwCaps2=DDSCAPS2_TEXTUREMANAGE;
    auto& fmt=sd.ddpfPixelFormat; fmt.dwSize=sizeof(fmt);
    fmt.dwFlags=DDPF_RGB|DDPF_ALPHAPIXELS; fmt.dwRGBBitCount=32;
    fmt.dwRBitMask=0xff0000; fmt.dwGBitMask=0xff00; fmt.dwBBitMask=0xff; fmt.dwRGBAlphaBitMask=0xff000000;
    const HRESULT result=dd->CreateSurface(&sd,&ramp,nullptr);
    dd->Release();
    if (FAILED(result) || !ramp) { ramp=nullptr; return nullptr; }
    DDSURFACEDESC2 data={}; data.dwSize=sizeof(data);
    if (FAILED(ramp->Lock(nullptr,&data,DDLOCK_WAIT|DDLOCK_WRITEONLY,nullptr))) {
        ramp->Release(); ramp=nullptr; return nullptr;
    }
    const bool valid=data.lpSurface && data.lPitch>=256;
    if (valid) for (int y=0;y<128;++y) {
        DWORD* row=reinterpret_cast<DWORD*>(static_cast<unsigned char*>(data.lpSurface)+size_t(y)*data.lPitch);
        for (int x=0;x<64;++x) row[x]=Texel((std::min)(12,y/8),float(x)/42.f);
    }
    if (FAILED(ramp->Unlock(nullptr)) || !valid) { ramp->Release(); ramp=nullptr; return nullptr; }
    owner=d;
    return ramp;
}
static HRESULT Submit(IDirect3DDevice7* d,const CpuCamera& cam) {
    const D3DRENDERSTATETYPE rs[]={D3DRENDERSTATE_LIGHTING,D3DRENDERSTATE_CULLMODE,D3DRENDERSTATE_ALPHABLENDENABLE,
        D3DRENDERSTATE_ALPHATESTENABLE,D3DRENDERSTATE_ZENABLE,D3DRENDERSTATE_ZWRITEENABLE,D3DRENDERSTATE_ZFUNC,
        D3DRENDERSTATE_TEXTUREFACTOR,D3DRENDERSTATE_FOGENABLE};
    const DWORD want[]={FALSE,D3DCULL_NONE,FALSE,FALSE,TRUE,TRUE,D3DCMP_LESSEQUAL,0xffffffffu,FALSE};
    const D3DTEXTURESTAGESTATETYPE ts[]={D3DTSS_COLOROP,D3DTSS_COLORARG2,D3DTSS_ALPHAOP,D3DTSS_ALPHAARG2,D3DTSS_COLOROP,D3DTSS_ALPHAOP};
    const DWORD tw[]={D3DTOP_SELECTARG2,D3DTA_TEXTURE,D3DTOP_SELECTARG2,D3DTA_TEXTURE,D3DTOP_DISABLE,D3DTOP_DISABLE};
    DWORD old[9]={}, stage[6]={};
    D3DMATRIX world,view,proj;
    unavailable=0;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD,&world))) unavailable|=1u<<16;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_VIEW,&view))) unavailable|=1u<<17;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION,&proj))) unavailable|=1u<<18;
    if (unavailable) return E_FAIL;
    // DX7 wrappers may refuse optional fixed-function state queries. Never
    // mutate a state we cannot restore. The depth quad is often untextured,
    // in which case GetTexture returns E_FAIL with a null output. Restore
    // that empty binding after the textured batch.
    for (int i=0;i<9;++i) if (FAILED(d->GetRenderState(rs[i],old+i))) unavailable|=1u<<i;
    for (int i=0;i<6;++i) if (FAILED(d->GetTextureStageState(i/4,ts[i],stage+i))) unavailable|=1u<<(9+i);
    IDirectDrawSurface7* tex=nullptr;
    textureRead=d->GetTexture(0,&tex);
    if (FAILED(textureRead)) {
        unavailable|=1u<<15;
        if (textureRead!=E_FAIL || tex) return textureRead;
    }
    IDirectDrawSurface7* ramp=Ramp(d);
    if (!ramp || FAILED(d->SetTexture(0,ramp))) {
        unavailable|=1u<<19; if (tex) tex->Release(); return E_FAIL;
    }
    for (int i=0;i<9;++i) if (!(unavailable & (1u<<i))) d->SetRenderState(rs[i],want[i]);
    for (int i=0;i<6;++i) if (!(unavailable & (1u<<(9+i)))) d->SetTextureStageState(i/4,ts[i],tw[i]);
    D3DMATRIX id={}, v=cam.View(), p=cam.Projection();
    id._11=id._22=id._33=id._44=1;
    d->SetTransform(D3DTRANSFORMSTATE_WORLD,&id); d->SetTransform(D3DTRANSFORMSTATE_VIEW,&v);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d,D3DTRANSFORMSTATE_PROJECTION,&p);
    const HRESULT hr=reinterpret_cast<IndexedFn>(OriginalTable[26])(d,D3DPT_TRIANGLELIST,D3DFVF_XYZ|D3DFVF_DIFFUSE|D3DFVF_TEX1,
        vertices.data(),DWORD(vertices.size()),indices.data(),DWORD(indices.size()),0);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD,&world); d->SetTransform(D3DTRANSFORMSTATE_VIEW,&view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d,D3DTRANSFORMSTATE_PROJECTION,&proj);
    d->SetTexture(0,tex); if (tex) tex->Release();
    for (int i=0;i<6;++i) if (!(unavailable & (1u<<(9+i)))) d->SetTextureStageState(i/4,ts[i],stage[i]);
    for (int i=0;i<9;++i) if (!(unavailable & (1u<<i))) d->SetRenderState(rs[i],old[i]);
    return hr;
}
static void EndOfWorld(IDirect3DDevice7* d) {
    if (!enabled || drawn==Frames || frame!=Frames || interior::Inside() || BWTourGameColour || bw_compare::Original()) return;
    const CpuCamera cam=CpuCamera::Read();
    if (!cam.valid) return;
    drawn=Frames;
    Build();
    const HRESULT hr=vertices.empty()?S_FALSE:Submit(d,cam);
    static int logged=0;
    if (LogFile && (Frames%120==0 || (logged<5 && !vertices.empty()))) {
        ++logged;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile,"{\"event\":\"ground-cover\",\"frame\":%ld,\"camera\":%ld,\"pages\":%lu,\"misses\":%lu,\"sites\":%zu,\"boxes\":%zu,\"kinds\":[%d,%d,%d,%d,%d,%d,%d],\"verts\":%zu,\"tris\":%zu,\"unavailable\":\"%08lx\",\"textureRead\":\"%08lx\",\"trees\":%zu,\"hr\":\"%08lx\"}\n",
            Frames,bw_capture::CameraFrameNow(),reads,misses,sites.size(),fitted.size(),counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],counts[6],
            vertices.size(),indices.size()/3,unavailable,DWORD(textureRead),treeCount,DWORD(hr));
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace ground_cover
