// Big forests beyond the game's own range, with the real ForestTrees.inc and DistantTrees.inc on
// synthetic game memory and a device that only records. No game process and no Direct3D.
#define DIRECT3D_VERSION 0x0700
#include <windows.h>
#include <d3d.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct CpuCamera {
    float r[9] = {1,0,0,0,1,0,0,0,1}, t[3] = {}, inv[9] = {1,0,0,0,1,0,0,0,1};
    float cotX = 1, cotY = 1;
    bool valid = true;
    static const CpuCamera& Read() { static CpuCamera none; return none; }
    D3DMATRIX View() const { return {}; }
    D3DMATRIX Projection() const { return {}; }
};
using TransformFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*, D3DTRANSFORMSTATETYPE, D3DMATRIX*);
using IndexedFn = HRESULT (STDMETHODCALLTYPE*)(IDirect3DDevice7*, D3DPRIMITIVETYPE, DWORD, void*, DWORD, WORD*, DWORD, DWORD);
static void* OriginalTable[49] = {};
static FILE* LogFile = nullptr;
static SRWLOCK LogLock = SRWLOCK_INIT;
static LONG Frames = 0;
static bool DumpNow = false;
namespace bw_capture { static LONG CameraFrameNow() { return Frames; } }
namespace perf_sections { static void NoteForest(LONG, LONG) {} }
static float landHeight = 10.f;
namespace terrain_mesh { static float DrawnHeight(float, float) { return landHeight; } }
typedef unsigned long long XXH64_hash_t;
static XXH64_hash_t XXH3_64bits(const void*, size_t) { return 0; }
static XXH64_hash_t XXH3_64bits_withSeed(const void*, size_t, XXH64_hash_t) { return 0; }
static XXH64_hash_t XXH64(const void*, size_t, XXH64_hash_t) { return 0; }
static unsigned char memory[0x1000000] = {};
static bool SafeCopy(void* dst, const void* addr, size_t bytes) {
    const auto a = reinterpret_cast<uintptr_t>(addr);
    if (a > sizeof(memory) || bytes > sizeof(memory) - a) return false;
    memcpy(dst, memory + a, bytes); return true;
}
static void Put(DWORD at, DWORD value) { memcpy(memory + at, &value, 4); }
static void Real(DWORD at, float value) { memcpy(memory + at, &value, 4); }
#pragma warning(push)
#pragma warning(disable: 4505)   // the parts that read the game's files are not called here
#include "../../src/render-bridge/asi-build-v1/ForestTrees.inc"

