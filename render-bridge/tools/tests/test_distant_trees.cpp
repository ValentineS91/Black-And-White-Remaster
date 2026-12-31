// Synthetic game memory. No game process, real memory reads, or D3D device.
#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <unordered_map>
#include <vector>
struct IDirect3DDevice7 {};
struct CpuCamera {
    float r[9] = {1,0,0,0,1,0,0,0,1}, t[3] = {};
    float cotX = 1, cotY = 1;
};
struct Prim { unsigned sig = 1; };
struct Level {
    std::vector<Prim> prims = {Prim{}};
    bool Ready() const { return true; }
};
struct Donor { int family = 1; Level farLevel; };
struct DrawItem { const Level* level; float x, y, z, scale, c, s; };
static std::vector<Donor> donors(1);
static std::unordered_map<DWORD, int> distantModels;
static std::vector<DrawItem> drawn;
static bool enabled = true, hideOnly = false, distantTrace = false, DumpNow = false, distantForests = false;
static unsigned forestBudget = 320;
static FILE* LogFile = nullptr;
static SRWLOCK LogLock = SRWLOCK_INIT;
static LONG Frames = 0;
static float distantRange = 240, viewMargin = 30;
namespace bw_capture { static LONG CameraFrameNow() { return Frames; } }
static unsigned Sig(const unsigned char*, int, int, const WORD*, int, int) { return 1; }
static float Hash(int i, int, int) { return float(i % 1000) / 1000.f; }
static bool EmitTrees(IDirect3DDevice7*, const CpuCamera&, const std::vector<DrawItem>&, const std::vector<DrawItem>& items) {
    drawn.insert(drawn.end(), items.begin(), items.end()); return true;
}
static unsigned char memory[0x1000000] = {};
static bool SafeCopy(void* dst, const void* addr, size_t bytes) {
    const auto a = reinterpret_cast<uintptr_t>(addr);
    if (a > sizeof(memory) || bytes > sizeof(memory)-a) return false;
    memcpy(dst, memory + a, bytes); return true;
}
static void Put(DWORD at, DWORD value) { memcpy(memory + at, &value, 4); }
static void Real(DWORD at, float value) { memcpy(memory + at, &value, 4); }
#include "../../src/render-bridge/asi-build-v1/DistantTrees.inc"
// Big forests need the rest of ForestTrees.inc: see test_distant_forests.cpp.
static void distant::ConsiderForest(const CpuCamera&, DWORD, const DWORD*, float, std::vector<Candidate>&) {}

