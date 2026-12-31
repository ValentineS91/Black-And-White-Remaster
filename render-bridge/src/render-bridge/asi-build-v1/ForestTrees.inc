// [forest] trees=1 (20 Nov 2026): big forests drawn as individual trees.
//
// CREATE_NEW_BIG_FOREST places one F_FOREST* model (AllMeshes.h 270-273): one
// submesh of three or five stacked, two-sided, ground-fitted shells (domes about
// 130 units across and 8-16 units high) of one soft-alpha crown texture; seen
// from above they read as stacked slices. Each placement is fitted to the ground,
// so its vertices (and Remix mesh hash) differ per forest and no replacement can
// reach it. Here such a draw is recognised by its shape (three to eight
// primitives of one texture, two-sided, the widest at least 60 units across and
// at most 25 high), hidden, and replaced by instances of the game's own tree
// models ([forest] donors, names from AllMeshes.h) at positions on a jittered
// world grid inside the widest shell's footprint, each tree scaled to the
// shell's height above the ground there and turned by a hash of its position,
// standing on the drawn ground (terrain_mesh::DrawnHeight).
//
// The tree primitives are submitted exactly as the whole-object route submits the
// game's own trees (same model-space vertices, indices, vertex format and the
// game's texture surface for them), so Remix computes the same mesh hash and the
// mod's 3D tree replacement applies. Their vertices, texture and render states
// are taken from an ordinary tree of that model the game draws (Observe); until
// one has been drawn the forest keeps its shells. AllMeshes.g3d is read once for
// the donors' geometry signatures. The instance list is built once per forest;
// per frame only a view test and a level choice (the model's midLevel level closer
// than [forest] mid_distance, its far level beyond).
#include <string>
namespace forest_trees {
static bool enabled = false;          // [forest] trees
static float distantRange = 0.f;    // [forest] distant_range: additional range for individual map trees (0 = native)
static bool distantTrace = false;
// [forest] distant_forests=1: a big forest keeps its own trees over distant_range too, after the game drops its object. 0 = native.
static bool distantForests = false;
static unsigned forestBudget = 320;  // [forest] distant_forest_trees: the most trees drawn that way in one frame (see DistantTrees.inc)
static float spacing = 7.f;           // [forest] spacing: grid step, world units
static float jitter = .8f;            // [forest] jitter: 0..1 of a step
static float fit = 1.f;               // [forest] fit: tree height / shell height above ground
static float minScale = .45f, maxScale = 1.4f;   // [forest] min_scale, max_scale
static float variation = .15f;        // [forest] variation: +- random scale share
static float minCanopy = 2.f;         // [forest] min_canopy: no tree where the shell is lower
static float midDistance = 120.f;     // [forest] mid_distance: mid level closer, far level beyond
static float thinDistance = 0.f;      // [forest] thin_distance: beyond, one tree in four only (x thin_scale); 0 = off
static float thinScale = 1.6f;        // [forest] thin_scale
// [forest] thin_start=D (21 Nov 2026): beyond D units each tree is kept with probability
// (D / distance)^2 (at least thin_floor) and drawn larger by 1 / sqrt(probability)^thin_grow,
// so the number of trees drawn falls smoothly with distance while the canopy stays closed;
// tree by tree (a fixed random number per tree), so no ring is visible. 0 = off (old).
static float thinStart = 0.f, thinFloor = .25f, thinGrow = .5f;
// [forest] thin_smooth=1 (opt-in, default 0 = legacy):
//   - When thin_start > 0, supersedes the hard per-forest thin_distance step flip so there is no
//     abrupt population swap/pop at thin_distance even when the base INI sets thin_distance=350.
//   - Defaults thin_hysteresis=16, thin_priority=0.5, mid_hysteresis=12 (all individually overridable).
//   - thin_priority (0..2): rank-normalized canopy-size priority keeping taller/wider canopy trees
//     farther out while preserving exact uniform density keepP at every distance.
//   - thin_hysteresis (world units): deadband around each tree's cull distance to stop pan flicker.
//   - thin_fade (world units, default 0): optional smooth scale-out taper before a tree culls.
//   - mid_hysteresis (world units): deadband around mid_distance to stop mid/far LOD flicker.
static bool thinSmooth = false;
static float thinHysteresis = 0.f, thinPriority = 0.f, thinFade = 0.f, midHysteresis = 0.f;
static float viewMargin = 30.f;       // [forest] view_margin: world units outside the view still drawn (shadows)
static bool hideOnly = false;         // perf phase 13 (diagnostic): the shells drawn as before
// [forest] placement=1 (21 Nov 2026): trees placed by blue noise instead of the jittered grid:
// candidates in a per-forest random order, each kept only if no tree stands within
// min_gap x spacing, until the forest holds as many trees as the grid gave (same density).
// A slow noise field (clump_scale units) makes clumps and clearings (clump: 0..1), the
// forest's edge (where its shell is lower than edge_band above min_canopy) is thinned
// raggedly and its trees are smaller; sizes vary by size_spread (log scale). 0 = grid (old).
static int placement = 0;
static float minGap = .6f, clump = .6f, clumpScale = 45.f, edgeBand = 5.f, sizeSpread = .35f;
// [forest] kinds=1 (21 Nov 2026): each forest's tree models follow the single trees the game
// draws near it ([forest] kind_donors, within kind_radius units of the forest's centre): the
// most common family (conifer, broadleaf, palm) among them, each model weighted by how often
// it is seen. Until such trees have been seen, the [forest] donors list. 0 = donors list (old).
static bool kinds = false;
static bool fireSync = false;           // [forest] fire_sync=1: swap forest trees hit by active outdoor fire to O_BURNT_TREE
static int burntDonorIndex = -1;
static SRWLOCK fireLock = SRWLOCK_INIT;
static std::vector<std::pair<float, float>> activeFires;
static LONG activeFireFrame = -1;
static void NoteFire(float x, float z) {
    if (!enabled || !fireSync || !std::isfinite(x) || !std::isfinite(z)) return;
    AcquireSRWLockExclusive(&fireLock);
    if (activeFireFrame != Frames) { activeFires.clear(); activeFireFrame = Frames; }
    if (activeFires.size() < 128) activeFires.emplace_back(x, z);
    ReleaseSRWLockExclusive(&fireLock);
}
static float kindRadius = 180.f;
static float palmMaxHeight = 32.f;   // [forest] palm_max_height: no palms for forests standing higher than this (0 = no height rule)
static int donorKeyTexcoords = 0;
static std::unordered_set<std::uint64_t> donorKeySplit;
static volatile LONG kindVersion = 0;
static volatile LONG forests = 0, treesDrawn = 0, treesMidDrawn = 0, treesFarDrawn = 0, treesThinned = 0, shellsHidden = 0, waiting = 0;

// A donor primitive is ready from the file alone: its vertices (model xyz, the forest colour,
// uv) and indices, and its texture made here from the pack's texels converted exactly as the
// game uploads them (A4R4G4B4, tools/buildings/remix_keys.py), so its Remix key is the game's.
// When the game draws that tree itself, its texture and render states are taken instead (seen).
static DWORD treeColour = 0xffa5a5a5u;   // [forest] colour=RRGGBB: vertex colour of file-built trees (the objects' neutral colour)
struct Prim { std::uint64_t sig = 0; DWORD verts = 0, tris = 0, texId = 0; bool seen = false; IDirectDrawSurface7* texture = nullptr;
    DWORD rs[10] = {}, ts[11] = {}; std::vector<unsigned char> vb; std::vector<WORD> ib; };
struct Level {
    std::vector<Prim> prims;
    bool Ready() const { if (prims.empty()) return false; for (const Prim& p : prims) if (p.vb.empty() || p.ib.empty()) return false; return true; }
};
struct SeenPos { float first, second, y; };
struct NearSig { std::uint64_t sig = 0; DWORD verts = 0, tris = 0; };
struct Donor { std::string label; Level midLevel, farLevel; float height = 12.7f; int family = 0; bool fallback = true;
    std::vector<SeenPos> seenAt;   // [forest] kinds: where the game drew this model (world x, y, z; one entry per tree)
    std::vector<NearSig> nearSigs; // [forest] kinds: near-LOD (levels & 2) first-prim signatures so nearby close trees vote too
    bool Ready() const { return midLevel.Ready() || farLevel.Ready(); } };
// Tree family from the model name: 1 conifer, 2 broadleaf, 3 palm, 0 other.
static int Family(const std::string& name) {
    static const char* conifer[] = {"T_CONIFER", "T_PINE", "T_CEDAR", "T_CYPRESS"};
    static const char* broad[] = {"T_OAK", "T_BEECH", "T_BIRCH", "T_OLIVE"};
    for (const char* c : conifer) if (name.rfind(c, 0) == 0) return 1;
    for (const char* c : broad) if (name.rfind(c, 0) == 0) return 2;
    if (name.rfind("T_PALM", 0) == 0) return 3;
    return 0;
}
static std::vector<Donor> donors;
// Ground cover also needs the close tree models. Collect only their first
// primitive signatures while loading the usual tree donors, never their meshes.
static bool coverSignatures = false;
static std::unordered_set<std::uint64_t> closeSignatures;
static std::unordered_map<DWORD, std::uint64_t> primSig;
static std::unordered_map<DWORD, std::vector<WORD>> texels;               // texture id -> 256x256 A4R4G4B4 as the game uploads it
static std::unordered_map<DWORD, IDirectDrawSurface7*> ownTextures;       // texture id -> surface made here
static const DWORD DefaultRs[10] = {FALSE, D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA, TRUE, 0x40, D3DCMP_GREATER, TRUE, D3DCULL_NONE, 0xffffffffu, FALSE};
static const DWORD DefaultTs[11] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE,
    D3DTFN_LINEAR, D3DTFG_LINEAR, D3DTFP_LINEAR, D3DTADDRESS_WRAP, D3DTADDRESS_WRAP};