struct Drawn {
    float x, y, z, scale, c; const void* model;
    bool operator<(const Drawn& o) const { return std::tie(x, z, model) < std::tie(o.x, o.z, o.model); }
};
static std::vector<Drawn> drawn;
struct Recorder : IDirect3DDevice7 {
    D3DMATRIX world = {}; DWORD tint = D3DTA_DIFFUSE;
    #define NO(name, ...) STDMETHODIMP name(__VA_ARGS__) override { return S_OK; }
    NO(QueryInterface, REFIID, void**) STDMETHODIMP_(ULONG) AddRef() override { return 1; } STDMETHODIMP_(ULONG) Release() override { return 1; }
    NO(GetCaps, LPD3DDEVICEDESC7) NO(EnumTextureFormats, LPD3DENUMPIXELFORMATSCALLBACK, LPVOID) NO(BeginScene) NO(EndScene)
    NO(GetDirect3D, LPDIRECT3D7*) NO(SetRenderTarget, LPDIRECTDRAWSURFACE7, DWORD) NO(GetRenderTarget, LPDIRECTDRAWSURFACE7*)
    NO(Clear, DWORD, LPD3DRECT, DWORD, D3DCOLOR, D3DVALUE, DWORD)
    STDMETHODIMP SetTransform(D3DTRANSFORMSTATETYPE kind, LPD3DMATRIX m) override { if (kind == D3DTRANSFORMSTATE_WORLD) world = *m; return S_OK; }
    STDMETHODIMP GetTransform(D3DTRANSFORMSTATETYPE, LPD3DMATRIX m) override { *m = world; return S_OK; }
    NO(SetViewport, LPD3DVIEWPORT7) NO(MultiplyTransform, D3DTRANSFORMSTATETYPE, LPD3DMATRIX) NO(GetViewport, LPD3DVIEWPORT7)
    NO(SetMaterial, LPD3DMATERIAL7) NO(GetMaterial, LPD3DMATERIAL7) NO(SetLight, DWORD, LPD3DLIGHT7) NO(GetLight, DWORD, LPD3DLIGHT7)
    NO(SetRenderState, D3DRENDERSTATETYPE, DWORD)
    STDMETHODIMP GetRenderState(D3DRENDERSTATETYPE, LPDWORD v) override { *v = 0; return S_OK; }
    NO(BeginStateBlock) NO(EndStateBlock, LPDWORD) NO(PreLoad, LPDIRECTDRAWSURFACE7) NO(DrawPrimitive, D3DPRIMITIVETYPE, DWORD, LPVOID, DWORD, DWORD)
    NO(DrawIndexedPrimitive, D3DPRIMITIVETYPE, DWORD, LPVOID, DWORD, LPWORD, DWORD, DWORD) NO(SetClipStatus, LPD3DCLIPSTATUS) NO(GetClipStatus, LPD3DCLIPSTATUS)
    NO(DrawPrimitiveStrided, D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, DWORD)
    NO(DrawIndexedPrimitiveStrided, D3DPRIMITIVETYPE, DWORD, LPD3DDRAWPRIMITIVESTRIDEDDATA, DWORD, LPWORD, DWORD, DWORD)
    NO(DrawPrimitiveVB, D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER7, DWORD, DWORD, DWORD)
    NO(DrawIndexedPrimitiveVB, D3DPRIMITIVETYPE, LPDIRECT3DVERTEXBUFFER7, DWORD, DWORD, LPWORD, DWORD, DWORD)
    NO(ComputeSphereVisibility, LPD3DVECTOR, LPD3DVALUE, DWORD, DWORD, LPDWORD)
    STDMETHODIMP GetTexture(DWORD, LPDIRECTDRAWSURFACE7* s) override { *s = nullptr; return S_OK; }
    NO(SetTexture, DWORD, LPDIRECTDRAWSURFACE7)
    STDMETHODIMP GetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE k, LPDWORD v) override { *v = k == D3DTSS_COLORARG2 ? tint : 0; return S_OK; }
    NO(SetTextureStageState, DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) NO(ValidateDevice, LPDWORD) NO(ApplyStateBlock, DWORD) NO(CaptureStateBlock, DWORD)
    NO(DeleteStateBlock, DWORD) NO(CreateStateBlock, D3DSTATEBLOCKTYPE, LPDWORD) NO(Load, LPDIRECTDRAWSURFACE7, LPPOINT, LPDIRECTDRAWSURFACE7, LPRECT, DWORD)
    NO(LightEnable, DWORD, BOOL) NO(GetLightEnable, DWORD, BOOL*) NO(SetClipPlane, DWORD, D3DVALUE*) NO(GetClipPlane, DWORD, D3DVALUE*) NO(GetInfo, DWORD, LPVOID, DWORD)
    #undef NO
};
#pragma warning(pop)
static Recorder device;
static HRESULT STDMETHODCALLTYPE KeepProjection(IDirect3DDevice7*, D3DTRANSFORMSTATETYPE, D3DMATRIX*) { return S_OK; }
static HRESULT STDMETHODCALLTYPE Record(IDirect3DDevice7*, D3DPRIMITIVETYPE, DWORD, void* v, DWORD, WORD*, DWORD, DWORD) {
    const D3DMATRIX& w = device.world;
    drawn.push_back({w._41, w._42, w._43, w._22, w._11, v}); return S_OK;
}