static void Frame(float travel = 0.f) { drawn.clear(); ++Frames; CpuCamera view; view.t[2] = travel; DrawDistantTrees(nullptr, view); }
int main() {
    constexpr DWORD block = 0x10000, cell = 0x20000, list = 0x30000, actor = 0x40000, body = 0x50000;
    constexpr DWORD mesh = 0x60000;
    Put(0xfa92d8, block); Real(0xc37200, 700); Put(0xd20198, 900);
    Real(block + 0x9bc, 701); Put(block + 0x918, 4); Put(0xd189d8 + 16, cell);
    Put(cell, 1); Put(cell + 8, list);
    Put(mesh + 12, 1); Put(mesh + 16, mesh + 32); Put(mesh + 32, mesh + 48);
    Put(mesh + 48, 0x80000800); Put(mesh + 52, 1); Put(mesh + 56, mesh + 64); Put(mesh + 64, mesh + 80);
    Put(mesh + 96, 4); Put(mesh + 100, mesh + 200); Put(mesh + 104, 2); Put(mesh + 108, mesh + 400);
    for (DWORD i = 0; i < 280; ++i) {
        const DWORD a = actor + 128*i, b = body + 160*i, x = 65536 + 3072*i;
        Put(list+i*4, a); Put(a, 0x008e92f4); Put(a+20, x); Put(a+24, 70*65536); Put(a+64, b);
        Put(b, 0x009a2974); Real(b+20, 1); Real(b+36, 1); Real(b+52, 1);
        Real(b+56, float(x)/6553.6f); Real(b+64, 700); Put(b+124, mesh);
    }
    Frame(); assert(drawn.size() == 1 && drawn.front().scale == 1.f);
    DrawDistantTrees(nullptr, {}); assert(drawn.size() == 1); // one submission per frame
    Put(actor+36, 0x100); Frame(); assert(drawn.empty()); // native owner
    // The game refreshes its selected bit between landscape and EndScene.
    IDirect3DDevice7 dev, mirror;
    ++Frames; NoteOutdoorCamera(&dev, {}); Put(actor+36, 0);
    FinishOutdoorTrees(&mirror); assert(drawn.empty());
    FinishOutdoorTrees(&dev); FinishOutdoorTrees(&dev); assert(drawn.size() == 1);
    drawn.clear(); ++Frames; NoteOutdoorCamera(&dev, {}); Put(actor+36, 0x100);
    FinishOutdoorTrees(&dev); assert(drawn.empty()); // already back in native draw
    ++Frames; Put(actor+36, 0); FinishOutdoorTrees(&dev); assert(drawn.empty()); // stale view
    Put(actor+36, 0); Put(actor+8, 0x10000); Frame(); assert(drawn.empty()); // deletion
    Put(actor+8, 0); Real(body+56, 30.f); Frame(); assert(drawn.empty()); // picked up
    Real(body+56, 10.f); Put(body+124, mesh + 1000); Frame(); assert(drawn.empty()); // changed model
    Put(body+124, mesh); Put(cell, 0); Frame(); assert(drawn.empty()); // felled
    Put(cell, 1); Real(block+0x9bc, 690.f); Frame(); assert(drawn.size() == 1); // returning, list lag
    Real(block+0x9bc, 640.f); Frame(); assert(drawn.empty());
    Real(block+0x9bc, 701.f); Put(0xd20198, 2999); Frame(); assert(drawn.empty());
    Put(0xd20198, 900); distantRange = 0; Frame(); assert(drawn.empty());
    distantRange = 240; Put(cell, 280); Frame(); assert(drawn.size() <= distant::Budget && drawn.size() >= 100);
    std::vector<float> forward;
    for (int d = 700; d <= 940; ++d) {
        Real(block+0x9bc, float(d)); Frame(float(d-700)); assert(drawn.size() <= distant::Budget);
        float sum = 0; for (auto item : drawn) sum += item.scale;
        if (!forward.empty()) assert(sum <= forward.back() + .01f);
        forward.push_back(sum);
    }
    assert(forward.back() == 0);
    for (int d = 940; d >= 700; --d) {
        Real(block+0x9bc, float(d)); Frame(float(d-700));
        float sum = 0; for (auto item : drawn) sum += item.scale;
        assert(std::abs(sum - forward[d-700]) < .01f);
    }
    // A forest miracle's tree is drawn too; one uprooted (dead) or felled is not.
    Put(cell, 1); Real(block + 0x9bc, 701.f);
    Put(actor, 0x0092ca30); Frame(); assert(drawn.size() == 1);
    Put(actor, 0x008d6064); Frame(); assert(drawn.empty());
    Put(actor, 0x008d697c); Frame(); assert(drawn.empty());
    Put(actor, 0x008e92f4); Frame(); assert(drawn.size() == 1);
    // Fire: the game's own flames stop at 700, so a tree alight or scorched must
    // not look healthy beyond it. It shrinks while heating and returns if saved.
    {
        constexpr DWORD fire = 0x70000, info = 0x70100;
        Put(fire, 0x009996d4); Put(fire + 0x1c, actor); Real(info + 0xb4, 100);
        Put(actor + 40, info); Put(actor + 68, fire);
        Real(fire + 0x14, 25); Frame(); assert(drawn.size() == 1 && drawn.front().scale == 1.f);
        Real(fire + 0x14, 75); Frame(); assert(drawn.size() == 1 && std::abs(drawn.front().scale - .5f) < .01f);
        Real(fire + 0x14, 100); Frame(); assert(drawn.empty());
        Real(fire + 0x14, 25); Real(fire + 0x34, 1); Frame(); assert(drawn.empty());   // out, still black
        Real(fire + 0x34, 0); Frame(); assert(drawn.size() == 1);
        Put(fire + 0x1c, actor + 128); Frame(); assert(drawn.empty());                 // another object's fire
        Put(actor + 68, 0xfffffff0); Frame(); assert(drawn.empty());                   // unreadable
        Put(actor + 68, 0); Frame(); assert(drawn.size() == 1 && drawn.front().scale == 1.f);
    }
    // A crowded crossing, as on Land 3: 100 and 90 trees already released, then a
    // stand of 170 leaves the game's list in one frame. All 170 must stay.
    {
        constexpr DWORD blocks[3] = {block, 0x11000, 0x12000}, cells[3] = {cell, 0x21000, 0x22000};
        const DWORD count[3] = {170, 90, 100}; const float apart[3] = {0.f, 25.f, 60.f};
        DWORD i = 0;
        for (int k = 0; k < 3; ++k) {
            Put(blocks[k] + 0x9b8, k < 2 ? blocks[k+1] : 0); Put(blocks[k] + 0x918, 4 + k);
            Put(0xd189d8 + 4*(4 + k), cells[k]); Put(cells[k], count[k]); Put(cells[k] + 8, list + 0x1000*k);
            for (DWORD j = 0; j < count[k]; ++j, ++i) {
                const DWORD a = 0x80000 + 128*i, b = 0xa0000 + 160*i, x = 65536 + 2900*i, z = (70 + 16*k)*65536;
                Put(list + 0x1000*k + j*4, a); Put(a, 0x008e92f4); Put(a+20, x); Put(a+24, z); Put(a+64, b);
                Put(b, 0x009a2974); Real(b+20, 1); Real(b+36, 1); Real(b+52, 1);
                Real(b+56, float(x)/6553.6f); Real(b+64, float(z)/6553.6f); Put(b+124, mesh);
            }
        }
        size_t before = 0;
        for (int d = 600; d <= 760; ++d) {
            const bool game = d < 700;   // bit 8: still drawn by the game
            for (int k = 0; k < 3; ++k) Real(blocks[k] + 0x9bc, float(d) + apart[k]);
            for (DWORD j = 0; j < count[0]; ++j) Put(0x80000 + 128*j + 36, game ? 0x100 : 0);
            Frame(float(d - 700)); assert(drawn.size() <= distant::Budget);
            size_t stand = 0, whole = 0;
            for (const auto& t : drawn) if (t.z < 750.f) { ++stand; whole += t.scale > .95f; }
            assert(!game || stand == 0);                        // never doubled
            if (d == 700) assert(stand == 170 && whole == 170); // none lost at the crossing
            if (d == 699) before = drawn.size();
        }
        assert(before > 0 && before <= distant::Budget - 170);  // the others made room first
        Put(block + 0x9b8, 0); Put(cell + 8, list); Real(block + 0x9bc, 701.f);
    }
    Put(cell, 3000); Frame(); assert(drawn.empty());
    Put(cell, 1); Put(cell+8, 0xfffffffe); Frame(); assert(drawn.empty());
    puts("Distant trees: ownership, model, removal, memory guards, budget and two-way sweep passed");
}