// DXT1/DXT3 block data (after the 124-byte surface description) -> A4R4G4B4 as the game converts it.
static bool ConvertTexture(const unsigned char* desc, size_t bytes, std::vector<WORD>& out) {
    if (bytes < 124) return false;
    DWORD h = 0, w = 0; memcpy(&h, desc + 8, 4); memcpy(&w, desc + 12, 4);
    const bool dxt3 = memcmp(desc + 80, "DXT3", 4) == 0, dxt1 = memcmp(desc + 80, "DXT1", 4) == 0;
    if ((!dxt1 && !dxt3) || !w || !h || w > 1024 || h > 1024 || (w & 3) || (h & 3)) return false;
    const size_t blockBytes = dxt3 ? 16 : 8, blocks = size_t(w / 4) * (h / 4);
    if (124 + blocks * blockBytes > bytes) return false;
    out.assign(size_t(w) * h, 0);
    const unsigned char* data = desc + 124;
    for (size_t b = 0; b < blocks; ++b) {
        const unsigned char* blk = data + b * blockBytes;
        const unsigned char* col = dxt3 ? blk + 8 : blk;
        const unsigned c0 = col[0] | (col[1] << 8), c1 = col[2] | (col[3] << 8);
        const std::uint32_t bits = std::uint32_t(col[4]) | (std::uint32_t(col[5]) << 8) | (std::uint32_t(col[6]) << 16) | (std::uint32_t(col[7]) << 24);
        auto split = [](unsigned c, double out3[3]) { out3[0] = double((c >> 11) & 31) * 255.0 / 31.0; out3[1] = double((c >> 5) & 63) * 255.0 / 63.0; out3[2] = double(c & 31) * 255.0 / 31.0; };
        double pal[4][3]; split(c0, pal[0]); split(c1, pal[1]);
        const bool four = c0 > c1 || dxt3;
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = four ? (2 * pal[0][k] + pal[1][k]) / 3 : (pal[0][k] + pal[1][k]) / 2;
            pal[3][k] = four ? (pal[0][k] + 2 * pal[1][k]) / 3 : 0.0;
        }
        const size_t bx = b % (w / 4), by = b / (w / 4);
        for (int p = 0; p < 16; ++p) {
            const unsigned idx = (bits >> (2 * p)) & 3;
            unsigned a = 15;
            if (dxt3) a = (blk[p / 2] >> (4 * (p & 1))) & 15;
            else if (!four && idx == 3) a = 0;
            unsigned rgb[3];
            for (int k = 0; k < 3; ++k) rgb[k] = unsigned(std::floor(pal[idx][k] / 17.0 + .5));
            out[(by * 4 + p / 4) * w + bx * 4 + (p & 3)] = WORD((a << 12) | (rgb[0] << 8) | (rgb[1] << 4) | rgb[2]);
        }
    }
    return w == 256 && h == 256;
}
static IDirectDrawSurface7* OwnTexture(IDirect3DDevice7* device, DWORD id) {
    auto it = ownTextures.find(id);
    if (it != ownTextures.end()) return it->second;
    IDirectDrawSurface7*& surface = ownTextures[id];
    surface = nullptr;
    auto t = texels.find(id);
    if (t == texels.end()) return nullptr;
    IDirect3D7* d3d = nullptr; IDirectDraw7* dd = nullptr;
    if (FAILED(device->GetDirect3D(&d3d)) || !d3d) return nullptr;
    const HRESULT q = d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
    d3d->Release();
    if (FAILED(q) || !dd) return nullptr;
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    sd.dwWidth = 256; sd.dwHeight = 256;
    sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE; sd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); sd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
    sd.ddpfPixelFormat.dwRGBBitCount = 16; sd.ddpfPixelFormat.dwRBitMask = 0x0f00; sd.ddpfPixelFormat.dwGBitMask = 0x00f0;
    sd.ddpfPixelFormat.dwBBitMask = 0x000f; sd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xf000;
    IDirectDrawSurface7* made = nullptr;
    const HRESULT c = dd->CreateSurface(&sd, &made, nullptr);
    dd->Release();
    if (FAILED(c) || !made) { if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"forest-texture-failed\",\"id\":%lu,\"hr\":\"%08lx\"}\n", id, static_cast<unsigned long>(c)); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); } return nullptr; }
    DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
    if (FAILED(made->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) || !ld.lpSurface) { made->Release(); return nullptr; }
    for (DWORD y = 0; y < 256; ++y) memcpy(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * ld.lPitch, t->second.data() + size_t(y) * 256, 512);
    made->Unlock(nullptr);
    surface = made;
    return surface;
}   // primitive address -> geometry signature (0 = no donor has its counts)
static const D3DRENDERSTATETYPE RS[10] = {D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_SRCBLEND, D3DRENDERSTATE_DESTBLEND, D3DRENDERSTATE_ALPHATESTENABLE,
    D3DRENDERSTATE_ALPHAREF, D3DRENDERSTATE_ALPHAFUNC, D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_CULLMODE, D3DRENDERSTATE_TEXTUREFACTOR, D3DRENDERSTATE_FOGENABLE};
static const D3DTEXTURESTAGESTATETYPE TS[11] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2,
    D3DTSS_MINFILTER, D3DTSS_MAGFILTER, D3DTSS_MIPFILTER, D3DTSS_ADDRESSU, D3DTSS_ADDRESSV};