using namespace forest_trees;
constexpr DWORD Blocks = 0x10000, Cells = 0x40000, Lists = 0x50000, ShellMesh = 0x100000, TreeMeshes = 0x120000, Actors = 0x200000, Bodies = 0x300000;
struct Object { DWORD actor, body, mesh; float x, z; bool forest; std::vector<int> blocks; };
static std::vector<Object> objects;
static float eyeY = 60.f;
static DWORD BlockAt(int i) { return Blocks + 0xa00 * i; }
static int BlockOf(float x, float z) { return (int(x / 160) % 8) * 8 + int(z / 160) % 8; }

static Object& Add(bool forest, float x, float z, DWORD mesh, float scale = 1.f, float turn = 0.f) {
    const DWORD n = DWORD(objects.size());
    Object o = {Actors + 0x100 * n, Bodies + 0x100 * n, mesh, x, z, forest, {}};
    Put(o.actor, forest ? 0x008c5904 : 0x008e92f4);
    Put(o.actor + 20, DWORD(x * 6553.6f)); Put(o.actor + 24, DWORD(z * 6553.6f)); Put(o.actor + 64, o.body);
    Put(o.body, forest ? 0x009a2e34 : 0x009a2974); Put(o.body + 124, mesh);
    const float c = std::cos(turn) * scale, s = std::sin(turn) * scale;
    Real(o.body + 20, c); Real(o.body + 28, -s); Real(o.body + 36, scale); Real(o.body + 44, s); Real(o.body + 52, c);
    Real(o.body + 56, x); Real(o.body + 60, landHeight); Real(o.body + 64, z);
    // As the game: on the list of every block under it, once for each map cell there (so more than once).
    if (forest) { for (float dx : {-60.f, 0.f, 60.f}) for (float dz : {-60.f, 0.f, 60.f}) o.blocks.push_back(BlockOf(x + dx, z + dz)); }
    else o.blocks.push_back(BlockOf(x, z));
    objects.push_back(o); return objects.back();
}
static void Clear() {
    objects.clear(); memset(memory + Actors, 0, 0x200000); ResetForLand(); drawn.clear();
}
// One frame as the game makes it: the block chain by distance, the object list, its own draws, then EndScene.
static float eye[3];
static bool nativeRoute = true, leftList = false;
static bool seaLevel = true;       // the game measures to the block's centre at height 0, else at half the block's height
static std::set<int> outOfView;      // blocks out of view: not in the game's chain, their distance not kept up
static float Distance(const Object& o) {
    float best = 1e9f;
    for (int b : o.blocks) if (!outOfView.count(b)) { float d; memcpy(&d, memory + BlockAt(b) + 0x9bc, 4); best = (std::min)(best, d); }
    return best;
}
static void Frame(float x, float z) {
    drawn.clear(); ++Frames;
    eye[0] = x; eye[1] = eyeY; eye[2] = z;
    CpuCamera cpu; for (int k = 0; k < 3; ++k) cpu.t[k] = -eye[k];
    std::vector<std::pair<float, int>> order;
    for (int i = 0; i < 64; ++i) {
        const float bx = 80.f + 160.f * (i / 8), bz = 80.f + 160.f * (i % 8);
        const int height = 40 + 37 * i % 300; const float by = seaLevel ? 0.f : float(height) * .67f * .5f;
        Put(BlockAt(i) + 0x924, height);
        order.push_back({std::sqrt((bx-x)*(bx-x) + (bz-z)*(bz-z) + (by-eyeY)*(by-eyeY)), i});
    }
    Put(0xe9cd70, 65); Put(0xe9cd8c, seaLevel); for (int k = 0; k < 3; ++k) Real(0xea1db8 + 4 * k, eye[k]);
    for (int i = 0; i < 64; ++i) {
        Put(0xe9c568 + 4 * i, BlockAt(i)); Real(BlockAt(i) + 0x90c, 160.f * (i / 8)); Real(BlockAt(i) + 0x910, 160.f * (i % 8));
        Put(BlockAt(i) + 0x914, i / 8); Put(BlockAt(i) + 0x918, i % 8);
    }
    order.erase(std::remove_if(order.begin(), order.end(), [](const std::pair<float, int>& b) { return outOfView.count(b.second) != 0; }), order.end());
    for (int i : outOfView) Real(BlockAt(i) + 0x9bc, 123.f);
    std::sort(order.begin(), order.end());
    Put(0xfa92d8, BlockAt(order[0].second));
    for (size_t k = 0; k < order.size(); ++k) {
        const DWORD b = BlockAt(order[k].second); const int i = order[k].second;
        Real(b + 0x9bc, order[k].first); Put(b + 0x9b8, k + 1 < order.size() ? BlockAt(order[k + 1].second) : 0);
        Put(b + 0x914, i / 8); Put(b + 0x918, i % 8); Put(0xd189d8 + 4 * (32 * (i / 8) + i % 8), Cells + 16 * i);
        DWORD n = 0;
        for (const Object& o : objects) for (int on : o.blocks) if (on == i) Put(Lists + 0x2000 * i + 4 * n++, o.actor);
        assert(n < 2048);
        Put(Cells + 16 * i, n); Put(Cells + 16 * i + 8, Lists + 0x2000 * i);
    }
    NoteOutdoorCamera(&device, cpu);
    for (const Object& o : objects) {
        const bool on = Distance(o) < 700.f && !(memory[o.actor + 10] & 1);
        DWORD flags; memcpy(&flags, memory + o.actor + 36, 4);
        Put(o.actor + 36, on ? flags | 0x100 : flags & ~0x100u);
        if (!on || !o.forest || !nativeRoute) continue;
        Put(0xea1ae8, o.body);
        D3DMATRIX w = {}; for (int r = 0; r < 4; ++r) memcpy(&w._11 + 4 * r, memory + o.body + 20 + 12 * r, 12);
        w._44 = 1; w._41 += 1e-3f * std::sin(x + z); w._43 -= 1e-3f * std::cos(z);      // the camera's rounding
        for (DWORD p = 0; p < 3; ++p) { HRESULT result = E_FAIL; const bool hidden = Handle(&device, ShellMesh + 0x100 + 0x40 * p, ShellMesh + 0x40, w, cpu, result); assert(hidden); }
    }
    if (leftList) for (const Object& o : objects) Put(o.actor + 36, 0);
    FinishOutdoorTrees(&device);
    // No tree twice, however the two routes meet.
    std::set<std::pair<float, float>> places;
    for (const Drawn& d : drawn) assert(places.insert({d.x, d.z}).second);
}
static std::vector<Drawn> Sorted() { auto v = drawn; std::sort(v.begin(), v.end()); return v; }
static void Same(const std::vector<Drawn>& a, const std::vector<Drawn>& b) {
    assert(a.size() == b.size() && !a.empty());
    for (size_t i = 0; i < a.size(); ++i)
        assert(a[i].x == b[i].x && a[i].y == b[i].y && a[i].z == b[i].z && a[i].model == b[i].model && a[i].c / a[i].scale == b[i].c / b[i].scale &&
            std::abs(a[i].scale - b[i].scale) < .002f);
}
static float Total() { float s = 0; for (const Drawn& d : drawn) s += d.scale; return s; }