static FILE* OpenFile(const wchar_t* path, const wchar_t* mode) { FILE* f = nullptr; return _wfopen_s(&f, path, mode) == 0 ? f : nullptr; }
static std::uint64_t Sig(const unsigned char* positions, size_t stride, DWORD verts, const WORD* tris, DWORD triCount, size_t uvOffset = 0) {
    std::uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* d, size_t n) { const unsigned char* p = static_cast<const unsigned char*>(d); for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull; };
    for (DWORD i = 0; i < verts; ++i) {
        mix(positions + i * stride, 12);
        if (uvOffset && uvOffset + 8 <= stride) mix(positions + i * stride + uvOffset, 8);
    }
    mix(tris, size_t(triCount) * 6);
    mix(&verts, 4); mix(&triCount, 4);
    return h | 1ull;
}
static std::uint64_t DonorFnv(std::uint64_t h, const void* data, size_t bytes) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static std::uint64_t DonorGeometryHash(const unsigned char* model, DWORD vertexCount, const std::vector<WORD>& tris) {
    std::vector<unsigned char> used(vertexCount, 0);
    for (WORD v : tris) if (v < vertexCount) used[v] = 1;
    XXH64_hash_t hp = 0;
    for (DWORD v = 0; v < vertexCount; ++v) if (used[v]) hp = XXH3_64bits_withSeed(model + size_t(v) * 32, 12, hp);
    const XXH64_hash_t hi = XXH3_64bits(tris.data(), tris.size() * 2);
    const unsigned int icount = unsigned(tris.size()), vcount = vertexCount, topo = 3, itype = 0;
    XXH64_hash_t hd = XXH3_64bits_withSeed(&icount, 4, 0);
    hd = XXH3_64bits_withSeed(&vcount, 4, hd);
    hd = XXH3_64bits_withSeed(&topo, 4, hd);
    hd = XXH3_64bits_withSeed(&itype, 4, hd);
    XXH64_hash_t c = hp;
    c = XXH64(&hi, 8, c);
    c = XXH64(&hd, 8, c);
    return c;
}
// Apply [objects] key_texcoords / key_split triangle split to a donor primitive's index buffer
// (exact match to ObjectsWhole.inc::SplitIndices and tools/buildings/mesh_keys.py split_tris).
static void ApplyDonorKeySplit(Prim& q, const unsigned char* model, const std::string& label) {
    if (!donorKeyTexcoords || q.ib.empty() || (donorKeyTexcoords == 1 && donorKeySplit.empty())) return;
    auto texIt = texels.find(q.texId);
    const std::uint64_t texKey = (texIt != texels.end() && !texIt->second.empty())
        ? XXH3_64bits(texIt->second.data(), texIt->second.size() * sizeof(WORD)) : 0ull;
    const std::uint64_t oldKey = DonorGeometryHash(model, q.verts, q.ib) ^ texKey;
    if (donorKeyTexcoords == 1 && !donorKeySplit.count(oldKey)) return;
    std::vector<unsigned char> used(q.verts, 0);
    for (WORD v : q.ib) if (v < q.verts) used[v] = 1;
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (DWORD v = 0; v < q.verts; ++v) if (used[v]) h = DonorFnv(h, model + size_t(v) * 32 + 12, 8);
    const std::vector<WORD> origIb = q.ib;
    for (size_t k = 0; k < 21 && 3 * k + 2 < q.ib.size(); ++k) {
        int r = int(((h >> (3 * k)) & 7u) % 3u);
        if (k == 0 && r == 0) r = 1;
        WORD* t = q.ib.data() + 3 * k;
        if (r) std::rotate(t, t + r, t + 3);
    }
    std::uint64_t h2 = h * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
    h2 ^= h2 >> 29;
    const int extra = 1 + int(h2 & 7u);
    for (int j = 0; j < extra; ++j) {
        const WORD v = origIb[size_t((h2 >> (8 + 7 * j)) & 0x7Fu) % origIb.size()];
        q.ib.insert(q.ib.end(), {v, v, v});
    }
    if (LogFile) {
        const std::uint64_t newKey = DonorGeometryHash(model, q.verts, q.ib) ^ texKey;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"forest-donor-key-split\",\"name\":\"%s\",\"verts\":%lu,\"tris\":%lu,\"key_old\":\"%016llX\",\"key_new\":\"%016llX\"}\n",
            label.c_str(), q.verts, q.tris, static_cast<unsigned long long>(oldKey), static_cast<unsigned long long>(newKey));
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// The donors' primitives from Data\AllMeshes.g3d (format: tools/buildings/extract_l3d.py).
static void LoadDonors(const wchar_t* names) {
    donors.clear(); primSig.clear();
    wchar_t exe[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    std::wstring dir(exe); dir = dir.substr(0, dir.find_last_of(L"\\/") + 1);
    std::vector<std::pair<std::string, int>> index;
    {
        FILE* f = OpenFile((dir + L"Data\\AllMeshes.h").c_str(), L"rb");
        if (!f) return;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            const char* m = strstr(line, "MSH_"); if (!m) continue;
            char name[128] = {}; int value = -1;
            if (sscanf_s(m + 4, "%127[A-Za-z0-9_] = %d", name, unsigned(sizeof(name)), &value) == 2) index.emplace_back(name, value);
        }
        fclose(f);
    }
    std::vector<unsigned char> pack;
    {
        FILE* f = OpenFile((dir + L"Data\\AllMeshes.g3d").c_str(), L"rb");
        if (!f) return;
        fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
        if (n <= 8) { fclose(f); return; }
        pack.resize(size_t(n));
        const size_t got = fread(pack.data(), 1, pack.size(), f); fclose(f);
        if (got != pack.size() || memcmp(pack.data(), "LiOnHeAd", 8) != 0) return;
    }
    auto U = [&](size_t at) -> DWORD { DWORD v = 0; if (at + 4 <= pack.size()) memcpy(&v, pack.data() + at, 4); return v; };
    size_t meshes = 0, meshesSize = 0;
    for (size_t p = 8; p + 36 <= pack.size();) {
        const DWORD size = U(p + 32);
        if (strncmp(reinterpret_cast<const char*>(pack.data() + p), "MESHES", 32) == 0) { meshes = p + 36; meshesSize = size; break; }
        p += 36 + size_t(size);
    }
    if (!meshes || meshesSize < 8 || memcmp(pack.data() + meshes, "MKJC", 4) != 0) return;
    const DWORD count = U(meshes + 4);
    std::wstring list(names);
    for (size_t at = 0; at <= list.size();) {
        size_t end = list.find(L',', at); if (end == std::wstring::npos) end = list.size();
        std::string want; for (size_t k = at; k < end; ++k) if (list[k] != L' ') want += char(list[k]);
        at = end + 1;
        if (want.empty()) continue;
        int id = -1; for (auto& e : index) if (e.first == want) id = e.second;
        if (id < 0 || DWORD(id) >= count) continue;
        const size_t l3d = meshes + U(meshes + 8 + 4 * size_t(id));
        if (l3d + 76 > pack.size() || memcmp(pack.data() + l3d, "L3D0", 4) != 0) continue;
        bool dup = false; for (const Donor& o : donors) dup = dup || o.label == want;
        if (dup) continue;
        Donor d; d.label = want; d.family = Family(want);
        const DWORD subCount = U(l3d + 12), subTable = U(l3d + 16);
        float top = 0.f;
        for (DWORD s = 0; s < subCount && s < 16; ++s) {
            const size_t sub = l3d + U(l3d + subTable + 4 * s);
            const DWORD flags = U(sub), primCount = U(sub + 4), primTable = U(sub + 8);
            if (flags & 1u) continue;                         // skinned
            const DWORD levels = flags >> 28;                 // 2 near, 4 midLevel, 8 farLevel, e all
            if ((levels & 2u) && primCount && d.family) {
                const size_t prim = l3d + U(l3d + primTable);
                const DWORD nv = U(prim + 16) & 0xffffu, nt = U(prim + 24);
                const size_t vo = l3d + U(prim + 20), to = l3d + U(prim + 28);
                if (nv && nt && vo <= pack.size() && to <= pack.size() &&
                    size_t(nv) * 32 <= pack.size() - vo && size_t(nt) * 6 <= pack.size() - to) {
                    if (coverSignatures && nv <= 128 && nt <= 128)
                        closeSignatures.insert(Sig(pack.data() + vo, 32, nv, reinterpret_cast<const WORD*>(pack.data() + to), nt));
                    NearSig ns;
                    ns.sig = Sig(pack.data() + vo, 32, nv, reinterpret_cast<const WORD*>(pack.data() + to), nt, 12);
                    ns.verts = nv; ns.tris = nt;
                    d.nearSigs.push_back(ns);
                }
            }
            if (!(levels & 0xC)) continue;
            Level level;
            for (DWORD k = 0; k < primCount && k < 8; ++k) {
                const size_t prim = l3d + U(l3d + primTable + 4 * k);
                Prim q; q.verts = U(prim + 16) & 0xffffu; q.tris = U(prim + 24); q.texId = U(prim + 8);
                const size_t vo = l3d + U(prim + 20), to = l3d + U(prim + 28);
                if (!q.verts || !q.tris || vo + size_t(q.verts) * 32 > pack.size() || to + size_t(q.tris) * 6 > pack.size()) { level.prims.clear(); break; }
                q.sig = Sig(pack.data() + vo, 32, q.verts, reinterpret_cast<const WORD*>(pack.data() + to), q.tris, 12);
                for (DWORD v = 0; v < q.verts; ++v) { float y; memcpy(&y, pack.data() + vo + v * 32 + 4, 4); top = (std::max)(top, y); }
                // Vertices as the whole-object route submits them: xyz, diffuse, specular, uv.
                q.vb.resize(size_t(q.verts) * 28);
                for (DWORD v = 0; v < q.verts; ++v) {
                    unsigned char* dst = q.vb.data() + size_t(v) * 28;
                    memcpy(dst, pack.data() + vo + v * 32, 12);
                    memcpy(dst + 12, &treeColour, 4);
                    const DWORD specular = 0; memcpy(dst + 16, &specular, 4);
                    memcpy(dst + 20, pack.data() + vo + v * 32 + 12, 8);
                }
                q.ib.assign(reinterpret_cast<const WORD*>(pack.data() + to), reinterpret_cast<const WORD*>(pack.data() + to) + size_t(q.tris) * 3);
                for (int r = 0; r < 10; ++r) q.rs[r] = DefaultRs[r];
                for (int r = 0; r < 11; ++r) q.ts[r] = DefaultTs[r];
                if (distantForests) {
                    // Far trees are drawn before the game has drawn one of their kind. Start with what it sets for
                    // every tree, the alpha cut-off being the primitive's own byte +4 (0x82e251), or they change
                    // colour all at once when the first one comes near.
                    q.rs[0] = TRUE; q.rs[4] = U(prim + 4) & 0xffu; q.rs[5] = D3DCMP_GREATEREQUAL;
                    q.ts[3] = D3DTOP_SELECTARG1; q.ts[8] = D3DTFP_NONE;
                }
                if (q.texId != 0xffffffffu && !texels.count(q.texId)) {
                    char key[16]; snprintf(key, sizeof(key), "%lx", static_cast<unsigned long>(q.texId));
                    for (size_t p = 8; p + 36 <= pack.size();) {
                        const DWORD size = U(p + 32);
                        if (strncmp(reinterpret_cast<const char*>(pack.data() + p), key, 32) == 0) {
                            std::vector<WORD> px;
                            if (size > 16 && p + 36 + size <= pack.size() && ConvertTexture(pack.data() + p + 36 + 16, size - 16, px)) texels[q.texId] = std::move(px);
                            break;
                        }
                        p += 36 + size_t(size);
                    }
                }
                ApplyDonorKeySplit(q, pack.data() + vo, d.label);
                level.prims.push_back(q);
            }
            if (level.prims.empty()) continue;
            if ((levels & 4) && d.midLevel.prims.empty()) d.midLevel = level;
            if ((levels & 8) && d.farLevel.prims.empty()) d.farLevel = level;
        }
        if (top > 1.f) d.height = top;
        if (!d.midLevel.prims.empty() || !d.farLevel.prims.empty()) {
            if (d.label == "O_BURNT_TREE") burntDonorIndex = int(donors.size());
            donors.push_back(std::move(d));
        }
    }
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        for (const Donor& d : donors)
            fprintf(LogFile, "{\"event\":\"forest-donor\",\"name\":\"%s\",\"height\":%.2f,\"mid_prims\":%zu,\"far_prims\":%zu,\"textures\":%zu}\n", d.label.c_str(), d.height, d.midLevel.prims.size(), d.farLevel.prims.size(), texels.size());
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"forest", L"trees", 0, configuration) != 0;
    auto readFloat = [&](const wchar_t* key, float& value, float lo, float hi) {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"forest", key, L"", text, 32, configuration);
        if (!text[0]) return;
        const float v = float(_wtof(text));
        if (std::isfinite(v) && v >= lo && v <= hi) value = v;
    };
    readFloat(L"distant_range", distantRange, 0.f, 300.f);
    // Advanced > Terrain > Distant trees is a per-launch opt-out. Direct
    // launches and existing profiles use the range in the build's INI.
    wchar_t treesOverride[3] = {};
    if (GetEnvironmentVariableW(L"BW_DISTANT_TREES", treesOverride, _countof(treesOverride)) == 1 &&
        treesOverride[0] == L'0') distantRange = 0.f;
    distantTrace = GetPrivateProfileIntW(L"forest", L"distant_trace", 0, configuration) != 0;
    distantForests = GetPrivateProfileIntW(L"forest", L"distant_forests", 0, configuration) != 0;
    forestBudget = (std::min)(GetPrivateProfileIntW(L"forest", L"distant_forest_trees", 320, configuration), 2000u);
    readFloat(L"spacing", spacing, 2.f, 50.f); readFloat(L"jitter", jitter, 0.f, 1.f); readFloat(L"fit", fit, .1f, 4.f);
    readFloat(L"min_scale", minScale, .05f, 4.f); readFloat(L"max_scale", maxScale, .05f, 6.f); readFloat(L"variation", variation, 0.f, .9f);
    readFloat(L"min_canopy", minCanopy, 0.f, 50.f); readFloat(L"mid_distance", midDistance, 0.f, 5000.f);
    placement = int(GetPrivateProfileIntW(L"forest", L"placement", 0, configuration));
    readFloat(L"min_gap", minGap, 0.f, 1.5f); readFloat(L"clump", clump, 0.f, 1.f); readFloat(L"clump_scale", clumpScale, 5.f, 1000.f);
    readFloat(L"edge_band", edgeBand, 0.f, 50.f); readFloat(L"size_spread", sizeSpread, 0.f, 1.f);
    kinds = GetPrivateProfileIntW(L"forest", L"kinds", 0, configuration) != 0;
    fireSync = GetPrivateProfileIntW(L"forest", L"fire_sync", 0, configuration) != 0;
    readFloat(L"kind_radius", kindRadius, 10.f, 5000.f);
    readFloat(L"palm_max_height", palmMaxHeight, 0.f, 100000.f);
    readFloat(L"thin_distance", thinDistance, 0.f, 10000.f); readFloat(L"thin_scale", thinScale, .5f, 4.f);
    readFloat(L"thin_start", thinStart, 0.f, 10000.f); readFloat(L"thin_floor", thinFloor, .01f, 1.f); readFloat(L"thin_grow", thinGrow, 0.f, 2.f); readFloat(L"view_margin", viewMargin, 0.f, 500.f);
    thinSmooth = GetPrivateProfileIntW(L"forest", L"thin_smooth", 0, configuration) != 0;
    thinHysteresis = thinSmooth ? 16.f : 0.f;
    thinPriority = thinSmooth ? .5f : 0.f;
    thinFade = 0.f;
    midHysteresis = thinSmooth ? 12.f : 0.f;
    readFloat(L"thin_hysteresis", thinHysteresis, 0.f, 200.f);
    readFloat(L"thin_priority", thinPriority, 0.f, 2.f);
    readFloat(L"thin_fade", thinFade, 0.f, 200.f);
    readFloat(L"mid_hysteresis", midHysteresis, 0.f, 200.f);
    if (LogFile && (thinSmooth || thinStart > 0.f || thinHysteresis > 0.f || thinPriority > 0.f || thinFade > 0.f || midHysteresis > 0.f)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"forest-thin-config\",\"thin_smooth\":%d,\"thin_start\":%.1f,\"thin_floor\":%.3f,\"thin_grow\":%.3f,\"thin_distance\":%.1f,\"thin_hysteresis\":%.1f,\"thin_priority\":%.2f,\"thin_fade\":%.1f,\"mid_distance\":%.1f,\"mid_hysteresis\":%.1f}\n",
            thinSmooth ? 1 : 0, thinStart, thinFloor, thinGrow, thinDistance, thinHysteresis, thinPriority, thinFade, midDistance, midHysteresis);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    {
        wchar_t text[16] = {};
        GetPrivateProfileStringW(L"forest", L"colour", L"a5a5a5", text, 16, configuration);
        treeColour = 0xff000000u | (DWORD(wcstoul(text, nullptr, 16)) & 0xffffffu);
    }
    if (!enabled) return;
    wchar_t names[256] = {};
    GetPrivateProfileStringW(L"forest", L"donors", L"T_CONIFER_A", names, 256, configuration);
    std::wstring all(names);
    if (fireSync) { all += L",O_BURNT_TREE"; }
    if (kinds) {
        wchar_t more[512] = {};
        GetPrivateProfileStringW(L"forest", L"kind_donors", L"T_CONIFER,T_CONIFER_A,T_PINE,T_CEDAR,T_OAK,T_OAK_A,T_BEECH,T_BIRCH,T_OLIVE,T_PALM,T_PALM_A,T_PALM_B,T_PALM_C",
            more, 512, configuration);
        all += L","; all += more;
    }
    if (distantRange > 0.f) all += L",T_CYPRESS,T_CYPRESS_A";
    coverSignatures = GetPrivateProfileIntW(L"ground_cover", L"enabled", 0, configuration) == 1;
    donorKeyTexcoords = (std::max)(0, (std::min)(2, int(GetPrivateProfileIntW(L"objects", L"key_texcoords", 0, configuration))));
    donorKeySplit.clear();
    if (donorKeyTexcoords == 1) {
        wchar_t t[4096] = {};
        GetPrivateProfileStringW(L"objects", L"key_split", L"", t, 4096, configuration);
        for (wchar_t* q = t; *q;) {
            while (*q == L',' || *q == L' ') ++q;
            if (!*q) break;
            wchar_t* e = nullptr;
            const unsigned long long k = _wcstoui64(q, &e, 16);
            if (e == q) break;
            donorKeySplit.insert(k);
            q = e;
        }
    }
    LoadDonors(all.c_str());
    {
        // Donors named in [forest] donors are the fallback set.
        std::wstring head(names);
        for (Donor& d : donors) d.fallback = false;
        for (size_t at = 0; at <= head.size();) {
            size_t end = head.find(L',', at); if (end == std::wstring::npos) end = head.size();
            std::string w; for (size_t k = at; k < end; ++k) if (head[k] != L' ') w += char(head[k]);
            for (Donor& d : donors) if (d.label == w) d.fallback = true;
            at = end + 1;
        }
    }
    if (donors.empty()) enabled = false;
}
// Called by the whole-object route for every rigid primitive it submits, with the
// vertices as submitted (model-space xyz, colours, uv; stride 28): donor primitives
// take this draw's vertices, indices, texture and render states.
static void Observe(IDirect3DDevice7* device, DWORD address, const unsigned char* model, DWORD verts, const WORD* tris, DWORD triCount,
        const unsigned char* out, DWORD stride, DWORD matrixAddress) {
    (void)out;
    if (!enabled || stride != 28) return;
    std::uint64_t sig = 0;
    auto it = primSig.find(address);
    if (it == primSig.end()) {
        bool counts = false;
        for (const Donor& d : donors) {
            for (const Level* l : {&d.midLevel, &d.farLevel}) for (const Prim& q : l->prims) counts = counts || (q.verts == verts && q.tris == triCount);
            for (const NearSig& ns : d.nearSigs) counts = counts || (ns.verts == verts && ns.tris == triCount);
        }
        sig = counts ? Sig(model, 32, verts, tris, triCount, 12) : 0;
        primSig[address] = sig;
    } else sig = it->second;
    if (!sig) return;
    auto recordSeen = [&](Donor& d) {
        if (!kinds || !matrixAddress) return;
        float fm[12];
        const CpuCamera c = CpuCamera::Read();
        if (!c.valid || !SafeCopy(fm, reinterpret_cast<const void*>(static_cast<uintptr_t>(matrixAddress)), sizeof(fm))) return;
        const float row[3] = {fm[9] / c.cotX - c.t[0], fm[10] / c.cotY - c.t[1], fm[11] - c.t[2]};
        const float x = row[0] * c.inv[0] + row[1] * c.inv[3] + row[2] * c.inv[6];
        const float y = row[0] * c.inv[1] + row[1] * c.inv[4] + row[2] * c.inv[7];
        const float z = row[0] * c.inv[2] + row[1] * c.inv[5] + row[2] * c.inv[8];
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
        for (const auto& a : d.seenAt) if (std::abs(a.first - x) < 1.5f && std::abs(a.second - z) < 1.5f) return;
        if (d.seenAt.size() < 4096) { d.seenAt.push_back({x, z, y}); InterlockedIncrement(&kindVersion); }
    };
    for (Donor& d : donors) {
        for (const NearSig& ns : d.nearSigs) if (ns.sig == sig) { recordSeen(d); break; }
        for (Level* l : {&d.midLevel, &d.farLevel})
            for (Prim& q : l->prims) {
                if (q.sig == sig && &q == &l->prims.front()) recordSeen(d);
                if (q.sig != sig || (q.seen && Frames % 600 != 0)) continue;   // refreshed every 600 frames
                for (int k = 0; k < 10; ++k) device->GetRenderState(RS[k], &q.rs[k]);
                for (int k = 0; k < 11; ++k) device->GetTextureStageState(0, TS[k], &q.ts[k]);
                // A tint in the texture factor is that one tree's own (a hue, a scorched one): not for all of its kind.
                if (distantForests && (q.ts[2] & D3DTA_SELECTMASK) == D3DTA_TFACTOR) { q.ts[2] = D3DTA_DIFFUSE; q.rs[8] = 0xffffffffu; }
                if (!q.seen && LogFile) {
                    AcquireSRWLockExclusive(&LogLock);
                    fprintf(LogFile, "{\"event\":\"forest-donor-seen\",\"frame\":%ld,\"name\":\"%s\",\"level\":\"%s\",\"prim\":\"%08lx\",\"verts\":%lu}\n",
                        Frames, d.label.c_str(), l == &d.midLevel ? "mid" : "far", address, verts);
                    fflush(LogFile);
                    ReleaseSRWLockExclusive(&LogLock);
                }
                q.seen = true;
            }
    }
}
static float Hash(int i, int j, int k) {
    std::uint32_t h = std::uint32_t(i) * 73856093u ^ std::uint32_t(j) * 19349663u ^ std::uint32_t(k) * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return float(h & 0xffffffu) / float(0x1000000);
}
struct Tree { float x, y, z, scale, c, s; unsigned donor; bool keep; float pick; float thinRank = 0.f; unsigned char thinVis = 2; unsigned char lodFar = 2; unsigned char burnt = 0; };
struct Forest { LONG lastFrame = -1; bool built = false; std::vector<Tree> trees; float cx = 0, cy = 0, cz = 0, radius = 65.f; bool onFallback = true; LONG kindsAt = -1, kindsFrame = -100000; std::string kindLog; LONG shown = 0; };
// [forest] kinds: each tree's model from the single trees seen near the forest (3D distance-weighted, altitude & local support gated).
static void AssignKinds(Forest& f, bool useSeen = true) {
    std::vector<float> weight(donors.size(), 0.f);
    float family[4] = {};
    int localCount[4] = {};
    const float r2 = kindRadius * kindRadius;
    const float localR = (std::min)(kindRadius, f.radius + 60.f);
    const float localR2 = localR * localR;
    const bool palmTooHigh = palmMaxHeight > 0.f && f.cy > palmMaxHeight;
    float refusedPalmWeight = 0.f;   // the palm vote the height rule took away (logged as palm_refused)
    int refusedPalmLocal = 0;
    for (size_t k = 0; k < donors.size(); ++k) {
        if (useSeen) for (const auto& a : donors[k].seenAt) {
            const float dx = a.first - f.cx, dz = a.second - f.cz;
            const float d2 = dx * dx + dz * dz;
            const float dy = std::abs(a.y - f.cy);
            if (donors[k].family == 3 && palmTooHigh && dy <= 20.f && d2 < r2) {
                refusedPalmWeight += 1.f / (1.f + (d2 + 9.f * dy * dy) / (80.f * 80.f));
                if (d2 < localR2) ++refusedPalmLocal;
            }
            if (donors[k].family == 3 && (palmTooHigh || dy > 20.f)) continue;
            if (d2 < r2) {
                const float d3_2 = d2 + 9.f * dy * dy;
                const float w = 1.f / (1.f + d3_2 / (80.f * 80.f));
                weight[k] += w;
                if (d2 < localR2 && dy <= 25.f && donors[k].family > 0) ++localCount[donors[k].family];
            }
        }
        if (donors[k].family > 0) family[donors[k].family] += weight[k];
    }
    int best = 0;
    for (int k = 1; k < 4; ++k) {
        // Require local support before overriding fallback conifers; palms also require lowland altitude and stronger weight.
        if (k == 2 && localCount[k] < 2) continue;
        if (k == 3 && (localCount[k] < 3 || family[k] < 1.5f || palmTooHigh)) continue;
        if (family[k] > family[best]) best = k;
    }
    const bool palmRefused = palmTooHigh && refusedPalmLocal >= 3 && refusedPalmWeight >= 1.5f && refusedPalmWeight > family[best];
    float total = 0.f;
    for (size_t k = 0; k < donors.size(); ++k) { if (best == 0 || donors[k].family != best || !donors[k].Ready()) weight[k] = 0.f; total += weight[k]; }
    bool usedFallback = false;
    if (total <= 0.f) {   // nothing seen near it: the [forest] donors list, evenly
        usedFallback = true;
        for (size_t k = 0; k < donors.size(); ++k) weight[k] = donors[k].fallback && donors[k].Ready() ? 1.f : 0.f;
        total = 0.f; for (float w : weight) total += w;
        if (total <= 0.f) return;
    }
    f.onFallback = usedFallback;
    if (fireSync && burntDonorIndex >= 0) {
        static thread_local std::vector<std::pair<float, float>> firesSnap;
        firesSnap.clear();
        AcquireSRWLockShared(&fireLock);
        if (Frames - activeFireFrame <= 2) firesSnap = activeFires;
        ReleaseSRWLockShared(&fireLock);
        for (const auto& fp : firesSnap) {
            const float fdx = fp.first - f.cx, fdz = fp.second - f.cz, rr = f.radius + 12.f;
            if (fdx * fdx + fdz * fdz > rr * rr) continue;
            for (Tree& tr : f.trees) {
                if (tr.burnt) continue;
                const float tx = tr.x - fp.first, tz = tr.z - fp.second;
                if (tx * tx + tz * tz <= 30.25f) tr.burnt = 1;
            }
        }
    }
    for (Tree& t : f.trees) {
        float u = t.pick * total;
        for (size_t k = 0; k < donors.size(); ++k) { if (weight[k] <= 0.f) continue; t.donor = unsigned(k); u -= weight[k]; if (u < 0.f) break; }
    }
    std::stable_sort(f.trees.begin(), f.trees.end(), [](const Tree& a, const Tree& b) { return a.donor < b.donor; });
    std::string log;
    for (size_t k = 0; k < donors.size(); ++k) if (weight[k] > 0.f) { char item[64]; snprintf(item, sizeof(item), "%s%s:%.1f", log.empty() ? "" : ",", donors[k].label.c_str(), weight[k]); log += item; }
    if (log != f.kindLog && LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"forest-kinds\",\"frame\":%ld,\"centre\":[%.1f,%.1f],\"family\":%d,\"donors\":\"%s\",\"height\":%.1f,\"palm_refused\":%d}\n",
            Frames, f.cx, f.cz, best, log.c_str(), f.cy, palmRefused ? 1 : 0);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    f.kindLog = log;
}
// Smooth value noise (0..1) on a grid of the given period, for clumps.
static float Noise(float x, float z, float period, int seed) {
    const float u = x / period, v = z / period;
    const int i = int(std::floor(u)), j = int(std::floor(v));
    float fu = u - float(i), fv = v - float(j);
    fu = fu * fu * (3.f - 2.f * fu); fv = fv * fv * (3.f - 2.f * fv);
    auto h = [&](int a, int b) { return Hash(a, b, seed); };
    const float a = h(i, j) + (h(i + 1, j) - h(i, j)) * fu, b = h(i, j + 1) + (h(i + 1, j + 1) - h(i, j + 1)) * fu;
    return a + (b - a) * fv;
}
static std::unordered_map<std::uint64_t, Forest> cache;
static std::unordered_map<DWORD, DWORD> shellOf;   // primitive address -> widest shell primitive of its forest (0 = not a forest)
static std::unordered_map<DWORD, int> distantModels;
static void ResetForLand() {
    distantModels.clear();
    for (Donor& d : donors) d.seenAt.clear();
    cache.clear();
    shellOf.clear();
    primSig.clear();
    InterlockedIncrement(&kindVersion);
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"forest-reset-land\",\"frame\":%ld}\n", Frames);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
static bool Header(DWORD prim, DWORD out[8]) { return prim && SafeCopy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(prim)), 32); }
// Is the submesh of this primitive a forest's shells? Returns the widest shell primitive (0 = not a forest).
static DWORD ShellOf(DWORD address, DWORD submesh) {
    auto it = shellOf.find(address);
    if (it != shellOf.end()) return it->second;
    DWORD& result = shellOf[address];
    result = 0;
    DWORD count = 0, array = 0;
    if (!SafeCopy(&count, reinterpret_cast<const void*>(static_cast<uintptr_t>(submesh) + 4), 4) ||
        !SafeCopy(&array, reinterpret_cast<const void*>(static_cast<uintptr_t>(submesh) + 8), 4) || count < 3 || count > 8 || !array) return 0;
    DWORD texture = 0, widest = 0; float best = 0.f;
    for (DWORD k = 0; k < count; ++k) {
        DWORD prim = 0, h[8] = {}; unsigned char flags5 = 0;
        if (!SafeCopy(&prim, reinterpret_cast<const void*>(static_cast<uintptr_t>(array) + 4 * k), 4) || !Header(prim, h) ||
            !SafeCopy(&flags5, reinterpret_cast<const void*>(static_cast<uintptr_t>(prim) + 5), 1)) return 0;
        if (k == 0) texture = h[2];
        const DWORD verts = h[4] & 0xffff;
        if (h[2] != texture || !texture || !(flags5 & 1) || verts < 8 || verts > 512 || !h[5]) return 0;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (DWORD v = 0; v < verts; ++v) {
            float q[3]; if (!SafeCopy(q, reinterpret_cast<const void*>(static_cast<uintptr_t>(h[5]) + v * 32), 12)) return 0;
            for (int j = 0; j < 3; ++j) { lo[j] = (std::min)(lo[j], q[j]); hi[j] = (std::max)(hi[j], q[j]); }
        }
        if (hi[1] - lo[1] > 25.f || lo[1] < -3.f) return 0;
        const float wide = (std::min)(hi[0] - lo[0], hi[2] - lo[2]);
        if (wide > best) { best = wide; widest = prim; }
    }
    if (best < 60.f) return 0;
    result = widest;
    return widest;
}
static bool Build(Forest& f, DWORD shell, const D3DMATRIX& world) {
    DWORD h[8] = {};
    if (!Header(shell, h)) return false;
    const DWORD verts = h[4] & 0xffff, tris = h[6];
    if (!verts || !tris || tris > 4096) return false;
    std::vector<float> p(size_t(verts) * 3);   // world x, z and the shell's height above its base (world units)
    for (DWORD v = 0; v < verts; ++v) {
        float q[3]; if (!SafeCopy(q, reinterpret_cast<const void*>(static_cast<uintptr_t>(h[5]) + v * 32), 12)) return false;
        p[v * 3] = q[0] * world._11 + q[1] * world._21 + q[2] * world._31 + world._41;
        p[v * 3 + 1] = q[0] * world._13 + q[1] * world._23 + q[2] * world._33 + world._43;
        p[v * 3 + 2] = q[1] * world._22;
    }
    std::vector<WORD> ix(size_t(tris) * 3);
    if (!SafeCopy(ix.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(h[7])), ix.size() * 2)) return false;
    for (WORD i : ix) if (i >= verts) return false;
    float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (DWORD v = 0; v < verts; ++v) {
        lo[0] = (std::min)(lo[0], p[v * 3]); hi[0] = (std::max)(hi[0], p[v * 3]);
        lo[1] = (std::min)(lo[1], p[v * 3 + 1]); hi[1] = (std::max)(hi[1], p[v * 3 + 1]);
    }
    if (!std::isfinite(terrain_mesh::DrawnHeight(.5f * (lo[0] + hi[0]), .5f * (lo[1] + hi[1])))) return false;   // the land's grid not read yet
    f.cx = .5f * (lo[0] + hi[0]); f.cz = .5f * (lo[1] + hi[1]);
    f.radius = .5f * (std::max)(hi[0] - lo[0], hi[1] - lo[1]);
    f.trees.clear();
    float base = 12.7f;
    for (const Donor& d : donors) if (d.Ready()) { base = d.height; break; }
    auto canopyAt = [&](float x, float z) {
        float canopy = -1.f;
        for (DWORD t = 0; t < tris && canopy < 0.f; ++t) {
            const float* a = &p[size_t(ix[t * 3]) * 3]; const float* b = &p[size_t(ix[t * 3 + 1]) * 3]; const float* c = &p[size_t(ix[t * 3 + 2]) * 3];
            const float d = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
            if (std::abs(d) < 1e-6f) continue;
            const float u = ((b[1] - c[1]) * (x - c[0]) + (c[0] - b[0]) * (z - c[1])) / d;
            const float w = ((c[1] - a[1]) * (x - c[0]) + (a[0] - c[0]) * (z - c[1])) / d;
            if (u < -1e-4f || w < -1e-4f || u + w > 1.0001f) continue;
            canopy = (std::max)(0.f, u * a[2] + w * b[2] + (1.f - u - w) * c[2]);
        }
        return canopy;
    };
    const int i0 = int(std::floor(lo[0] / spacing)), i1 = int(std::ceil(hi[0] / spacing)), j0 = int(std::floor(lo[1] / spacing)), j1 = int(std::ceil(hi[1] / spacing));
    if (placement == 1) {
        // Blue noise: as many trees as the grid would hold (cells whose centre is under the
        // canopy), at random candidates kept at least min_gap x spacing apart; clumps,
        // clearings and a ragged thinned edge from smooth noise. Seeded by the forest's centre.
        const int seed = int(std::lround(f.cx * 4.f)) * 7919 + int(std::lround(f.cz * 4.f));
        int target = 0;
        for (int i = i0; i <= i1; ++i) for (int j = j0; j <= j1; ++j)
            if (canopyAt((float(i) + .5f) * spacing, (float(j) + .5f) * spacing) >= minCanopy) ++target;
        const float gap = minGap * spacing, gap2 = gap * gap;
        const float cell = (std::max)(gap, 1.f);
        const int gw = int((hi[0] - lo[0]) / cell) + 2, gh = int((hi[1] - lo[1]) / cell) + 2;
        std::vector<std::vector<int>> grid(size_t(gw) * gh);
        const int attempts = target * 40;
        for (int n = 0; n < attempts && int(f.trees.size()) < target; ++n) {
            const float x = lo[0] + Hash(seed, n, 11) * (hi[0] - lo[0]), z = lo[1] + Hash(seed, n, 12) * (hi[1] - lo[1]);
            const float canopy = canopyAt(x, z);
            if (canopy < minCanopy) continue;
            // Clumps and clearings: acceptance from smooth noise at two scales; a ragged edge.
            const float field = .65f * Noise(x, z, clumpScale, seed) + .35f * Noise(x, z, clumpScale * .37f, seed + 1);
            const float edge = edgeBand > 0.f ? (std::min)(1.f, (canopy - minCanopy) / edgeBand) : 1.f;
            const float ragged = edge * (.6f + .8f * Noise(x, z, 9.f, seed + 2));
            const float accept = (1.f - clump + clump * 2.f * field) * (std::min)(1.f, ragged);
            if (Hash(seed, n, 13) > accept) continue;
            const int gx = int((x - lo[0]) / cell), gz = int((z - lo[1]) / cell);
            bool crowded = false;
            for (int a = gx - 1; a <= gx + 1 && !crowded; ++a) for (int b = gz - 1; b <= gz + 1 && !crowded; ++b) {
                if (a < 0 || b < 0 || a >= gw || b >= gh) continue;
                for (int k : grid[size_t(b) * gw + a]) { const float dx = f.trees[k].x - x, dz = f.trees[k].z - z; if (dx * dx + dz * dz < gap2) { crowded = true; break; } }
            }
            if (crowded) continue;
            const float ground = terrain_mesh::DrawnHeight(x, z);
            if (!std::isfinite(ground) || ground < .3f) continue;
            Tree tree;
            tree.x = x; tree.z = z; tree.y = ground;
            const float spread = std::exp(sizeSpread * 1.7f * (Hash(seed, n, 14) + Hash(seed, n, 15) - 1.f));
            tree.scale = (std::min)(maxScale, (std::max)(minScale, canopy * fit / base)) * spread * (.75f + .25f * edge) * (.85f + .3f * field);
            const float an = 6.2831853f * Hash(seed, n, 16);
            tree.c = std::cos(an); tree.s = std::sin(an);
            tree.keep = Hash(seed, n, 17) < .25f;
            tree.pick = Hash(seed, n, 18);
            tree.donor = unsigned(tree.pick * float(donors.size())) % unsigned(donors.size());
            grid[size_t(gz) * gw + gx].push_back(int(f.trees.size()));
            f.trees.push_back(tree);
        }
    }
    else for (int i = i0; i <= i1; ++i) for (int j = j0; j <= j1; ++j) {
        const float x = (float(i) + .5f + (Hash(i, j, 1) - .5f) * jitter) * spacing, z = (float(j) + .5f + (Hash(i, j, 2) - .5f) * jitter) * spacing;
        const float canopy = canopyAt(x, z);
        if (canopy < minCanopy) continue;
        const float ground = terrain_mesh::DrawnHeight(x, z);
        if (!std::isfinite(ground) || ground < .3f) continue;   // outside the land, or under the water
        Tree tree;
        tree.x = x; tree.z = z; tree.y = ground;
        tree.scale = (std::min)(maxScale, (std::max)(minScale, canopy * fit / base)) * (1.f + variation * (2.f * Hash(i, j, 3) - 1.f));
        const float a = 6.2831853f * Hash(i, j, 4);
        tree.c = std::cos(a); tree.s = std::sin(a);
        tree.keep = (i & 1) == 0 && (j & 1) == 0;
        tree.pick = Hash(i, j, 5);
        tree.donor = unsigned(tree.pick * float(donors.size())) % unsigned(donors.size());
        f.trees.push_back(tree);
    }
    // Precompute deterministic per-tree thinning rank in [0, 1).
    // Legacy (thinPriority <= 0): exact Hash(int(x*8), int(z*8), 23).
    // Priority (thinPriority > 0): rank-normalized blend favoring taller/wider canopy trees
    // while keeping exact uniform density keepP at every distance.
    for (Tree& t : f.trees) t.thinRank = Hash(int(t.x * 8.f), int(t.z * 8.f), 23);
    if (thinPriority > 0.f && f.trees.size() > 1) {
        float loS = 1e30f, hiS = -1e30f;
        for (const Tree& t : f.trees) { loS = (std::min)(loS, t.scale); hiS = (std::max)(hiS, t.scale); }
        const float span = hiS - loS;
        std::vector<std::pair<float, size_t>> order;
        order.reserve(f.trees.size());
        for (size_t i = 0; i < f.trees.size(); ++i) {
            const float sNorm = span > 1e-4f ? (f.trees[i].scale - loS) / span : .5f;
            order.emplace_back(f.trees[i].thinRank - thinPriority * sNorm, i);
        }
        std::stable_sort(order.begin(), order.end(), [](const std::pair<float, size_t>& a, const std::pair<float, size_t>& b) { return a.first < b.first; });
        const float invN = 1.f / float(order.size());
        for (size_t rank = 0; rank < order.size(); ++rank)
            f.trees[order[rank].second].thinRank = (float(rank) + .5f) * invN;
    }
    std::stable_sort(f.trees.begin(), f.trees.end(), [](const Tree& a, const Tree& b) { return a.donor < b.donor; });   // one state change per donor
    if (!f.trees.empty()) {
        double sumY = 0.0;
        for (const Tree& t : f.trees) sumY += double(t.y);
        f.cy = float(sumY / double(f.trees.size()));
    } else {
        const float ch = terrain_mesh::DrawnHeight(f.cx, f.cz);
        f.cy = std::isfinite(ch) ? ch : 0.f;
    }
    if (kinds) { AssignKinds(f); f.kindsAt = kindVersion; f.kindsFrame = Frames; }
    else if (donors.size() > 1) AssignKinds(f, false);   // the [forest] donors list only
    f.built = true;
    InterlockedIncrement(&forests);
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"forest-built\",\"frame\":%ld,\"centre\":[%.1f,%.1f],\"size\":[%.1f,%.1f],\"shell_verts\":%lu,\"y_scale\":%.3f,\"trees\":%zu}\n",
            Frames, f.cx, f.cz, hi[0] - lo[0], hi[1] - lo[1], verts, world._22, f.trees.size());
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
    return true;
}
struct DrawItem { const Level* level; float x, y, z, scale, c, s; };
// Both paths submit the same model-space tree and restore the caller's device state.
static bool EmitTrees(IDirect3DDevice7* device, const CpuCamera& cpu,
        const std::vector<DrawItem>& midList, const std::vector<DrawItem>& farList) {
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) || FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) || FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting))) return false;
    IDirectDrawSurface7* savedTexture = nullptr;
    if (FAILED(device->GetTexture(0, &savedTexture))) savedTexture = nullptr;
    DWORD savedRs[10] = {}, savedTs[11] = {};
    for (int k = 0; k < 10; ++k) device->GetRenderState(RS[k], &savedRs[k]);
    for (int k = 0; k < 11; ++k) device->GetTextureStageState(0, TS[k], &savedTs[k]);
    D3DMATRIX view = cpu.View(), projection = cpu.Projection();
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    const Prim* bound = nullptr;
    auto emitList = [&](const std::vector<DrawItem>& list) {
        for (const DrawItem& item : list) {
            D3DMATRIX w = {};
            w._11 = item.scale * item.c; w._13 = -item.scale * item.s; w._22 = item.scale; w._31 = item.scale * item.s; w._33 = item.scale * item.c;
            w._41 = item.x; w._42 = item.y; w._43 = item.z; w._44 = 1.f;
            device->SetTransform(D3DTRANSFORMSTATE_WORLD, &w);
            for (const Prim& q : item.level->prims) {
                if (bound != &q) {
                    device->SetTexture(0, OwnTexture(device, q.texId));
                    for (int k = 0; k < 10; ++k) device->SetRenderState(RS[k], q.rs[k]);
                    for (int k = 0; k < 11; ++k) device->SetTextureStageState(0, TS[k], q.ts[k]);
                    bound = &q;
                }
                reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
                    const_cast<unsigned char*>(q.vb.data()), q.verts, const_cast<WORD*>(q.ib.data()), DWORD(q.ib.size()), 0);
            }
        }
    };
    emitList(midList);
    emitList(farList);
    device->SetTexture(0, savedTexture);
    if (savedTexture) savedTexture->Release();
    for (int k = 0; k < 10; ++k) device->SetRenderState(RS[k], savedRs[k]);
    for (int k = 0; k < 11; ++k) device->SetTextureStageState(0, TS[k], savedTs[k]);
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    return true;
}