int main() {
    OriginalTable[11] = reinterpret_cast<void*>(KeepProjection); OriginalTable[26] = reinterpret_cast<void*>(Record);
    Real(0xc37200, 700); Put(0xd20198, 900); Real(0x8d060c, 80); Real(0xc3720c, .67f); Real(0x8aa3b4, .5f);
    // Four tree models, each a far card of its own, in the game's memory and as donors.
    const char* names[4] = {"T_CONIFER_A", "T_PINE", "T_OAK", "T_PALM"};
    for (DWORD k = 0; k < 4; ++k) {
        const DWORD m = TreeMeshes + 0x1000 * k;
        Put(m + 12, 1); Put(m + 16, m + 32); Put(m + 32, m + 48); Put(m + 48, 0x80000800); Put(m + 52, 1); Put(m + 56, m + 64); Put(m + 64, m + 80);
        Put(m + 96, 4); Put(m + 100, m + 256); Put(m + 104, 2); Put(m + 108, m + 512);
        for (DWORD v = 0; v < 4; ++v) { Real(m + 256 + 32 * v, v & 1 ? 4.f : -4.f); Real(m + 260 + 32 * v, v & 2 ? 12.f : 0.f); Real(m + 268 + 32 * v, float(k)); }
        const WORD ib[6] = {0, 1, 2, 1, 3, 2}; memcpy(memory + m + 512, ib, 12);
        Donor d; d.label = names[k]; d.family = Family(d.label); d.fallback = k < 2;
        Prim q; q.verts = 4; q.tris = 2; q.sig = Sig(memory + m + 256, 32, 4, ib, 2, 12); q.vb.resize(112); q.ib.assign(ib, ib + 6);
        d.farLevel.prims.push_back(q); donors.push_back(d);
    }
    // One forest model: a submesh of three stacked domes 130 wide.
    Put(ShellMesh + 12, 1); Put(ShellMesh + 16, ShellMesh + 32); Put(ShellMesh + 32, ShellMesh + 0x40);
    Put(ShellMesh + 0x40, 0xe0000000); Put(ShellMesh + 0x44, 3); Put(ShellMesh + 0x48, ShellMesh + 0x60);
    for (DWORD p = 0; p < 3; ++p) {
        const DWORD h = ShellMesh + 0x100 + 0x40 * p, vb = ShellMesh + 0x1000 * (p + 1), ib = vb + 0x800; const float wide = 45.f + 10.f * p;
        Put(ShellMesh + 0x60 + 4 * p, h); Put(h + 4, 0x100); Put(h + 8, 77); Put(h + 16, 17); Put(h + 20, vb); Put(h + 24, 16); Put(h + 28, ib);
        Real(vb + 4, 14.f);
        for (DWORD v = 0; v < 16; ++v) {
            Real(vb + 32 * (v + 1), wide * std::cos(v * .3926991f)); Real(vb + 32 * (v + 1) + 4, 5.f); Real(vb + 32 * (v + 1) + 8, wide * std::sin(v * .3926991f));
            const WORD t[3] = {0, WORD(v + 1), WORD((v + 1) % 16 + 1)}; memcpy(memory + ib + 6 * v, t, 6);
        }
    }
    // The development build's settings.
    enabled = kinds = thinSmooth = distantForests = true; distantRange = 240; placement = 1; spacing = 7; thinDistance = 350; thinStart = 400;
    thinFloor = .35f; thinGrow = .55f; thinHysteresis = 20; thinPriority = .2f; midDistance = 200; midHysteresis = 12;

    // Out across 700 and back: the same trees on both sides, and nothing lost, added or doubled on the way.
    // The block of the forest's centre is at z 1040; the nearest one under it at 880.
    const Object forest = Add(true, 720.f, 1010.f, ShellMesh, .95f, .7f);
    constexpr float Line = 880.f; const float cross = Line - std::sqrt(700.f * 700.f - eyeY * eyeY);
    std::vector<std::vector<Drawn>> out;
    std::vector<Drawn> inside;
    for (int k = -80; k <= 520; ++k) {
        Frame(720.f, cross - .5f * k - .01f);
        if (Distance(forest) < 700.f) { inside = Sorted(); out.clear(); continue; }
        if (out.empty()) Same(inside, Sorted());
        out.push_back(Sorted());
        if (out.size() > 1) assert(out.back().size() <= out[out.size() - 2].size());
        if (Distance(forest) >= 940.f) assert(drawn.empty());
    }
    assert(inside.size() > 60 && out.front().size() == inside.size() && out.back().empty());
    // It thins tree by tree: no more than a few leave in half a unit.
    for (size_t k = 1; k < out.size(); ++k) assert(out[k - 1].size() - out[k].size() <= 4);
    size_t at = out.size();
    for (int k = 520; k >= -80; --k) {
        Frame(720.f, cross - .5f * k - .01f);
        if (Distance(forest) >= 700.f) { if (!out[--at].empty()) Same(out[at], Sorted()); else assert(drawn.empty()); }
        else { if (at == 0) { Same(inside, Sorted()); at = 1; } }
    }
    assert(cache.size() == 1);
    // It goes on in the order thinning began: those it would keep longest stay longest.
    const std::vector<Drawn>& half = out[out.size() / 2]; float stay = 0, go = 0; size_t stayed = 0, gone = 0;
    for (const Tree& t : cache.begin()->second.trees) {
        auto in = [&](const std::vector<Drawn>& v) { return std::any_of(v.begin(), v.end(), [&](const Drawn& d) { return d.x == t.x && d.z == t.z; }); };
        if (in(half)) { stay += t.thinRank; ++stayed; } else if (in(inside)) { go += t.thinRank; ++gone; }
    }
    assert(stayed > 10 && gone > 10 && stay / float(stayed) < .6f * go / float(gone));
    // Nothing nearer than 700 at all, so the game's list is empty: the forest stays.
    Put(0xd20198, 0); Frame(720.f, cross - 10.f); assert(drawn.size() == inside.size()); Put(0xd20198, 900);
    // Its nearest block (z 880) leaves the view: not one tree changes, though the next block is much farther.
    const int nearBlock = BlockOf(720.f, 950.f); assert(nearBlock != BlockOf(720.f, 1010.f));
    for (int level = 0; level < 2; ++level) for (float back : {10.f, 90.f, 150.f}) {
        seaLevel = level == 0;
        Frame(720.f, cross - back); const auto all = Sorted(); assert(all.size() > 5);
        outOfView.insert(BlockOf(660.f, 950.f)); outOfView.insert(nearBlock); outOfView.insert(BlockOf(780.f, 950.f)); outOfView.insert(BlockOf(800.f, 950.f));
        Frame(720.f, cross - back); Same(all, Sorted());
        Real(0x8d060c, -150.f);         // the sum does not give the game's value (blocks seem nearer): go by the game's
        Frame(720.f, cross - back); assert(drawn.size() < all.size());
        Real(0x8d060c, 80.f); outOfView.clear(); seaLevel = true;
    }
    // The game drops it earlier then, with its nearest block still within 700: no hole.
    Frame(720.f, cross + 60.f); const auto before = Sorted(); assert(Distance(forest) < 700.f && before.size() > 60);
    for (float x : {660.f, 720.f, 780.f}) outOfView.insert(BlockOf(x, 950.f));
    Frame(720.f, cross + 60.f); assert(Distance(forest) > 700.f); Same(before, Sorted()); outOfView.clear();
    // Drawn by the game this frame though already off its list: not a second time (Frame checks every place).
    leftList = true; Frame(720.f, cross + 10.f); assert(drawn.size() == inside.size()); leftList = false;
    // The game's list can lag on the way back: the forest is off it a little inside 700.
    nativeRoute = false; Frame(720.f, cross + 20.f); assert(drawn.empty()); nativeRoute = true;      // on the list, view test failed: the game's business
    distantForests = false; Frame(720.f, cross - 10.f); assert(drawn.empty());                       // the setting off: gone at 700
    Frame(720.f, cross + 10.f); assert(!drawn.empty());
    distantForests = true; distantRange = 0; Frame(720.f, cross - 10.f); assert(drawn.empty()); distantRange = 240;

    // Never drawn since the land was loaded, camera far away, palms on the map around it but none drawn yet:
    // the forest appears by itself, with those palms' model, and keeps its trees all the way in.
    Clear();
    const Object far1 = Add(true, 720.f, 1010.f, ShellMesh, .95f, .7f);
    for (int k = 0; k < 8; ++k) Add(false, 660.f + 15.f * k, 1100.f, TreeMeshes + 0x3000);
    Frame(720.f, cross - 60.f);
    auto palms = [](const std::vector<Drawn>& v) { return size_t(std::count_if(v.begin(), v.end(), [](const Drawn& d) { return d.model == donors[3].farLevel.prims[0].vb.data(); })); };
    assert(drawn.size() > 30 && palms(drawn) == drawn.size() && cache.size() == 1 && !cache.begin()->second.onFallback);
    std::vector<Drawn> last;
    for (int k = 120; k >= -10; --k) {
        Frame(720.f, cross - .5f * k - .01f);
        std::vector<Drawn> trees; for (const Drawn& d : drawn) if (d.z != 1100.f) trees.push_back(d);
        std::sort(trees.begin(), trees.end());
        assert(palms(trees) == trees.size() && trees.size() >= last.size());
        if (Distance(far1) < 700.f) Same(last, trees);
        last = trees;
    }
    assert(cache.size() == 1);

    // What is no longer on the map, deleted, another object or unreadable is not drawn, cache or not.
    const float z = cross - 10.f;
    auto count = [&] { Frame(720.f, z); size_t n = 0; for (const Drawn& d : drawn) n += d.z != 1100.f; return n; };
    const size_t whole = count(); assert(whole > 60);
    Put(far1.actor + 8, 0x10000); assert(count() == 0); Put(far1.actor + 8, 0);
    Put(far1.actor, 0x008c5905); assert(count() == 0); Put(far1.actor, 0x008c5904);
    Put(far1.actor + 64, 0); assert(count() == 0); Put(far1.actor + 64, 0xfffffff0); assert(count() == 0); Put(far1.actor + 64, far1.body);
    Put(far1.body, 0x009a2974); assert(count() == 0); Put(far1.body, 0x009a2e34);
    Put(far1.body + 8, 0x10); assert(count() == 0); Put(far1.body + 8, 0);              // hidden by the game
    Real(far1.body + 56, 760.f); assert(count() == 0); Real(far1.body + 56, 720.f);     // body and place disagree
    Real(far1.body + 40, NAN); assert(count() == 0); Real(far1.body + 40, 0.f);
    assert(count() == whole);
    const auto keep = objects; objects.erase(objects.begin()); assert(count() == 0); objects = keep;
    // Fire, as for a single tree: smaller as it heats up, gone once alight, back if it is saved.
    constexpr DWORD fire = 0x70000, info = 0x70100;
    Put(fire, 0x009996d4); Put(fire + 0x1c, far1.actor); Real(info + 0xb4, 100); Put(far1.actor + 40, info); Put(far1.actor + 68, fire);
    Real(fire + 0x14, 25); assert(count() == whole); const float cool = Total();
    Real(fire + 0x14, 75); assert(count() == whole && Total() < .8f * cool);
    Real(fire + 0x14, 120); assert(count() == 0);
    Put(far1.actor + 68, 0); assert(count() == whole && std::abs(Total() - cool) < .1f);

    // Unreadable or other models of a forest never drawn before.
    for (DWORD bad : {DWORD(0xfffffff0), DWORD(0x9000), DWORD(ShellMesh + 4), DWORD(TreeMeshes)}) {
        cache.clear(); shellOf.clear(); Put(far1.body + 124, bad); assert(count() == 0);
    }
    Put(far1.body + 124, ShellMesh); shellOf.clear();
    for (DWORD field : {DWORD(0x114), DWORD(0x19c)}) {      // a dome's vertices, the widest one's indices
        DWORD good; memcpy(&good, memory + ShellMesh + field, 4);
        cache.clear(); shellOf.clear(); Put(ShellMesh + field, 0xfffffffe); assert(count() == 0);
        shellOf.clear(); Put(ShellMesh + field, good); assert(count() == whole);
    }
    // The ground is not read yet: nothing now, the forest as soon as it is.
    cache.clear(); landHeight = NAN; assert(count() == 0); landHeight = 10.f; assert(count() == whole);

    // One that can never be built does not hold up another behind it.
    constexpr DWORD Broken = ShellMesh + 0x8000;
    memcpy(memory + Broken, memory + ShellMesh, 0x200);
    Put(Broken + 16, Broken + 32); Put(Broken + 32, Broken + 0x40); Put(Broken + 0x48, Broken + 0x60);
    for (DWORD p = 0; p < 3; ++p) Put(Broken + 0x60 + 4 * p, Broken + 0x100 + 0x40 * p);
    Put(Broken + 0x19c, 0xfffffffe);
    Clear();
    Add(true, 720.f, 1010.f, Broken); Add(true, 560.f, 1010.f, ShellMesh);
    for (int k = 0; k < 3; ++k) Frame(720.f, z);
    assert(drawn.size() > 60);
    for (const Drawn& d : drawn) assert(std::abs(d.x - 560.f) < 70.f);

    // Another land: the old forest is gone from the map; the same address may hold a new one elsewhere.
    Clear();
    Add(true, 560.f, 1010.f, ShellMesh, 1.f, 0.f);
    Frame(560.f, z); assert(drawn.size() > 60);
    for (const Drawn& d : drawn) assert(std::abs(d.x - 560.f) < 70.f);
    assert(cache.size() == 1);
    for (Donor& d : donors) assert(d.seenAt.empty());

    // Too many at once: seven forests just past the line, and 280 single trees. Each kind keeps to its own places,
    // and the forests, equally far, give up the same share.
    Clear(); eyeY = 60.f;
    for (int k = 0; k < 7; ++k) Add(true, 90.f + 160.f * k, 1050.f, ShellMesh, 1.f, .3f * k);
    for (int k = 0; k < 280; ++k) Add(false, 500.f + 1.f * k, 1130.f + float(k % 3), TreeMeshes);
    float far2 = 0;
    for (float back = 0; back < 400.f; back += 5.f) { Frame(570.f, 340.f - back); bool all = true; for (int k = 0; k < 7; ++k) all = all && Distance(objects[k]) >= 700.f; if (all) { far2 = 340.f - back; break; } }
    for (int k = 0; k < 8; ++k) Frame(570.f, far2);          // one forest is prepared each frame
    size_t per[7] = {}, single = 0, forestTrees = 0;
    for (const Drawn& d : drawn) if (d.z >= 1130.f && d.model == donors[0].farLevel.prims[0].vb.data() && d.scale <= 1.f && d.c == d.scale) ++single; else { ++forestTrees; ++per[(std::min)(6, int(d.x / 160.f))]; }
    printf("crowded: %zu forest trees, %zu single trees, per forest %zu %zu %zu %zu %zu %zu %zu\n", forestTrees, single, per[0], per[1], per[2], per[3], per[4], per[5], per[6]);
    assert(forestTrees <= forestBudget && forestTrees > 200 && single <= distant::Budget);
    assert(per[2] > 0 && per[3] > 0 && per[4] > 0);
    // [forest] distant_forest_trees: more places, more trees.
    forestBudget = 500; Frame(570.f, far2); assert(drawn.size() > forestTrees + single); forestBudget = 320;

    // A model takes its states from the game's own draw of such a tree, but not that one tree's tint.
    for (int on = 0; on < 2; ++on) {
        const DWORD m = TreeMeshes + 0x1000; Prim& q = donors[1].farLevel.prims[0];
        distantForests = on != 0; q.seen = false; q.ts[2] = D3DTA_DIFFUSE; q.rs[8] = 0xffffffffu; device.tint = D3DTA_TFACTOR; primSig.clear();
        Observe(&device, m + 80, memory + m + 256, 4, reinterpret_cast<const WORD*>(memory + m + 512), 2, nullptr, 28, 0);
        assert(q.seen && q.ts[2] == DWORD(on ? D3DTA_DIFFUSE : D3DTA_TFACTOR) && q.rs[8] == (on ? 0xffffffffu : 0u));
    }

    // Damaged lists.
    Put(0xd189d8 + 4 * (32 * 3 + 5), 0xfffffff0);
    distant::Draw(&device, {}); Put(0xfa92d8, 0xfffffff0); distant::Draw(&device, {});
    puts("Distant forests: handover, taper, far start, removal, fire, memory guards, land change and budget passed");
}