// The next pieces are shared by the draw inside the game's own range (Handle) and the one beyond it
// (distant::ConsiderForest), so that a tree is the same on both sides of the handover.
static bool AnyDonor() {
    for (const Donor& d : donors) if (d.Ready()) return true;
    return false;
}
static std::uint64_t KeyOf(DWORD object, const D3DMATRIX& world) {
    return (std::uint64_t(object) << 32) ^ (std::uint64_t(std::uint32_t(std::lround(world._41 * 4.f))) * 2654435761ull) ^
        std::uint64_t(std::uint32_t(std::lround(world._43 * 4.f)));
}
// [forest] kinds: re-pick the models when more single trees have been seen (every 30 frames while on fallback, 120 otherwise).
static void RefreshKinds(Forest& f) {
    const LONG cadence = f.onFallback ? 30 : 120;
    if (kinds && f.kindsAt != kindVersion && Frames - f.kindsFrame >= cadence) { AssignKinds(f); f.kindsAt = kindVersion; f.kindsFrame = Frames; }
}
struct Thinning { float eye[3], start2, fadeStart2, hystPad; bool step, smooth; };
static Thinning ThinningFor(const Forest& f, const CpuCamera& cpu) {
    Thinning n;
    // Camera position (row vectors: view = P x R + t, so P = -t x R^-1).
    for (int j = 0; j < 3; ++j) n.eye[j] = -(cpu.t[0] * cpu.inv[j] + cpu.t[1] * cpu.inv[3 + j] + cpu.t[2] * cpu.inv[6 + j]);
    const float dx = f.cx - n.eye[0], dz = f.cz - n.eye[2];
    const bool thin = thinDistance > 0.f && dx * dx + dz * dz > thinDistance * thinDistance;
    n.step = thin && !(thinSmooth && thinStart > 0.f);
    n.smooth = thinStart > 0.f && !n.step;
    n.start2 = thinStart * thinStart;
    n.hystPad = thinHysteresis > 0.f ? .5f * thinHysteresis : 0.f;
    const float fadeStart = (std::max)(0.f, thinStart - (thinFade + n.hystPad));
    n.fadeStart2 = fadeStart * fadeStart;
    return n;
}
// The tree's drawn scale after thinning, or 0 when it is left out.
static float ThinnedScale(Tree& t, const Thinning& n) {
    if (n.step && !t.keep) return 0.f;
    float scale = t.scale * (n.step ? thinScale : 1.f);
    if (!n.smooth) return scale;
    const float tx = t.x - n.eye[0], tz = t.z - n.eye[2], d2 = tx * tx + tz * tz;
    if (thinHysteresis > 0.f || thinFade > 0.f) {
        if (d2 > n.fadeStart2) {
            const float d = std::sqrt(d2);
            const float keepP = d2 > n.start2 ? (std::max)(thinFloor, n.start2 / d2) : 1.f;
            if (t.thinRank >= thinFloor) {
                const float dCull = thinStart / std::sqrt((std::max)(t.thinRank, 1e-6f));
                const float h = n.hystPad;
                const float dEdge = dCull + h;
                bool keep;
                if (thinHysteresis > 0.f) {
                    if (t.thinVis == 2) keep = d < dCull;
                    else if (t.thinVis == 1) keep = d < dEdge;
                    else keep = d < dCull - h;
                    t.thinVis = keep ? 1 : 0;
                } else {
                    keep = d < dCull;
                }
                if (!keep) return 0.f;
                if (thinFade > 0.f && d > dEdge - thinFade) {
                    const float u = (std::max)(0.f, (std::min)(1.f, (dEdge - d) / thinFade));
                    scale *= u * u * (3.f - 2.f * u);
                }
            } else {
                t.thinVis = 1;
            }
            if (d2 > n.start2) scale *= std::pow(1.f / std::sqrt(keepP), thinGrow);
        } else {
            t.thinVis = 1;
        }
    } else if (d2 > n.start2) {
        const float keepP = (std::max)(thinFloor, n.start2 / d2);
        if (t.thinRank >= keepP) return 0.f;
        scale *= std::pow(1.f / std::sqrt(keepP), thinGrow);
    }
    return scale;
}
static bool InView(const Tree& t, float scale, const CpuCamera& cpu, float& distance) {
    const float centre[3] = {t.x, t.y + 6.f * scale, t.z};
    float v[3];
    for (int k = 0; k < 3; ++k) v[k] = centre[0] * cpu.r[k] + centre[1] * cpu.r[3 + k] + centre[2] * cpu.r[6 + k] + cpu.t[k];
    const float r = 8.f * scale + viewMargin;
    if (v[2] < -r) return false;
    if (std::abs(v[0]) * cpu.cotX > v[2] + r * (cpu.cotX + 1.f)) return false;
    if (std::abs(v[1]) * cpu.cotY > v[2] + r * (cpu.cotY + 1.f)) return false;
    distance = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    return true;
}
// The model and level a tree is drawn with (null: no donor is ready).
static const Level* LevelOf(Tree& t, float distance, bool& mid) {
    const unsigned useIdx = (t.burnt && burntDonorIndex >= 0 && size_t(burntDonorIndex) < donors.size() && donors[burntDonorIndex].Ready())
        ? unsigned(burntDonorIndex) : t.donor;
    const Donor* use = useIdx < donors.size() && donors[useIdx].Ready() ? &donors[useIdx] : nullptr;
    if (!use) for (const Donor& o : donors) if (o.Ready()) { use = &o; break; }
    if (!use) return nullptr;
    bool useFar;
    if (midHysteresis > 0.f) {
        const float mh = .5f * midHysteresis;
        if (t.lodFar == 2) useFar = distance >= midDistance;
        else if (t.lodFar == 0) useFar = distance >= midDistance + mh;
        else useFar = distance >= midDistance - mh;
        t.lodFar = useFar ? 1 : 0;
    } else {
        useFar = distance >= midDistance;
    }
    mid = (!useFar && use->midLevel.Ready()) || !use->farLevel.Ready();
    return mid ? &use->midLevel : &use->farLevel;
}

#include "DistantTrees.inc"

// [forest] distant_forests: the game holds a big forest as one object (class BigForest, a ground-fitted body)
// on the list of every map block it covers, and drops it when the nearest of them is 700 away. Its
// trees then come from the same cache, placement, thinning and models as inside that range.
namespace distant {
struct ForestBody { D3DMATRIX world; DWORD mesh, flags; };
static bool ReadForestBody(DWORD address, ForestBody& out) {
    DWORD b[32];
    if (!Read(address, b, sizeof(b)) || b[0] != 0x009a2e34u || !b[31]) return false;
    float m[12]; memcpy(m, b + 5, sizeof(m));
    for (float v : m) if (!std::isfinite(v)) return false;
    if (m[4] < .05f || m[4] > 4.f || std::abs(m[1]) > .02f || std::abs(m[7]) > .02f ||
        m[9] < 0.f || m[11] < 0.f || m[9] > 5120.f || m[11] > 5120.f || std::abs(m[10]) > 1000.f) return false;
    out.world = {};
    for (int r = 0; r < 4; ++r) memcpy(&out.world._11 + 4 * r, m + 3 * r, 12);
    out.world._44 = 1.f;
    out.mesh = b[31]; out.flags = b[2];
    return true;
}
// The widest shell of a forest's own model, found as in Handle. 0 = this model is no forest.
static DWORD ShellOfMesh(DWORD mesh) {
    DWORD header[5], parts[16];
    if (!Read(mesh, header, sizeof(header)) || !header[3] || header[3] > 16 || !Read(header[4], parts, header[3] * 4)) return 0;
    for (DWORD j = 0; j < header[3]; ++j) {
        DWORD sub[3], first;
        if (!Read(parts[j], sub, sizeof(sub)) || (sub[0] & 1u) || !sub[1] || !Read(sub[2], &first, 4) || !first) continue;
        if (const DWORD shell = ShellOf(first, parts[j])) return shell;
    }
    return 0;
}
// [forest] kinds follows the single trees near a forest, so far as the game has drawn them. Read them
// from the map instead when the forest is built: from afar none has been drawn yet, and the forest would
// change its models on the way in. Same record as Observe's, so a tree drawn later adds nothing.
static bool NoteNeighbours(const Forest& f) {
    bool added = false;
    const int i0 = (std::max)(0, int((f.cx - kindRadius) / 160.f)), i1 = (std::min)(31, int((f.cx + kindRadius) / 160.f));
    const int j0 = (std::max)(0, int((f.cz - kindRadius) / 160.f)), j1 = (std::min)(31, int((f.cz + kindRadius) / 160.f));
    static thread_local DWORD actors[2048];
    for (int i = i0; i <= i1; ++i) for (int j = j0; j <= j1; ++j) {
        DWORD table, cell[3];
        if (!Read(0x00d189d8u + 4 * (32 * i + j), &table, 4) || !Read(table, cell, sizeof(cell)) ||
            !cell[0] || cell[0] > 2048 || !Read(cell[2], actors, cell[0] * 4)) continue;
        for (DWORD k = 0; k < cell[0]; ++k) {
            DWORD a[18], body[32];
            if (!Read(actors[k], a, sizeof(a)) || !PlantedTree(a) || (a[5] >> 20) != DWORD(i) || (a[6] >> 20) != DWORD(j) ||
                !Read(a[16], body, sizeof(body)) || body[0] != 0x009a2974u || !body[31]) continue;
            float at[3]; memcpy(at, body + 14, sizeof(at));
            const float dx = at[0] - f.cx, dz = at[2] - f.cz;
            if (!std::isfinite(at[1]) || !(dx * dx + dz * dz < kindRadius * kindRadius)) continue;
            const int model = ModelOf(body[31]);
            if (model < 0) continue;
            auto& seen = donors[model].seenAt;
            if (seen.size() >= 4096 || std::any_of(seen.begin(), seen.end(), [&](const SeenPos& p) {
                    return std::abs(p.first - at[0]) < 1.5f && std::abs(p.second - at[2]) < 1.5f; })) continue;
            seen.push_back({at[0], at[2], at[1]});
            added = true;
        }
    }
    if (added) InterlockedIncrement(&kindVersion);
    return added;
}
static bool Prepare(Forest& f, DWORD shell, const D3DMATRIX& world) {
    if (!Build(f, shell, world)) return false;
    if (distantForests && kinds && NoteNeighbours(f)) { AssignKinds(f); f.kindsAt = kindVersion; f.kindsFrame = Frames; }
    return true;
}
// The distance of the nearest block that lists this forest: of those in view, which is what the game goes by, and of all.
static void ForestDistance(DWORD address, const DWORD a[18], float& visible, float& nearest) {
    static thread_local DWORD actors[2048];
    const int hx = int(a[5] >> 20), hz = int(a[6] >> 20);
    nearest = visible;
    for (int i = hx - 1; i <= hx + 1; ++i) for (int j = hz - 1; j <= hz + 1; ++j) {
        DWORD table, cell[3];
        if (i < 0 || j < 0 || i > 31 || j > 31 || !(landDistance[i][j] > 0.f || blockDistance[i][j] > 0.f) ||
            !Read(0x00d189d8u + 4 * (32 * i + j), &table, 4) || !Read(table, cell, sizeof(cell)) || !cell[0] || cell[0] > 2048 ||
            !Read(cell[2], actors, cell[0] * 4) || std::find(actors, actors + cell[0], address) == actors + cell[0]) continue;
        if (blockDistance[i][j] > 0.f) visible = (std::min)(visible, blockDistance[i][j]);
        if (landDistance[i][j] > 0.f) nearest = (std::min)(nearest, landDistance[i][j]);
    }
    nearest = (std::min)(nearest, visible);
}
static void ConsiderForest(const CpuCamera& cpu, DWORD address, const DWORD a[18], float distance, std::vector<Candidate>& list) {
    for (const Stand& s : stands) if (s.actor == address) return;
    if ((a[2] & 0x10000u) || !a[16]) return;
    ForestBody body;
    if (!ReadForestBody(a[16], body) || (body.flags & 0x10u) ||
        std::abs(body.world._41 - float(a[5]) / 6553.6f) > .15f || std::abs(body.world._43 - float(a[6]) / 6553.6f) > .15f) return;
    // Alight or scorched: as a single tree, it shrinks as it heats up and is not drawn healthy past its flames.
    const float unburnt = Unburnt(address, a);
    bool reserved = (a[9] & 0x100u) != 0;
    // The game goes by the nearest block in view, and so does the handover. How far a forest has thinned out goes by
    // the nearest of all: that one does not jump when a block leaves the view.
    float visible = distance, nearest;
    ForestDistance(address, a, visible, nearest);
    stands.push_back({address, body.world._41, body.world._43, nearest, reserved, 0, 0, 0});
    const int index = int(stands.size()) - 1;
    if (!(unburnt > 0.f) || visible <= (reserved ? 700.f - Claim : 660.f) || (!reserved && nearest >= 700.f + distantRange)) return;
    const std::uint64_t key = KeyOf(a[16], body.world);
    auto it = cache.find(key);
    if (it == cache.end() || !it->second.built) {
        // Never drawn since the land was loaded: built here from the same model, one a frame. One that
        // cannot be built fails early and does not count, or it would hold up all those behind it.
        if (reserved || forestBuilds || !AnyDonor()) return;
        const DWORD shell = ShellOfMesh(body.mesh);
        if (!shell) { ++forestUnknown; return; }
        if (it == cache.end()) it = cache.emplace(key, Forest()).first;
        if (!Prepare(it->second, shell, body.world)) { ++forestUnknown; return; }
        ++forestBuilds;
    }
    Forest& f = it->second;
    if (f.lastFrame == Frames) { reserved = true; stands[index].native = f.shown; }
    else if (!reserved) RefreshKinds(f);
    const Thinning thinning = ThinningFor(f, cpu);
    // The order in which thinning takes trees goes on past 700: those left there have ranks below share.
    const float share = thinning.smooth ? (std::max)(thinFloor, (std::min)(1.f, thinning.start2 / (700.f * 700.f))) : 1.f;
    for (Tree& t : f.trees) {
        const float scale = ThinnedScale(t, thinning);
        if (scale <= 0.f) continue;
        const float rank = std::clamp(1.f - t.thinRank / share, 0.f, 1.f), reach = Reach(t.scale, rank, distantRange);
        const float age = Age(reserved ? visible : nearest, reach, rank, reserved);
        float away;
        if (!(age < 1.f) || !InView(t, scale, cpu, away)) continue;
        bool mid;
        const Level* level = LevelOf(t, away, mid);
        if (!level) break;
        ++stands[index].kept;
        list.push_back({{level, t.x, t.y, t.z, scale * unburnt, t.c, t.s}, age, reach,
            DWORD(t.x * 6553.6f), DWORD(t.z * 6553.6f), reserved, index});
    }
}
} // namespace distant

// Called by the whole-object route before it submits a rigid primitive. True when
// the draw is a forest shell, now hidden (the trees are drawn once a frame).
static bool Handle(IDirect3DDevice7* device, DWORD address, DWORD submesh, const D3DMATRIX& world, const CpuCamera& cpu, HRESULT& result) {
    if (!enabled || hideOnly) return false;
    const DWORD shell = ShellOf(address, submesh);
    if (!shell) return false;
    if (!AnyDonor()) { InterlockedIncrement(&waiting); return false; }
    DWORD object = 0;
    SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    // The matrix passed in went through the camera and back. Beyond the game's range only the object's own is
    // at hand: use it here too, or the last bits could make another key and other trees of the same forest.
    distant::ForestBody body;
    const bool own = distantForests && distant::ReadForestBody(object, body) &&
        std::abs(body.world._41 - world._41) < .5f && std::abs(body.world._43 - world._43) < .5f;
    const D3DMATRIX& placed = own ? body.world : world;
    Forest& f = cache[KeyOf(object, placed)];
    if (!f.built && !distant::Prepare(f, shell, placed)) { InterlockedIncrement(&waiting); return false; }
    result = S_OK;
    InterlockedIncrement(&shellsHidden);
    if (f.lastFrame == Frames) return true;
    f.lastFrame = Frames;
    f.shown = 0;
    RefreshKinds(f);
    if (f.trees.empty()) return true;
    const Thinning thinning = ThinningFor(f, cpu);
    static thread_local std::vector<DrawItem> midList, farList;
    midList.clear(); farList.clear();
    LONG thinned = 0;
    for (Tree& t : f.trees) {
        const float scale = ThinnedScale(t, thinning);
        if (scale <= 0.f) { ++thinned; continue; }
        float dist;
        if (!InView(t, scale, cpu, dist)) continue;
        bool mid;
        const Level* level = LevelOf(t, dist, mid);
        if (!level) break;
        (mid ? midList : farList).push_back({level, t.x, t.y, t.z, scale, t.c, t.s});
    }
    if (midList.empty() && farList.empty()) {
        InterlockedExchangeAdd(&treesThinned, thinned);
        perf_sections::NoteForest(0, thinned);
        return true;
    }
    if (!EmitTrees(device, cpu, midList, farList)) return true;
    const LONG midCount = LONG(midList.size()), farCount = LONG(farList.size()), drawn = midCount + farCount;
    f.shown = drawn;
    InterlockedExchangeAdd(&treesDrawn, drawn);
    InterlockedExchangeAdd(&treesMidDrawn, midCount);
    InterlockedExchangeAdd(&treesFarDrawn, farCount);
    InterlockedExchangeAdd(&treesThinned, thinned);
    perf_sections::NoteForest(drawn, thinned);
    return true;
}
static void LogCounters(LONG frame) {
    if (!enabled || !LogFile) return;
    int midLevel = 0, farLevel = 0;
    for (const Donor& d : donors) { midLevel += d.midLevel.Ready() ? 1 : 0; farLevel += d.farLevel.Ready() ? 1 : 0; }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"forest-trees\",\"frame\":%ld,\"forests\":%ld,\"trees_drawn\":%ld,\"trees_mid\":%ld,\"trees_far\":%ld,\"trees_thinned\":%ld,\"shells_hidden\":%ld,\"waiting\":%ld,\"donors_mid\":%d,\"donors_far\":%d,\"cache\":%zu}\n",
        frame, forests, treesDrawn, treesMidDrawn, treesFarDrawn, treesThinned, shellsHidden, waiting, midLevel, farLevel, cache.size());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
} // namespace forest_trees
