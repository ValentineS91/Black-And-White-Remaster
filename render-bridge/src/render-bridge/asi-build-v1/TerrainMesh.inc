// The landscape drawn from the bridge's own mesh ([mesh] enabled=1; a section of its own, because Capture.ps1
// appends its own [terrain] section and only the first one is read).
//
// The game draws each 16x16-cell block on its 10-unit grid with one diagonal
// per cell, chosen by a flag in the block data (cell word +6, bit 0x80: set =
// diagonal (r+1,c)-(r,c+1), clear = (r,c)-(r+1,c+1); bit 0x200 = cell not
// drawn; index build 0x876910 and ground height 0x803090, runblack 1.42).
// Ridges therefore zig-zag, cliff edges are sawtooth and silhouettes angular.
//
// Here every marked landscape draw (submissions 1 and 2, main pass) is drawn
// from a mesh of its block instead, built once per block from the one global
// height field (terrain_heights, filled from the game's block data; a block's
// altitudes are read again on each draw and its mesh rebuilt if they change):
//  - per cell a diagonal ([mesh] diagonal: 0 the game's flag,
//    1 the one joining the corners with the smaller height difference,
//    2 the one whose midpoint lies nearer a Catmull-Rom estimate of the cell
//    centre from the 4x4 neighbourhood, ties by rule 1);
//  - each of the two triangles is a cubic Bezier triangle (PN-triangle style)
//    through the three grid heights, with edge tangents from the grid
//    gradient, monotone-limited (no bumps beyond the corner heights along an
//    edge), and replaced by the edge's own slope where the slope angle turns
//    sharply at the node ([mesh] crease, degrees), so
//    cliffs stay planar and their edges sharp;
//  - split [mesh] fine times per side (1 = only better diagonals).
// Each shared edge's curve depends only on the edge's two nodes and their
// neighbours in the global field, and edge points are evaluated by one edge
// function, so cells and blocks meet exactly (no cracks). Grid heights are
// reproduced exactly; [mesh] max_dev softly limits how far the
// surface may leave the game's own triangles (where objects stand).
// Vertex normals average the faces round a vertex, split where the faces of
// two cells differ by more than [mesh] split_angle (creases stay sharp
// in shading as well). The page UVs are an affine map of world position
// fitted to the game's own vertices; the vertex colour is the game's at the
// grid nodes, with its specular (the shore fade). The sea-floor lowering is
// applied to the node heights (see H). Only the cells the game's own draw
// covers are submitted (a block is drawn once per texture: page, and decals
// such as building shadows over a few cells), from IndexedAtCaller so the draw
// keeps the shadow-role scope the game's draw would have had. The block is
// found from the game's vertex buffer (vertex r*17+c is node (r,c)). Draws the
// mesh cannot serve (no block, no UV fit, mirrored pass, other submissions)
// keep the game's geometry. [mesh] compare=1 builds and logs node heights
// against the game's vertices but draws the game's geometry.
namespace seabed_mesh { static float GroundAt(int gx, int gz); static void EnsureSmoothed(); static bool CoversCell(int i, int j); }
namespace terrain_mesh {
static bool enabled = false;
// [mesh] worker (TerrainWorker.inc): block meshes built on a worker thread.
static bool workerOn = false;
// [mesh] shape=1 (25 Nov 2026, needs worker=1): the land's shape round each vertex in the vertex colour's RGB (the
// game's baked lighting there is not used by the terrain material): R curvature at 10-30 units, G at 40-70 units
// (0.5 + 0.5 * clamp(mean of (h - h0) / d^2 over the rings, in units per cell^2, / shape_range); above 0.5 = a
// hollow), B openness (1 - mean over 8 directions of the sine of the highest horizon within 80 units). Read by the
// renderer's rtx.bwTerrainShape. 0 = the game's colour (old).
static bool shapeOn = false;
static float shapeRangeMid = 1.f, shapeRangeLarge = .35f;
// [mesh] rock_field=R (18 Dec 2026, needs worker=1; game units, 0 = off, old): a wide, smooth "rock edge" field in
// the vertex colour's red (byte 0..255 = 0..1), read by the renderer's rtx.bwTerrainRockField. Rock at each grid node
// from its steepest neighbour (1 - smoothstep(rock_field_lo, rock_field_hi, up component of that slope), the
// renderer's own steep test), then a Gaussian blur over about R units: 1 inside rock, 0.5 near its edge, 0 about R out
// in the grass. Green and blue are left as they are. Overrides shape=1's red.
static float rockFieldRadius = 0.f, rockFieldLo = .62f, rockFieldHi = .82f;
// [mesh] rock_field_inside=Ri (18 Dec 2026; game units, 0 = off, old): a two-sided field instead of the blur. Each
// node is rock or not (rock share 0.5 or more); red = 0.5 at the rock edge, falling to 0 rock_field units outside
// and rising to 1 rock_field_inside units inside (distance to the nearest node of the other kind, then a 3 x 3
// binomial smoothing), so the renderer can place a band mostly outside the rock with a short reach inside.
// [mesh] rock_field_game=1 (0 = off, old): the rock share also counts the game's own ground table: the landscape
// file's country tables (two materials and a blend per country and altitude) with each material judged rock or
// not from its own texture (average colour saturation below 0.40, brightest channel 50..200, and luminance
// contrast (deviation / mean) at least 0.18: streaked rock, not smooth plains or snow), looked up per node
// with the file's country (cell word +6, low 4 bits) and altitude, 3 x 3 mean, rock from rock_field_game_lo..hi. The table's rock share also goes to the
// vertex colour's green (0..1) for the renderer's rtx.bwTerrainRockFieldGame. The land is recognised by its block
// count and block-centre altitudes against Data\Landscape\Land1-5.lnd; no match = slope only.
static float rockFieldInside = 0.f;
// [mesh] rock_field_fine=1 (19 Dec 2026; 0 = off, old): each node's rock also counts the fine surface the renderer
// shades (the mesh's own heights at fine steps, central differences): the steepest fine point within half a cell
// of the node, judged by rock_field_lo..hi like the renderer's slope test. A small slab or step whose face is steep
// only on the fine surface (the game's node-to-node slope is gentle) is then rock, so it gets a band too.
static bool rockFieldFine = false;
// [mesh] rock_field_scale=s (19 Dec 2026; 0 = off, old; needs rock_field_inside): the band's reach outside the rock
// follows the size of the rock it belongs to: s x the depth of the nearest rock node (its distance to the rock's edge,
// so about half the width of a small slab and the full reach at a big cliff), between one cell and rock_field. Grass
// far from stone and round single steep bumps gets a narrow collar, not the cliff's wide band.
static float rockFieldScale = 0.f;
static bool rockGameOn = false;
static float rockGameLo = .25f, rockGameHi = .45f;   // [mesh] rock_field_game_lo / _hi: 3 x 3 mean table share -> rock
namespace rock_ground {
struct Land {
    LONG blocks = 0;
    std::vector<std::array<int, 3>> centres;   // grid x, grid z, altitude byte
    int countries = 0, materials = 0, rockMaterials = 0;
    std::vector<unsigned char> table;          // [country * 256 + altitude]: rock share 0..255
    std::vector<unsigned char> country;        // [gz * Side + gx]: the file's country per node (255 = no block)
    std::vector<unsigned char> share;          // [gz * Side + gx]: the table's rock share per node from the file
};
static Land lands[5];
static volatile LONG active = -1;   // index into lands, or -1
// Same layout as tools/terrain/lnd.py (own reading of the format).
static bool Read(FILE* f, Land& L) {
    DWORD h[263] = {};
    if (fread(h, sizeof(h), 1, f) != 1 || h[0] < 9 || h[0] > 1025 || h[257] < 1 || h[257] > 64 ||
        h[258] < 1 || h[258] > 32 || h[259] != 2520 || h[260] != 131074 || h[261] != 3076 || h[262] > 4096) return false;
    L.blocks = LONG(h[0]);
    for (DWORD i = 0; i < h[262]; ++i) {
        DWORD desc[5] = {};
        if (fread(desc, sizeof(desc), 1, f) != 1 || desc[4] < 4 || desc[4] > (1u << 25) ||
            fseek(f, LONG(desc[4]) - 4, SEEK_CUR)) return false;
    }
    const int Side = terrain_heights::Side;
    std::vector<unsigned char> altFile(size_t(Side) * Side, 0);
    L.country.assign(size_t(Side) * Side, 255);
    for (LONG i = 1; i < L.blocks; ++i) {
        unsigned char data[2520];
        if (fread(data, sizeof(data), 1, f) != 1) return false;
        DWORD bx, bz;
        memcpy(&bx, data + 2324, 4); memcpy(&bz, data + 2328, 4);
        if (bx >= 32 || bz >= 32) return false;
        L.centres.push_back({int(16 * bx + 8), int(16 * bz + 8), int(data[8 * (8 * 17 + 8) + 4])});
        for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
            const size_t at = size_t(16 * bz + c) * Side + 16 * bx + r;
            if (L.country[at] != 255) continue;
            altFile[at] = data[8 * (r * 17 + c) + 4];
            L.country[at] = data[8 * (r * 17 + c) + 6] & 15;
        }
    }
    std::vector<DWORD> tables(size_t(h[258]) * 768);
    for (DWORD c = 0; c < h[258]; ++c) {
        DWORD pad;
        if (fread(&pad, 4, 1, f) != 1 || fread(&tables[c * 768], 4 * 768, 1, f) != 1) return false;
    }
    std::vector<unsigned char> rock(h[257], 0);
    std::vector<unsigned short> tex(65536);
    for (DWORD m = 0; m < h[257]; ++m) {
        unsigned short pad;
        if (fread(&pad, 2, 1, f) != 1 || fread(tex.data(), 2 * 65536, 1, f) != 1) return false;
        double sum[3] = {}, l1 = 0, l2 = 0;
        for (unsigned short t : tex) {
            const int r = (t >> 10) & 31, g = (t >> 5) & 31, b = t & 31;
            sum[0] += r; sum[1] += g; sum[2] += b;
            const double l = .299 * r + .587 * g + .114 * b;
            l1 += l; l2 += l * l;
        }
        double mx = 0, mn = 1e9;
        for (double& v : sum) { v *= 255.0 / 31.0 / 65536.0; mx = (std::max)(mx, v); mn = (std::min)(mn, v); }
        const double sat = (mx - mn) / (std::max)(mx, 1.0);
        const double mean = l1 / 65536.0, contrast = std::sqrt((std::max)(0.0, l2 / 65536.0 - mean * mean)) / (std::max)(mean, 1e-3);
        rock[m] = sat < .40 && contrast >= .18 && mx > 50 && mx < 200;
        L.rockMaterials += rock[m];
    }
    DWORD kmax = 1;
    for (DWORD c = 0; c < h[258]; ++c) for (int a = 0; a < 256; ++a) kmax = (std::max)(kmax, tables[c * 768 + a * 3 + 2]);
    const float kscale = kmax > 1 ? 255.f : 1.f;
    L.countries = int(h[258]); L.materials = int(h[257]);
    L.table.assign(size_t(L.countries) * 256, 0);
    for (int c = 0; c < L.countries; ++c) for (int a = 0; a < 256; ++a) {
        const DWORD* t = &tables[c * 768 + a * 3];
        const float k = (std::min)(1.f, float(t[2]) / kscale);
        const float v = (t[0] < h[257] && rock[t[0]] ? k : 0.f) + (t[1] < h[257] && rock[t[1]] ? 1.f - k : 0.f);
        L.table[c * 256 + a] = (unsigned char)std::lround(255.f * (std::min)(1.f, v));
    }
    L.share.assign(size_t(Side) * Side, 0);
    for (size_t i = 0; i < L.share.size(); ++i)
        if (L.country[i] < L.countries && altFile[i] >= 4) L.share[i] = L.table[L.country[i] * 256 + altFile[i]];
    return L.centres.size() >= 8;
}
static void Load() {
    wchar_t dir[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, dir, MAX_PATH) >= MAX_PATH - 32) return;
    wchar_t* slash = wcsrchr(dir, L'\\');
    if (!slash) return;
    slash[1] = 0;
    for (int i = 0; i < 5; ++i) {
        if (!lands[i].table.empty()) continue;
        wchar_t path[MAX_PATH] = {};
        swprintf_s(path, L"%lsData\\Landscape\\Land%d.lnd", dir, i + 1);
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"rb")) continue;
        Land L;
        bool ok = false;
        try { ok = Read(f, L); } catch (...) { ok = false; }
        fclose(f);
        if (ok) lands[i] = std::move(L);
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-rock-ground\",\"land\":%d,\"ok\":%d,\"countries\":%d,\"materials\":%d,\"rock_materials\":%d}\n",
                i + 1, ok ? 1 : 0, lands[i].countries, lands[i].materials, lands[i].rockMaterials);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
}
// alt: the altitude bytes ([gz * Side + gx]) just filled from the game.
static void Identify(const unsigned char* alt, const unsigned short* flags, int cells, LONG count) {
    LONG found = -1;
    for (int i = 0; i < 5; ++i) {
        const Land& L = lands[i];
        if (L.table.empty() || L.blocks != count) continue;
        size_t ok = 0;
        for (const auto& q : L.centres) ok += alt[q[1] * terrain_heights::Side + q[0]] == q[2];
        if (ok * 10 >= L.centres.size() * 9) { found = i; break; }
    }
    if (found != active && LogFile) {
        // How far the game's live country bits (cell word +6) agree with the file's.
        long same = 0, total = 0;
        if (found >= 0) for (int gz = 0; gz < cells; ++gz) for (int gx = 0; gx < cells; ++gx) {
            const unsigned char c = lands[found].country[gz * terrain_heights::Side + gx];
            if (c == 255) continue;
            ++total; same += (flags[gz * cells + gx] & 15) == c;
        }
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"terrain-mesh-rock-ground-land\",\"land\":%ld,\"country_same\":%ld,\"cells\":%ld}\n", found >= 0 ? found + 1 : 0L, same, total);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    InterlockedExchange(&active, found);
}
} // namespace rock_ground
static int workerRing = 2;
static int workerFill = 0;   // optional idle fill up to this total cache occupancy, never evict
// [mesh] worker_fill_all=1 (18 Dec 2026, off = old): the idle fill aims at every land block of the current land (up to
// cache - 16), at any fine level, nearest to the camera first, with [mesh] worker_fill_mb (default 64) for the fill's
// retained buffers instead of the fixed 64 MB. Logs terrain-mesh-fill-done when the pass ends.
static bool workerFillAll = false;
static size_t workerFillMb = 64;
static thread_local bool onWorker = false;   // this thread is the mesh worker: it never rebuilds the shared arrays
static SRWLOCK fieldLock = SRWLOCK_INIT;     // the worker reads altitude, cellFlags and field under it (shared)
// Refused memory (29 Dec 2026). The game is a 32-bit process and can run out of address space. An allocation then
// throws std::bad_alloc, and one that nobody catches ends the game: on the mesh worker nobody did. Now each step of
// the terrain mesh that allocates gives up that step alone, leaves its state as it was and calls NoteRefused: a
// block keeps the mesh it has, or shows the game's own terrain (the route of every draw the mesh cannot serve),
// and is tried again RefusedRetry frames later. worker::Relieve then pauses the work done ahead of need.
static const LONG RefusedRetry = 240;        // bridge frames
static volatile LONG refusedCount = 0;       // both threads, never reset
// The log lock, or false after a short wait: a log line elsewhere can ask for a ground height (and so end up here)
// while its own thread holds the lock, which would wait for ever.
static bool TryLogLock() {
    for (int k = 0; k < 40; ++k) { if (TryAcquireSRWLockExclusive(&LogLock)) return true; Sleep(k < 32 ? 0 : 1); }
    return false;
}
static void NoteRefused(const char* what, int bx, int bz) {
    static volatile LONG logNext = 0;        // at most one line per 600 frames; "refused" carries the total
    const LONG total = InterlockedIncrement(&refusedCount), now = Frames, next = logNext;
    if (!LogFile || now < next || InterlockedCompareExchange(&logNext, now + 600, next) != next) return;
    const auto space = bw_address_space::Measure();
    if (!TryLogLock()) { InterlockedExchange(&logNext, next); return; }
    fprintf(LogFile, "{\"event\":\"terrain-mesh-refused\",\"frame\":%ld,\"camera\":%ld,\"what\":\"%s\",\"block\":[%d,%d],\"worker\":%d,\"refused\":%ld,\"free_mb\":%lu,\"largest_free_mb\":%lu}\n",
        now, bw_capture::CameraFrameNow(), what, bx, bz, onWorker ? 1 : 0, total, DWORD((space.freeLow + space.freeHigh) >> 20),
        DWORD((std::max)(space.largestLow, space.largestHigh) >> 20));
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// [mesh] fail_alloc_every=N (test only; 0 = off): every Nth AllocPoint, each beside an allocation of the terrain mesh,
// throws as a refused allocation does. fail_alloc_until=F: only up to camera frame F (0 = no end), to see the recovery.
static LONG failAllocEvery = 0, failAllocUntil = 0;
static void AllocPoint() {
    static volatile LONG points = 0;
    if (failAllocEvery <= 0 || (failAllocUntil > 0 && bw_capture::CameraFrameNow() > failAllocUntil)) return;
    if (InterlockedIncrement(&points) % failAllocEvery == 0) throw std::bad_alloc();
}
static LONG settingsVersion = 1;
static int fine = 4;
static int diagonal = 2;
static bool smooth = true;
static float creaseHi = 50.f;   // degrees
static float maxDev = 0.f;
static float splitCos = 0.766f;   // cos 40 degrees
static int cacheBlocks = 160;
static LONG statsFrame = 2000;
static bool compare = false;   // [mesh] compare=1: build and compare with the game's vertices, but draw the game's geometry
static bool holes = false;   // [mesh] holes=1: leave out cells with flag 0x200 (the game does so only at LOD state +0x934 == 0)
static volatile LONG replaced = 0, kept = 0;
static const char* why = "";   // the last draw's outcome (for [dump])
static LONG keptLog = 0;        // [mesh] kept_log (diagnostic; see NoteKept)
static bool vertexHash = false;  // [mesh] vertex_hash=1 (diagnostic, 18 Dec 2026): log an FNV-1a hash of each built block's vertices and indices, and its build time
static volatile LONG refusedBlock = 0, refusedFit = 0, refusedShape = 0, builds = 0, cachedFit = 0, variantsMade = 0;
// The submission of the marked draw on its way to IndexedAtCaller (0 = none).
static thread_local unsigned pending = 0;
struct Pending {
    explicit Pending(unsigned submission) { pending = enabled ? submission : 0u; }
    ~Pending() { pending = 0; }
};
static const int Cells = terrain_heights::Side - 1;   // 512
static unsigned short cellFlags[Cells * Cells];       // [gz * Cells + gx]: the game's cell word +6
static LONG flagsCount = -1;
static DWORD flagsFirst = 0;

struct Vertex { float x, y, z, nx, ny, nz; DWORD diffuse, specular; float u, v; };
// The game's vertex layout less the screen position: its specular colour
// carries the shore fade (alpha 0 below altitude 2, 0x874AA0), as in the old path.
static const DWORD Fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;

static float Smoothstep(float a, float b, float x) {
    const float t = (std::min)(1.f, (std::max)(0.f, (x - a) / (std::max)(b - a, 1e-6f)));
    return t * t * (3.f - 2.f * t);
}
// The game's altitude bytes at every grid node (filled with the cell flags).
static unsigned char altitude[terrain_heights::Side * terrain_heights::Side];
// Idle prefetch can overlap Refresh() and a synchronous build on a camera cut.
// Give that job immutable inputs, and keep it out of the mutable contour caches.
// The shore field and diagnostic settings remain protected by fieldLock.
struct FillInput {
    unsigned char alt[sizeof(altitude)];
    unsigned short flags[Cells * Cells];
    float scale, shapeHeights[33 * 33];
    LONG version;
};
static thread_local const FillInput* fillInput = nullptr;
static bool shoreDirty = true;
static int Alt(int gx, int gz) {
    using terrain_heights::Side;
    gx = (std::max)(0, (std::min)(Side - 1, gx)); gz = (std::max)(0, (std::min)(Side - 1, gz));
    return (fillInput ? fillInput->alt : altitude)[gz * Side + gx];
}
static float Scale() {
    if (fillInput) return fillInput->scale;
    return terrain_heights::filledScale > 0 ? terrain_heights::filledScale : .67f;
}
// Height as the game draws it and places objects: altitudes below 4 at 0, sea
// level (0x874AA0, 0x803090).
static float Game(int gx, int gz) { const int a = Alt(gx, gz); return a >= 4 ? a * Scale() : 0.f; }
// [mesh] inland_only=1: the mesh draws only cells whose four corners are at
// altitude 4 or more. Every cell touching lower ground (the shore) stays on
// the pre-mesh path: the game's own triangles, converted as before the mesh
// (height cache writes, sea-floor lowering, the old seabed and cut). Mesh
// edges shared with a shore cell are the game's flat edge.
static bool inlandOnly = false;
static bool ShoreCell(int i, int j) {
    return (std::min)((std::min)(Alt(i, j), Alt(i + 1, j)), (std::min)(Alt(i, j + 1), Alt(i + 1, j + 1))) < 4;
}
// [mesh] shore_mesh=1 (with inland_only=1 and shore_field; 18 Nov 2026): the
// shore cells the game draws are drawn by the mesh too, split [mesh] fine
// times, at the game's own planar heights (altitude below 4 at sea level, the
// game's diagonal) squashed toward the water by the smooth shore height:
// y = game x smoothstep(0, shore_squash, field), and just under the water where
// the field is below zero (the renderer cuts those pixels; the seabed shows).
// The ground thus meets the water exactly on the field's zero line, with no
// step (the shading-only cut left the kept beach as a ledge above the water).
// Points on an edge shared with an inland cell keep the inland cell's height
// (the game's flat edge), so the two never crack. The game's land/sea verdict
// per node is the field's sign, so no lagoon dries and no flat floods.
static bool shoreMesh = false;
// [mesh] shore_continuous=R (10 Dec 2026, with shore_field; 0 = off, old): low ground on the land side of the
// field's zero line rises from the water at slope R at most (world units per unit of distance to the zero
// line, found by marching out from the point). The waterline stays where the field puts it (water up to
// the altitude-4 ring, shore_min_water); only the drawn ground behind it changes. Before, the shore mesh met
// the inland mesh's 2.68 beach within a few units of the water: from the low camera of the opening cutscene
// (eye 1 above the sea) the beach stood as a sand wall with the sea mirroring the sky under it. 2001
// spreads that rise over a whole cell (about 0.27). One rule of position for every fine point (shore and
// inland alike, so shared edges cannot crack); ground higher than shore_continuous_top (default 2.7, the
// altitude-4 beach) fades out of it over shore_continuous_fade (default 2) so cliffs keep their shape.
// [mesh] shore_continuous_at=F-T:R,... (diagnostic): over camera frames F..T the value is R.
static float shoreContinuous = 0.f, shoreContinuousSet = 0.f, shoreContinuousTop = 2.7f, shoreContinuousFade = 2.f;
static LONG continuousAtFrom[16] = {}, continuousAtTo[16] = {}; static float continuousAtValue[16] = {}; static int continuousAtCount = 0;
// [mesh] shore_normals=1 (18 Nov 2026): vertices touching shore cells (drawn by shore_mesh on the
// game's planar triangles) take their normal from the drawn heights smoothed over about one cell
// (two box passes), not from the flat game facets that read as sand-coloured pyramids at low sun.
// 0 = as before.
static bool shoreNormals = false;
static float shoreSquash = 1.5f;
// [mesh] shore_lift=L (21 Nov 2026, with shore_mesh): shore ground on the land side of the
// field's zero line is at least L x smoothstep(0, shore_squash, field) above the water. The
// game's nodes below altitude 4 lie at sea level, so land the field keeps (between them and the
// zero line) lay exactly in the sea plane: the water surface covered it in straight-edged
// patches along the game's facets, invisible by day but mirroring the orange sky at dusk (the
// red wedges on beaches). 0 = as before.
static float shoreLift = 0.f;
// [mesh] shore_slope=S (8 Dec 2026, with shore_mesh; 0 = off, old): shore ground crosses the water
// in step with the field: S x field just round its zero line (down to -shore_slope_depth below it,
// default 0.5; above it at least min(S x field, the squashed ground's own height before the squash)).
// Before, ground where the field is below zero lay at a flat -waterline_depth and rose steeply where
// it is above (the squash is flat at zero), so in each fine triangle across the waterline the drawn
// ground met the water right beside its under-water corner: the water's edge ran along the fine grid
// (straight segments, 2.5-unit stairs: the Land 1 lake's octagon) instead of the field's smooth zero
// line, and the steep rise just behind it read as a dark rim at the bank. The renderer cuts ground
// where the field is below zero whatever its depth, so only the crossing moves.
static float shoreSlope = 0.f, shoreSlopeDepth = .5f;
// [mesh] shore_smooth=1 (19 Nov 2026, with shore_mesh): shore cells take the smooth
// surface the inland mesh uses (the same cubic patches over the game's altitudes)
// instead of the game's planar triangles, before the squash toward the water. The
// planar triangles were straight-edged facets on beaches at low sun: whole game
// triangles turned from the sun went dark (shadow rays and the bent shading normal
// follow the drawn triangle, not the smoothed normal). 0 = planar (old).
static bool shoreSmooth = false;
// The cells either side of the axis edge P -> P + d; true if one is shore.
static bool BoundaryEdge(int px, int pz, int dx, int dz) {
    if (dz == 0) { const int i = (std::min)(px, px + dx); return ShoreCell(i, pz - 1) || ShoreCell(i, pz); }
    if (dx == 0) { const int j = (std::min)(pz, pz + dz); return ShoreCell(px - 1, j) || ShoreCell(px, j); }
    return false;
}
static std::vector<WORD> shoreIndices;   // the game's triangles of shore cells, for the pre-mesh path
static bool cellLog = false;   // [mesh] cell_log
// [mesh] shore_fill=1 (with inland_only=1): a shore cell of a mesh-drawn block
// for which the game's draw has no triangle, and which the seabed mesh does
// not cover either, was a hole (the sea showed through at the beach). The
// bridge adds the cell itself, as the game would draw it: two flat triangles
// on the game's grid heights (0 below altitude 4) and its diagonal flag, with
// the game's node colours and this draw's page UV map, as screen vertices
// appended to the game's vertex buffer, so they take the pre-mesh path with
// the draw's own shore triangles (same conversion, lowering, mark and
// material) and share their grid vertices exactly.
static bool shoreFill = false;
// [mesh] shore_fill=2 (20 Nov 2026): only the uncovered shore cells reaching behind the near plane are filled (in world
// space); the planar screen-space fill of cells the game culled made straight-edged red wedges on beaches at dusk.
static bool shoreFillNearOnly = false;
static std::vector<unsigned char> shoreVertices;   // the game's vertices plus the filled cells' (TL, 32 bytes each)
static DWORD shoreVertexCount = 0;                 // 0: the draw's own vertex buffer serves
static volatile LONG filledCells = 0, fillNear = 0;
// The shore. Below altitude 4 the ground is the bridge's sea floor exactly as
// before the mesh (commit 7deeb20): the seabed mesh's own field,
// seabed_mesh::GroundAt - the game's heights lowered by the sea floor's depth
// by distance from land, blurred together with the land ([sea]
// seabed_smooth passes) - the same field the seabed mesh is built from (at
// [sea] seabed_below under it). The mesh's own node there is that field,
// capped [mesh] waterline_depth under the water (below the renderer's
// shallows cut, so the seabed mesh is what shows, as before, and nothing lies
// in the plane of the water). The smooth mesh owns altitude 4 and above and
// joins that field across the altitude-3/4 ring.
static float waterlineDepth = .03f;
// Before the mesh, every landscape draw wrote its drawn heights into the
// height cache (terrain_heights::Record: 0 below altitude 4) after the sea
// floor's lowering had been computed from the raw altitudes and before the
// seabed mesh was built, so the seabed field saw sea level under all the
// ground in view. The mesh draws record nothing; this does the same once per
// sea-floor version: lowering from raw altitudes, field from drawn heights.
static LONG drawnFor = -3;
static void BuildShore() {
    using namespace terrain_heights;
    if (inlandOnly || seabedCount < 0 || drawnFor == seabedCount) return;   // inland_only: the old path records
    for (int i = 0; i < Side * Side; ++i) if (altitude[i] < 4 && std::isfinite(heights[i])) heights[i] = 0.f;
    drawnFor = seabedCount;
}
static float H(int gx, int gz) {
    const int a = Alt(gx, gz);
    if (a >= 4) return a * Scale();
    if (inlandOnly || !(terrain_heights::seabedDepth > 0)) return 0.f;   // as the game
    seabed_mesh::EnsureSmoothed();
    return (std::min)(seabed_mesh::GroundAt(gx, gz), -waterlineDepth);
}
static void FillFlagsLocked();
static void FillFlags() {
    using namespace terrain_heights;
    if (onWorker || (flagsCount == filledCount && flagsFirst == filledFirst)) return;
    AcquireSRWLockExclusive(&fieldLock);
    FillFlagsLocked();
    ReleaseSRWLockExclusive(&fieldLock);
}
static volatile LONG neighEpoch = 1;
static LONG blockRefreshStamp[32 * 32] = {};
static void FillFlagsLocked() {
    using namespace terrain_heights;
    memset(cellFlags, 0, sizeof(cellFlags));
    memset(altitude, 0, sizeof(altitude));
    memset(blockRefreshStamp, 0, sizeof(blockRefreshStamp));
    shoreDirty = true;
    InterlockedIncrement(&neighEpoch);
    __try {
        const LONG count = *reinterpret_cast<const volatile LONG*>(0x00e9cd70);
        for (LONG i = 1; i < count && i < 1025; ++i) {
            const unsigned char* block = *reinterpret_cast<const unsigned char* const*>(0x00e9c564 + 4 * i);
            if (!block) continue;
            const float x0 = *reinterpret_cast<const float*>(block + 0x90c);
            const float z0 = *reinterpret_cast<const float*>(block + 0x910);
            if (!std::isfinite(x0) || !std::isfinite(z0)) continue;
            const int bx = int(std::lround(x0 / Cell)), bz = int(std::lround(z0 / Cell));
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                const int gx = bx + r, gz = bz + c;
                if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) continue;
                altitude[gz * Side + gx] = block[8 * (r * 17 + c) + 4];
                if (r < 16 && c < 16 && gx < Cells && gz < Cells)
                    cellFlags[gz * Cells + gx] = *reinterpret_cast<const unsigned short*>(block + 8 * (r * 17 + c) + 6);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    flagsCount = filledCount; flagsFirst = filledFirst;
    if (rockGameOn) rock_ground::Identify(altitude, cellFlags, Cells, filledCount);
}
// [mesh] shore_field=R (18 Nov 2026; world units, 0 = off): a smooth shore
// height in the vertex alpha of every landscape vertex (the game's shore
// triangles, the mesh, the shore fill and the seabed), read by the renderer
// (rtx.bwTerrainShoreField, the same R) for the land/sea cut, wet band and
// foam instead of the facet height. Field at grid node: (altitude -
// shore_pivot) x scale x shore_gain, blurred (shore_blur passes of 3x3
// binomial), then held on the game's side of the water: at least +shore_min
// where the altitude is 4 or more (drawn as land), at most -shore_min below
// (drawn at sea level). Anywhere else: bilinear between the nodes. Every
// node keeps the game's land/sea verdict, so no lagoon dries and no flat
// floods, while the zero line runs smoothly between nodes, rounding corners,
// instead of hugging the grid. Alpha = 0.5 + 0.5 * clamp(height / R).
static float fieldRange = 0.f, fieldPivot = 3.5f, fieldGain = 2.f, fieldMin = .15f;
// [mesh] shore_min_water=W (8 Dec 2026; default: shore_min, the old rule): water nodes (altitude
// below 4) are held at most -W instead of -shore_min. Small or shallow water (the Land 1 lake:
// altitudes 2-3 under cliffs, blurred field -0.15..-1) sat inside the renderer's waterline band
// (bwSeaEdgeSoft 0.2), so whole cells between a water node and a land node read as wet sand and
// foam: the lake's north-east end and its tree island were sand where 2001 shows water up to the
// altitude-4 nodes. W = 1 moves the zero line next to the land node, as in 2001, on every shore.
static float fieldMinWater = -1.f;
// [mesh] shore_land_alt=A (11 Dec 2026; default 4, old): in the field's land/sea verdict a node of altitude A or more
// is land. The game lays every node below altitude 4 at sea level, but its sea fades out by altitude (half opacity
// at about 2.5): ground of altitude 3 reads as dry in 2001 (the Land 4 Japanese crop fields, the Land 1 valley sand
// beside its pool). With 4 those nodes were held under water: inland water spread over them, and on every beach
// the zero line sat next to the altitude-4 node, where the game's ground is already up to 2.7 above the sea, so the
// shore ground was drawn far under the game's (figures floated by up to 1.5). With 3 (and shore_pivot 2.5) the
// zero line runs between the game's sea-level nodes and the drawn rise over the next cell follows the game's.
static int fieldLandAlt = 4;
// [mesh] shore_land_max=M (8 Dec 2026; 0 = off, old): a land node (altitude 4 or more) with a water node among
// its eight neighbours holds a field of at most M (never below shore_min). The blur carries the heights of tall
// ground behind the shore into the field, so on a cliff shore the altitude-4 node at the water's edge had a field
// of 20-40 against the water node's -1: the zero line ran 2-4 % of a cell from the water node and the whole cell
// up to the cliff foot was drawn as land (a beach-wide pale sand/grass strip between the water and the cliff,
// where 2001 draws its water up to that node and shows only a narrow brown edge). Beach nodes have fields of
// about 0.5-1.5 already, so M near 1 moves the cliff shores to mid-cell and leaves beaches nearly as they were.
// shore_land_max_at=F-T:M,... (diagnostic): over capture camera frames F..T the value is M.
static float fieldLandMax = 0.f, fieldLandMaxSet = 0.f;
static LONG landMaxFrom[16] = {}, landMaxTo[16] = {}; static float landMaxValue[16] = {}; static int landMaxCount = 0;
// [mesh] shore_alt_max=A (8 Dec 2026; altitude units, 0 = off, old): pre-blur cap on land node altitudes
// (altitude >= 4) before computing (effAlt - shore_pivot) x scale x shore_gain and running the shore_blur passes.
// Gentle beaches (alt = 0..8) stay bit-identical at shore_alt_max=8; steep cliff shores (e.g. Land 3 channels
// jumping 2 -> 4 -> 60 -> 140) no longer bleed +40 cliff height into shore nodes during the 2-pass blur,
// pulling the zero-crossing smoothly back without the diagonal/axial saw-tooth variance of post-blur shore_land_max.
// shore_alt_max_at=F-T:A,... (diagnostic): over capture camera frames F..T the value is A.
static float fieldAltMax = 0.f, fieldAltMaxSet = 0.f;
static LONG altMaxFrom[16] = {}, altMaxTo[16] = {}; static float altMaxValue[16] = {}; static int altMaxCount = 0;
static LONG fieldVersion = 0;   // bumped when shore_land_max_at or shore_alt_max_at changes the field (the seabed rebuilds its vertex alpha)
static LONG gridDumpAt = 0; static wchar_t gridDumpPath[MAX_PATH] = {};   // [mesh] grid_dump (diagnostic; see GridDumpNote)
static int fieldBlur = 2;
static int fieldPoolMax = 0;      // [mesh] shore_pool_max (EnsureField)
static bool fieldCubic = false;   // [mesh] shore_cubic
static std::vector<float> field;
static LONG fieldCount = -3; static DWORD fieldFirst = 0;
static void BuildField();
static void EnsureField() {
    static LONG retryAt = 0;   // after a refused allocation: the frame of the next try
    if (onWorker) return;
    FillFlags();
    if (!shoreDirty && fieldCount == flagsCount && fieldFirst == flagsFirst && !field.empty()) return;
    if (retryAt && Frames < retryAt) return;
    try { AllocPoint(); BuildField(); }
    catch (...) {
        // Memory refused: this land's last field serves meanwhile. Another land's does not (FieldAt: land everywhere).
        if (fieldCount != flagsCount || fieldFirst != flagsFirst) {
            AcquireSRWLockExclusive(&fieldLock); field.clear(); ReleaseSRWLockExclusive(&fieldLock);
        }
        retryAt = Frames + RefusedRetry;
        NoteRefused("shore-field", -1, -1);
        return;
    }
    if (retryAt) {   // what was built meanwhile (blocks, seabed colours) is built again
        AcquireSRWLockExclusive(&fieldLock); retryAt = 0; ++fieldVersion; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock);
    }
}
// Throws if memory is refused, with the field as it was.
static void BuildField() {
    using namespace terrain_heights;
    std::vector<float> a(size_t(Side) * Side), b(a.size());
    const float k = Scale() * fieldGain;
    const float activeAltMax = fieldAltMax;
    const float altCap = activeAltMax > 0.f ? (std::max)(activeAltMax, 4.f) : 0.f;
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
        const unsigned char rawAlt = altitude[z * Side + x];
        float effAlt = float(rawAlt);
        if (altCap > 0.f && rawAlt >= 4) effAlt = (std::min)(effAlt, altCap);
        a[size_t(z) * Side + x] = (effAlt - fieldPivot) * k;
    }
    auto at = [&](const std::vector<float>& v, int x, int z) {
        x = (std::max)(0, (std::min)(Side - 1, x)); z = (std::max)(0, (std::min)(Side - 1, z));
        return v[size_t(z) * Side + x];
    };
    for (int pass = 0; pass < fieldBlur; ++pass) {
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            b[size_t(z) * Side + x] = .25f * at(a, x - 1, z) + .5f * at(a, x, z) + .25f * at(a, x + 1, z);
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x)
            a[size_t(z) * Side + x] = .25f * at(b, x, z - 1) + .5f * at(b, x, z) + .25f * at(b, x, z + 1);
    }
    // [mesh] shore_pool_max=N (22 Nov 2026; 0 = off): a sea node group (altitude below 4, 8-connected) of at most N
    // nodes wholly inside land, away from the edge of the grid, takes the land verdict: single cells dipping just
    // under the sea were small hard-edged pools of water on beaches. Larger water and anything touching the edge
    // (unloaded blocks read as sea) keep the game's verdict.
    std::vector<unsigned char> pool;
    if (fieldPoolMax > 0) {
        pool.assign(size_t(Side) * Side, 0);
        std::vector<unsigned char> seen(pool.size(), 0);
        std::vector<int> group, stack;
        for (int z0 = 0; z0 < Side; ++z0) for (int x0 = 0; x0 < Side; ++x0) {
            const size_t i0 = size_t(z0) * Side + x0;
            if (seen[i0] || altitude[i0] >= fieldLandAlt) continue;
            group.clear(); stack.assign(1, int(i0)); seen[i0] = 1;
            bool open = false;
            while (!stack.empty()) {
                const int i = stack.back(); stack.pop_back();
                if (int(group.size()) <= fieldPoolMax) group.push_back(i);
                const int x = i % Side, z = i / Side;
                if (x == 0 || z == 0 || x == Side - 1 || z == Side - 1) open = true;
                for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, nz = z + dz;
                    if (nx < 0 || nz < 0 || nx >= Side || nz >= Side) continue;
                    const size_t n = size_t(nz) * Side + nx;
                    if (seen[n] || altitude[n] >= fieldLandAlt) continue;
                    seen[n] = 1; stack.push_back(int(n));
                }
            }
            if (!open && int(group.size()) <= fieldPoolMax) for (int i : group) pool[size_t(i)] = 1;
        }
    }
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
        float& v = a[size_t(z) * Side + x];
        const bool land = altitude[z * Side + x] >= fieldLandAlt || (!pool.empty() && pool[size_t(z) * Side + x]);
        v = land ? (std::max)(v, fieldMin) : (std::min)(v, -(fieldMinWater >= 0.f ? fieldMinWater : fieldMin));
    }
    if (fieldLandMax > 0.f) {   // [mesh] shore_land_max
        const float m = (std::max)(fieldLandMax, fieldMin);
        auto water = [&](int x, int z) {
            if (x < 0 || z < 0 || x >= Side || z >= Side) return false;
            return altitude[z * Side + x] < fieldLandAlt && (pool.empty() || !pool[size_t(z) * Side + x]);
        };
        for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) {
            if (water(x, z) || altitude[z * Side + x] < fieldLandAlt) continue;
            bool shore = false;
            for (int dz = -1; dz <= 1 && !shore; ++dz) for (int dx = -1; dx <= 1; ++dx) if (water(x + dx, z + dz)) { shore = true; break; }
            if (shore) { float& v = a[size_t(z) * Side + x]; v = (std::min)(v, m); }
        }
    }
    AcquireSRWLockExclusive(&fieldLock);
    field.swap(a);
    fieldCount = flagsCount; fieldFirst = flagsFirst; shoreDirty = false;
    ReleaseSRWLockExclusive(&fieldLock);
}
static float FieldAt(float x, float z) {
    using terrain_heights::Side;
    if (field.empty()) return fieldRange;   // memory was refused (EnsureField): land, as FieldAlpha
    const float fx = x / terrain_heights::Cell, fz = z / terrain_heights::Cell;
    if (!(fx > -2.f && fz > -2.f && fx < Side + 1.f && fz < Side + 1.f)) return -fieldRange;   // off the land: open sea
    const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
    const float tx = fx - x0, tz = fz - z0;
    auto node = [&](int gx, int gz) {
        gx = (std::max)(0, (std::min)(Side - 1, gx)); gz = (std::max)(0, (std::min)(Side - 1, gz));
        return field[size_t(gz) * Side + gx];
    };
    // Bilinear (default): never beyond its cell's corners, so a cell whose four
    // nodes are all water (or all land) is wholly water (land), as the game
    // has it. [mesh] shore_cubic=1: Catmull-Rom (smoother, but it overshoots:
    // narrow channels came out as dry ground at sea level).
    if (!fieldCubic) {
        const float a = node(x0, z0) + (node(x0 + 1, z0) - node(x0, z0)) * tx;
        const float b = node(x0, z0 + 1) + (node(x0 + 1, z0 + 1) - node(x0, z0 + 1)) * tx;
        return a + (b - a) * tz;
    }
    auto w = [](float t, float k[4]) {
        const float t2 = t * t, t3 = t2 * t;
        k[0] = -.5f * t3 + t2 - .5f * t; k[1] = 1.5f * t3 - 2.5f * t2 + 1.f;
        k[2] = -1.5f * t3 + 2.f * t2 + .5f * t; k[3] = .5f * t3 - .5f * t2;
    };
    float wx[4], wz[4];
    w(tx, wx); w(tz, wz);
    float sum = 0;
    for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) sum += wx[i] * wz[j] * node(x0 - 1 + i, z0 - 1 + j);
    return sum;
}
// Vertex alpha for world position (x, z); landOnly: never below +shore_min/2
// (cells the game draws as land throughout).
static unsigned char FieldAlpha(float x, float z, bool landOnly) {
    EnsureField();
    float v = field.empty() ? fieldRange : FieldAt(x, z);
    if (landOnly) v = (std::max)(v, .5f * fieldMin);
    const float a = .5f + .5f * (std::max)(-1.f, (std::min)(1.f, v / fieldRange));
    return static_cast<unsigned char>(a * 255.f + .5f);
}
static bool FieldOn() { return fieldRange > 0.f; }
static unsigned short Flags(int gx, int gz) {
    return gx >= 0 && gz >= 0 && gx < Cells && gz < Cells ? (fillInput ? fillInput->flags : cellFlags)[gz * Cells + gx] : 0;
}
// 0: diagonal (i,j)-(i+1,j+1); 1: (i+1,j)-(i,j+1).
static int GameDiagonal(int i, int j) { return (Flags(i, j) & 0x80) ? 1 : 0; }
static int Chosen(int i, int j) {
    if (diagonal == 0) return GameDiagonal(i, j);
    const float h00 = H(i, j), h10 = H(i + 1, j), h01 = H(i, j + 1), h11 = H(i + 1, j + 1);
    const float dA = std::abs(h00 - h11), dB = std::abs(h10 - h01);
    const int byDifference = dA < dB - 1e-4f ? 0 : dB < dA - 1e-4f ? 1 : GameDiagonal(i, j);
    if (diagonal == 1) return byDifference;
    // Catmull-Rom estimate of the centre from the 4x4 neighbourhood.
    static const float w[4] = {-1.f / 16, 9.f / 16, 9.f / 16, -1.f / 16};
    float c = 0;
    for (int b = 0; b < 4; ++b) {
        float row = 0;
        for (int a = 0; a < 4; ++a) row += w[a] * H(i - 1 + a, j - 1 + b);
        c += w[b] * row;
    }
    const float eA = std::abs(.5f * (h00 + h11) - c), eB = std::abs(.5f * (h10 + h01) - c);
    if (std::abs(eA - eB) < .05f) return byDifference;
    return eA < eB ? 0 : 1;
}
// The game places objects on its own flat triangles, and the other diagonal
// moves the cell centre by half the cell's twist: the game's diagonal is kept
// where that exceeds [mesh] diag_max.
static float diagMax = 1.5f;
// [mesh] diag_steep=1: diag_max applies only to walkable cells (the mean of
// the corners' game slopes under walk_slope + 10 degrees); on cliffs, where
// nothing stands, the chosen diagonal is used, so a cliff foot running across
// the grid does not keep the game's sawtooth of flat and steep triangles.
static bool diagSteep = false;
static float NodeAngle(int gx, int gz);
static float walkSlope = 30.f;
static int Diagonal(int i, int j) {
    const int game = GameDiagonal(i, j), chosen = Chosen(i, j);
    if (chosen == game) return game;
    if (diagSteep && .25f * (NodeAngle(i, j) + NodeAngle(i + 1, j) + NodeAngle(i, j + 1) + NodeAngle(i + 1, j + 1)) > walkSlope + 10.f)
        return chosen;
    const float twist = Game(i, j) + Game(i + 1, j + 1) - Game(i + 1, j) - Game(i, j + 1);
    return .5f * std::abs(twist) > diagMax ? game : chosen;
}
// Height derivative at node P along the edge to P + d (per edge length).
static float Tangent(int px, int pz, int dx, int dz) {
    const float hp = H(px, pz);
    const float s = H(px + dx, pz + dz) - hp;
    if (!smooth) return s;
    const float sb = hp - H(px - dx, pz - dz);
    // Gradient from a smoothed stencil (centred differences over one and two
    // cells, averaged across three rows): the byte altitudes step by 0.67 and
    // single-cell differences alternate, which rippled the surface.
    float gx = 0, gz = 0;
    for (int k = -1; k <= 1; ++k) {
        const float w = k ? .25f : .5f;
        gx += w * (.3f * (H(px + 1, pz + k) - H(px - 1, pz + k)) + .1f * (H(px + 2, pz + k) - H(px - 2, pz + k)));
        gz += w * (.3f * (H(px + k, pz + 1) - H(px + k, pz - 1)) + .1f * (H(px + k, pz + 2) - H(px + k, pz - 2)));
    }
    float t = gx * float(dx) + gz * float(dz);
    // Monotone limit: no turn against the edge's own slope and at most three
    // times it, but a slope may run on through a flat altitude step.
    const float step = Scale();
    if (t * s < 0.f) t = 0.f;
    else if (std::abs(s) < step) t = (std::max)(-step, (std::min)(step, t));
    else if (std::abs(t) > 3.f * std::abs(s)) t = 3.f * s;
    // Crease: the slope angle turns sharply at the node (a cliff's lip or
    // foot), not merely a steep slope that steepens.
    const float run = terrain_heights::Cell * std::sqrt(float(dx * dx + dz * dz));
    const float turn = std::abs(std::atan(s / run) - std::atan(sb / run)) * (180.f / 3.14159265f);
    const float c = Smoothstep(.6f * creaseHi, creaseHi, turn);
    return t + (s - t) * c;
}
static float overshoot = .3f;
// [mesh] cliff_split=A (8 Dec 2026; degrees, 0 = off, old): at a fine vertex where triangles flatter than A from
// level (ground) meet triangles steeper than A (cliff), and the two groups' mean normals differ by more than A,
// each triangle takes its own group's normal there (ground with ground and cliff with cliff stay averaged, as
// split_angle=180 keeps them). Before, every vertex along a cliff foot (or lip) averaged the near-vertical face
// with the beach or grass beside it, so the bottom fine row of each cliff cell was shaded, classed and projected
// as a ~45-degree slope: a smeared band along every foot whose top edge, one fine step in from the foot, jumped
// from cell to cell where the foot follows the grid (Land 2's cliff-foot teeth). Grouping per triangle, not per
// cell, also separates a steep and a flat triangle of one cell on faces diagonal to the grid.
static float cliffSplit = 0.f, cliffSplitSet = 0.f;
// [mesh] cliff_split_at=F-T:A,... (diagnostic): over camera frames F..T cliff_split is A (same-run comparisons);
// the block meshes are rebuilt at each switch.
static LONG cliffAtFrom[16] = {}, cliffAtTo[16] = {}; static float cliffAtValue[16] = {}; static int cliffAtCount = 0;
// [mesh] diag_steep_at=F-T:0|1,... (diagnostic): the same for diag_steep.
static LONG steepAtFrom[16] = {}, steepAtTo[16] = {}; static float steepAtValue[16] = {}; static int steepAtCount = 0; static bool diagSteepSet = false;
// Inner Bezier control heights of the edge P -> P + d.
static void EdgeControls(int px, int pz, int dx, int dz, float& nearP, float& nearQ) {
    const int qx = px + dx, qz = pz + dz;
    if (inlandOnly && BoundaryEdge(px, pz, dx, dz)) {   // the game's flat edge
        const float hp = H(px, pz), hq = H(qx, qz);
        nearP = hp + (hq - hp) / 3.f; nearQ = hq - (hq - hp) / 3.f;
        return;
    }
    nearP = H(px, pz) + Tangent(px, pz, dx, dz) / 3.f;
    nearQ = H(qx, qz) + Tangent(qx, qz, -dx, -dz) / 3.f;
}
static float EdgePoint(int px, int pz, int dx, int dz, float t) {
    float b1, b2;
    EdgeControls(px, pz, dx, dz, b1, b2);
    const float s = 1.f - t, hp = H(px, pz), hq = H(px + dx, pz + dz);
    const float h = s * s * s * hp + 3.f * s * s * t * b1 + 3.f * s * t * t * b2 + t * t * t * hq;
    // No ringing beyond the edge's own heights ([mesh] overshoot).
    return (std::max)((std::min)(hp, hq) - overshoot, (std::min)((std::max)(hp, hq) + overshoot, h));
}
// Cubic Bezier triangle over grid nodes A, B, C at barycentric (wa, wb, wc).
static float Triangle(const int A[2], const int B[2], const int C[2], float wa, float wb, float wc) {
    float ab, ba, bc, cb, ca, ac;
    EdgeControls(A[0], A[1], B[0] - A[0], B[1] - A[1], ab, ba);
    EdgeControls(B[0], B[1], C[0] - B[0], C[1] - B[1], bc, cb);
    EdgeControls(C[0], C[1], A[0] - C[0], A[1] - C[1], ca, ac);
    const float ha = H(A[0], A[1]), hb = H(B[0], B[1]), hc = H(C[0], C[1]);
    const float e = (ab + ba + bc + cb + ca + ac) / 6.f, v = (ha + hb + hc) / 3.f;
    const float centre = e + .5f * (e - v);
    const float h = ha * wa * wa * wa + hb * wb * wb * wb + hc * wc * wc * wc +
        3.f * (ab * wa * wa * wb + ba * wa * wb * wb + bc * wb * wb * wc + cb * wb * wc * wc + ca * wc * wc * wa + ac * wc * wa * wa) +
        6.f * centre * wa * wb * wc;
    const float lo = (std::min)(ha, (std::min)(hb, hc)) - overshoot, hi = (std::max)(ha, (std::max)(hb, hc)) + overshoot;
    return (std::max)(lo, (std::min)(hi, h));
}
static void Locate(int X, int F, int& i, int& a) {
    i = X >= 0 ? X / F : -((-X + F - 1) / F);
    a = X - i * F;
}
// Raw surface height at fine point (X, Z) (F fine steps per cell).
static float Surface(int X, int Z, int F) {
    int i, a, j, b;
    Locate(X, F, i, a); Locate(Z, F, j, b);
    if (a == 0 && b == 0) return H(i, j);
    const float u = float(a) / F, v = float(b) / F;
    if (b == 0) return EdgePoint(i, j, 1, 0, u);
    if (a == 0) return EdgePoint(i, j, 0, 1, v);
    const int n00[2] = {i, j}, n10[2] = {i + 1, j}, n01[2] = {i, j + 1}, n11[2] = {i + 1, j + 1};
    if (Diagonal(i, j) == 0) {
        if (a == b) return EdgePoint(i, j, 1, 1, u);
        return a > b ? Triangle(n00, n10, n11, 1.f - u, u - v, v) : Triangle(n00, n11, n01, 1.f - v, u, v - u);
    }
    if (a + b == F) return EdgePoint(i + 1, j, -1, 1, v);
    return a + b < F ? Triangle(n00, n10, n01, 1.f - u - v, u, v) : Triangle(n10, n11, n01, 1.f - v, u + v - 1.f, 1.f - u);
}
// The game's own (planar) triangles at (X, Z): where its objects stand.
static float GameSurface(int X, int Z, int F) {
    int i, a, j, b;
    Locate(X, F, i, a); Locate(Z, F, j, b);
    const float u = float(a) / F, v = float(b) / F;
    const float h00 = Game(i, j), h10 = Game(i + 1, j), h01 = Game(i, j + 1), h11 = Game(i + 1, j + 1);
    if (GameDiagonal(i, j) == 0)
        return u >= v ? h00 + (h10 - h00) * u + (h11 - h10) * v : h00 + (h11 - h01) * u + (h01 - h00) * v;
    return u + v <= 1.f ? h00 + (h10 - h00) * u + (h01 - h00) * v : h11 + (h11 - h01) * (u - 1.f) + (h11 - h10) * (v - 1.f);
}
// Slope of the game's ground at a node, degrees.
static float NodeAngle(int gx, int gz) {
    const float sx = .5f * (Game(gx + 1, gz) - Game(gx - 1, gz)), sz = .5f * (Game(gx, gz + 1) - Game(gx, gz - 1));
    return std::atan(std::sqrt(sx * sx + sz * sz) / terrain_heights::Cell) * (180.f / 3.14159265f);
}
// Bilinear over the point's cell (on a cell edge only the edge's nodes count,
// so both cells agree).
template <class Fn> static float Bilinear(int X, int Z, int F, Fn&& fn) {
    int i, a, j, b;
    Locate(X, F, i, a); Locate(Z, F, j, b);
    const float u = float(a) / F, v = float(b) / F;
    float sum = (1 - u) * (1 - v) * fn(i, j);
    if (u > 0) sum += u * (1 - v) * fn(i + 1, j);
    if (v > 0) sum += (1 - u) * v * fn(i, j + 1);
    if (u > 0 && v > 0) sum += u * v * fn(i + 1, j + 1);
    return sum;
}
static float SlopeAt(int X, int Z, int F) { return Bilinear(X, Z, F, NodeAngle); }
// On walkable ground (the game's slope under [mesh] walk_slope degrees, above
// the shore band) the surface stays within about [mesh] walk_dev of the
// game's flat triangles, where objects stand; steep faces are left free.
static float walkDev = .5f;
static float DryWeight(int gx, int gz) { return Alt(gx, gz) >= 4 ? 1.f : 0.f; }
static float FieldAt(float x, float z);
static void EnsureField();
// Fine point (X, Z) touches only shore cells (shore_mesh draws it itself).
static bool ShoreOnlyPoint(int X, int Z, int F) {
    int i, a, j, b;
    Locate(X, F, i, a); Locate(Z, F, j, b);
    for (int di = (a == 0 ? -1 : 0); di <= 0; ++di) for (int dj = (b == 0 ? -1 : 0); dj <= 0; ++dj)
        if (!ShoreCell(i + di, j + dj)) return false;
    return true;
}
static float ShoreHeight(int X, int Z, int F) {
    EnsureField();
    const float step = terrain_heights::Cell / F;
    const float f = FieldAt(X * step, Z * step);
    if (!(f > 0.f)) return shoreSlope > 0.f ? (std::min)(-waterlineDepth, (std::max)(shoreSlope * f, -shoreSlopeDepth)) : -waterlineDepth;
    const float base = shoreSmooth ? (std::max)(0.f, Surface(X, Z, F)) : GameSurface(X, Z, F);
    const float h = (std::max)(base, shoreLift) * Smoothstep(0.f, shoreSquash, f);
    return shoreSlope > 0.f ? (std::max)(h, (std::min)(shoreSlope * f, (std::max)(base, shoreLift))) : h;
}
// [mesh] contour_smooth=R (8 Dec 2026; cells, 0 = off, old): on steep ground (the large-scale slope above
// [mesh] contour_slope degrees, default 40, faded in over 15 degrees) each fine point's height is the tent-weighted
// mean of the surface along the contour through it (perpendicular to the gradient of the grid heights smoothed over
// about three cells), out to R cells either side. A cliff face running diagonal to the grid is a staircase of cells,
// each split by its own diagonal into a steep and a twisted triangle; whole one-cell triangles turned from the sun
// were the dark slanted "pillars" (Land 2). Averaging along the contour turns the staircase into one face while the
// profile across the face (lip, foot) is kept. Points touching a shore cell are left alone (shorelines, shore_slope).
// [mesh] contour_shift=D (cells, default 0.7; 0 = no hold): see ContourSmoothed.
static float contourSmooth = 0.f, contourSmoothSet = 0.f, contourSlope = 40.f, contourShift = .7f;
static float contourTan = 0.83909963f;   // std::tan(contourSlope * pi / 180), updated in Configure
static bool contourSpireGuard = true;   // [mesh] contour_spire_guard=1 (default): restrict contour_smooth / cliff_normal_smooth to planar cliff walls, preserving narrow spires/fins
static float cliffNormalSmooth = 0.f, cliffNormalSmoothSet = 0.f;   // [mesh] cliff_normal_smooth=0..1: align cliff-face horizontal normals toward large-scale cliff gradient
// [mesh] contour_smooth_at=F-T:R,... (diagnostic): over camera frames F..T contour_smooth is R (same-run comparisons).
// [mesh] cliff_normal_smooth_at=F-T:S,... (diagnostic): over camera frames F..T cliff_normal_smooth is S.
// [mesh] contour_all_cells=F-T (diagnostic): over camera frames F..T every non-shore cell of each mesh draw is drawn.
static LONG contourAllFrom = 0, contourAllTo = -1;
static volatile LONG contourPoints = 0;   // fine points moved (log)
static LONG contourAtFrom[16] = {}, contourAtTo[16] = {}; static float contourAtValue[16] = {}; static int contourAtCount = 0;
static LONG cliffSmoothAtFrom[16] = {}, cliffSmoothAtTo[16] = {}; static float cliffSmoothAtValue[16] = {}; static int cliffSmoothAtCount = 0;
// Height gradient at a node (units per unit), from the smoothed stencil Tangent uses, averaged over the 3x3 nodes round it.
static void NodeGradient(int px, int pz, float& gx, float& gz) {
    gx = gz = 0.f;
    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
        const float wn = (dx ? .5f : 1.f) * (dz ? .5f : 1.f) / 4.f;
        const int x = px + dx, z = pz + dz;
        for (int k = -1; k <= 1; ++k) {
            const float w = (k ? .25f : .5f) * wn;
            gx += w * (.3f * (H(x + 1, z + k) - H(x - 1, z + k)) + .1f * (H(x + 2, z + k) - H(x - 2, z + k)));
            gz += w * (.3f * (H(x + k, z + 1) - H(x + k, z - 1)) + .1f * (H(x + k, z + 2) - H(x + k, z - 2)));
        }
    }
    gx /= terrain_heights::Cell; gz /= terrain_heights::Cell;
}
// The raw surface at every fine point and the node gradients, made lazily per cell/node and kept while the land's
// heights and the mesh settings are unchanged (stamp: Version() and the altitude edits seen by Refresh): the contour
// mean reads a dozen surface points per steep fine point, which evaluated directly made block builds ~10x slower.
static volatile LONG surfEpoch = 1;
static volatile LONG64 buildTicks = 0;
static int surfF = 0;
// Height caches in tiles (18 Dec 2026). The surface cache (here) and the Limited() cache were each one contiguous
// block of (512 F + 1)^2 floats (67 MB at fine 8, filled at once, no allocation check) in a 32-bit process near its
// address-space limit. Both are now tiles of TileCells x TileCells cells (TileCells * F fine points a side; 64 KB at
// fine 8), allocated on first use with no exception, NAN-filled, kept for reuse. A tile that cannot be allocated (or
// is over [mesh] cache_mb, the budget per cache in MB, 0 = none) is simply not cached: the value is computed
// directly, which is what the cache would have held, so heights are bit-identical either way. Logged once.
static const int TileCells = 16, TileSide = Cells / TileCells + 1;   // the extra tile row holds the last fine points
static int cacheBudgetMb = 0;
static volatile LONG cacheAllocFailed = 0;
static volatile LONG tileRetryAt = 0;   // a tile was refused: no other is asked for before this frame (each point would ask)
static void* TileAlloc(size_t bytes) {
    if (Frames < tileRetryAt) return nullptr;
    void* p = malloc(bytes);
    if (!p) { InterlockedExchange(&tileRetryAt, Frames + RefusedRetry); NoteRefused("height-cache", -1, -1); }
    return p;
}
static void NoteCacheFallback(const char* which) {
    if (cacheAllocFailed || !LogFile || !TryAcquireSRWLockExclusive(&LogLock)) return;   // no wait: asked for at every point
    if (InterlockedExchange(&cacheAllocFailed, 1)) { ReleaseSRWLockExclusive(&LogLock); return; }
    fprintf(LogFile, "{\"event\":\"terrain-mesh-cache-fallback\",\"frame\":%ld,\"cache\":\"%s\",\"note\":\"tile not allocated; values computed directly\"}\n", Frames, which);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// Surface tiles are shared by the main thread and the mesh worker: installed once with a compare-exchange, never
// freed while the land's fine level stands (contents are reused under the per-cell stamps).
struct SurfTile { LONG stamp[TileCells * TileCells]; float v[1]; };
static SurfTile* volatile surfTiles[TileSide * TileSide] = {};
static volatile LONG surfTileCount = 0;
static std::vector<float> gradX, gradZ;
static std::vector<LONG> gradStamp;
static LONG SurfStampNow();
static void SurfCacheAlloc(int F) {
    using terrain_heights::Side;
    for (auto& t : surfTiles) { free(const_cast<SurfTile*>(t)); t = nullptr; }
    surfTileCount = 0;
    surfF = F;
    try { gradX.assign(size_t(Side) * Side, 0.f); gradZ.assign(size_t(Side) * Side, 0.f); gradStamp.assign(size_t(Side) * Side, 0); }
    catch (...) { gradX.clear(); gradZ.clear(); gradStamp.clear(); NoteCacheFallback("gradient"); }
}
static size_t TileBytes(size_t perPoint, int F) { const size_t tp = size_t(TileCells) * F; return tp * tp * perPoint; }
static SurfTile* SurfTileAt(int tx, int tz, int F, bool make) {
    SurfTile* volatile& slot = surfTiles[tz * TileSide + tx];
    SurfTile* t = slot;
    if (t || !make) return t;
    const size_t bytes = offsetof(SurfTile, v) + TileBytes(sizeof(float), F);
    if (cacheBudgetMb > 0 && size_t(surfTileCount + 1) * bytes > size_t(cacheBudgetMb) << 20) { NoteCacheFallback("surface"); return nullptr; }
    SurfTile* n = static_cast<SurfTile*>(TileAlloc(bytes));
    if (!n) { NoteCacheFallback("surface"); return nullptr; }
    memset(n->stamp, 0, sizeof(n->stamp));
    const size_t count = TileBytes(1, F);
    for (size_t k = 0; k < count; ++k) n->v[k] = NAN;
    MemoryBarrier();
    if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile*>(&slot), n, nullptr) != nullptr) { free(n); return slot; }
    InterlockedIncrement(&surfTileCount);
    return n;
}
static float CachedSurface(int X, int Z, int F) {
    if (fillInput || F != surfF || X < 0 || Z < 0 || X > Cells * F || Z > Cells * F) return Surface(X, Z, F);
    const int i = (std::min)(Cells - 1, X / F), j = (std::min)(Cells - 1, Z / F);
    const int TP = TileCells * F;
    SurfTile* home = SurfTileAt(i / TileCells, j / TileCells, F, true);
    if (!home) return Surface(X, Z, F);
    const LONG stamp = SurfStampNow();
    LONG& s = home->stamp[(j % TileCells) * TileCells + (i % TileCells)];
    if (s != stamp) {
        for (int b = 0; b <= F; ++b) for (int a = 0; a <= F; ++a) {
            const int px = i * F + a, pz = j * F + b;
            if (SurfTile* t = SurfTileAt(px / TP, pz / TP, F, true)) t->v[size_t(pz % TP) * TP + size_t(px % TP)] = Surface(px, pz, F);
        }
        MemoryBarrier();
        s = stamp;
    }
    SurfTile* t = SurfTileAt(X / TP, Z / TP, F, false);
    const float v = t ? t->v[size_t(Z % TP) * TP + size_t(X % TP)] : NAN;
    return std::isnan(v) ? Surface(X, Z, F) : v;
}
// Bilinear between the fine points round (fx, fz) (fine units).
static float SampleFine(float fx, float fz, int F) {
    const int X = int(std::floor(fx)), Z = int(std::floor(fz));
    const float tx = fx - X, tz = fz - Z;
    return (1 - tz) * ((1 - tx) * CachedSurface(X, Z, F) + tx * CachedSurface(X + 1, Z, F)) +
        tz * ((1 - tx) * CachedSurface(X, Z + 1, F) + tx * CachedSurface(X + 1, Z + 1, F));
}
static void CachedGradient(int px, int pz, float& gx, float& gz) {
    using terrain_heights::Side;
    if (fillInput || gradStamp.empty() || px < 0 || pz < 0 || px >= Side || pz >= Side) { NodeGradient(px, pz, gx, gz); return; }
    const size_t k = size_t(pz) * Side + px;
    const LONG stamp = SurfStampNow();
    if (gradStamp[k] != stamp) {
        NodeGradient(px, pz, gradX[k], gradZ[k]);
        MemoryBarrier();
        gradStamp[k] = stamp;
    }
    gx = gradX[k]; gz = gradZ[k];
}
// A cell whose corners (the game's heights) span more than contour_slope over one cell: only points all of whose
// cells are steep move, so a lip or foot cell's flat side (plateau, beach) keeps its shape. The game leaves out
// cells whose triangles all face away from the camera; a smoothed face pushed into a flat cell next to a cliff
// (whose flat triangles face away from a camera below them, often in a block the game does not draw at all) showed
// the sky through a V-shaped hole.
static bool SteepCell(int i, int j) {
    const float a = Game(i, j), b = Game(i + 1, j), c = Game(i, j + 1), d = Game(i + 1, j + 1);
    const float range = (std::max)((std::max)(a, b), (std::max)(c, d)) - (std::min)((std::min)(a, b), (std::min)(c, d));
    return range >= terrain_heights::Cell * contourTan;
}
static double BuildMsMean() {
    LARGE_INTEGER f; QueryPerformanceFrequency(&f);
    return builds ? 1000.0 * double(buildTicks) / double(f.QuadPart) / double(builds) : 0.0;
}
static void SampleGrad(float fx, float fz, int F, float& gx, float& gz) {
    const float u = fx / float(F), v = fz / float(F);
    const int i = int(std::floor(u)), j = int(std::floor(v));
    const float tx = u - float(i), tz = v - float(j);
    const float wq[4] = {(1.f - tx) * (1.f - tz), tx * (1.f - tz), (1.f - tx) * tz, tx * tz};
    gx = gz = 0.f;
    for (int k = 0; k < 4; ++k) {
        if (!(wq[k] > 0.f)) continue;
        float nx, nz;
        CachedGradient(i + (k & 1), j + (k >> 1), nx, nz);
        gx += wq[k] * nx; gz += wq[k] * nz;
    }
}
static float CliffWallCoherence(int X, int Z, int F, float& outGx, float& outGz) {
    outGx = outGz = 0.f;
    int i, a, j, b;
    Locate(X, F, i, a); Locate(Z, F, j, b);
    for (int di = (a == 0 ? -1 : 0); di <= 0; ++di)
        for (int dj = (b == 0 ? -1 : 0); dj <= 0; ++dj)
            if (ShoreCell(i + di, j + dj) || !SteepCell(i + di, j + dj)) return 0.f;
    float gx = 0.f, gz = 0.f;
    SampleGrad(float(X), float(Z), F, gx, gz);
    const float g = std::sqrt(gx * gx + gz * gz);
    const float tanSlope = std::tan(contourSlope * 3.14159265f / 180.f);
    if (!(g > 1e-4f) || g <= tanSlope) return 0.f;
    outGx = gx; outGz = gz;
    const float ux = gx / g, uz = gz / g;
    const float tx = -uz, tz = ux;
    const float px = float(X), pz = float(Z);
    // Monotone escarpment test across +-1.4 cells along u.
    const float h0 = CachedSurface(X, Z, F);
    const float hUp = SampleFine(px + ux * 1.4f * float(F), pz + uz * 1.4f * float(F), F);
    const float hDn = SampleFine(px - ux * 1.4f * float(F), pz - uz * 1.4f * float(F), F);
    const float dExp = g * 1.4f * terrain_heights::Cell;
    const float wUp = Smoothstep(0.20f * dExp, 0.45f * dExp, hUp - h0);
    const float wDn = Smoothstep(0.20f * dExp, 0.45f * dExp, h0 - hDn);
    if (!(wUp > 0.f && wDn > 0.f)) return 0.f;
    float gUpX, gUpZ, gDnX, gDnZ;
    SampleGrad(px + ux * 1.25f * float(F), pz + uz * 1.25f * float(F), F, gUpX, gUpZ);
    SampleGrad(px - ux * 1.25f * float(F), pz - uz * 1.25f * float(F), F, gDnX, gDnZ);
    const float gUpMag = std::sqrt(gUpX * gUpX + gUpZ * gUpZ);
    const float gDnMag = std::sqrt(gDnX * gDnX + gDnZ * gDnZ);
    const float cosUp = gUpMag > 1e-4f ? (gUpX * ux + gUpZ * uz) / gUpMag : 0.f;
    const float cosDn = gDnMag > 1e-4f ? (gDnX * ux + gDnZ * uz) / gDnMag : 0.f;
    if (gUpMag > 0.1f && cosUp < 0.f) return 0.f;
    if (gDnMag > 0.1f && cosDn < -0.1f) return 0.f;
    float wGrad = 1.f;
    if (gUpMag > 0.3f) wGrad *= Smoothstep(0.25f, 0.55f, cosUp);
    if (gDnMag > 0.3f) wGrad *= Smoothstep(0.15f, 0.55f, cosDn);
    if (!(wGrad > 0.f)) return 0.f;
    // Along-contour wall coherence (+-1.0 cell along t).
    float gLX, gLZ, gRX, gRZ;
    SampleGrad(px - tx * float(F), pz - tz * float(F), F, gLX, gLZ);
    SampleGrad(px + tx * float(F), pz + tz * float(F), F, gRX, gRZ);
    const float gLMag = std::sqrt(gLX * gLX + gLZ * gLZ);
    const float gRMag = std::sqrt(gRX * gRX + gRZ * gRZ);
    const float cosL = gLMag > 1e-4f ? (gLX * ux + gLZ * uz) / gLMag : 0.f;
    const float cosR = gRMag > 1e-4f ? (gRX * ux + gRZ * uz) / gRMag : 0.f;
    const float wL = Smoothstep(0.55f, 0.85f, cosL) * Smoothstep(0.5f * tanSlope, tanSlope, gLMag);
    const float wR = Smoothstep(0.55f, 0.85f, cosR) * Smoothstep(0.5f * tanSlope, tanSlope, gRMag);
    return wUp * wDn * wGrad * wL * wR;
}
static void SmoothCliffNormal(int X, int Z, int F, float cliffCos, float n[3]) {
    const float strength = cliffNormalSmooth;
    if (!(strength > 0.f) || !(n[1] < cliffCos)) return;
    float gx = 0.f, gz = 0.f;
    const float wWall = CliffWallCoherence(X, Z, F, gx, gz);
    if (!(wWall > 0.f)) return;
    const float g = std::sqrt(gx * gx + gz * gz);
    if (!(g > 1e-4f)) return;
    const float horiz = std::sqrt(n[0] * n[0] + n[2] * n[2]);
    if (!(horiz > 1e-4f)) return;
    const float alpha = strength * wWall;
    const float tx = (-gx / g) * horiz, tz = (-gz / g) * horiz;
    n[0] += (tx - n[0]) * alpha;
    n[2] += (tz - n[2]) * alpha;
    const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (len > 1e-6f) { n[0] /= len; n[1] /= len; n[2] /= len; }
}
static float ContourSmoothed(int X, int Z, int F, float h) {
    if (!(contourSmooth > 0.f)) return h;
    float gx = 0.f, gz = 0.f;
    float wWall = 1.f;
    if (contourSpireGuard) {
        wWall = CliffWallCoherence(X, Z, F, gx, gz);
        if (!(wWall > 0.f)) return h;
    } else {
        int i, a, j, b;
        Locate(X, F, i, a); Locate(Z, F, j, b);
        for (int di = (a == 0 ? -1 : 0); di <= 0; ++di) for (int dj = (b == 0 ? -1 : 0); dj <= 0; ++dj)
            if (ShoreCell(i + di, j + dj) || !SteepCell(i + di, j + dj)) return h;
        SampleGrad(float(X), float(Z), F, gx, gz);
    }
    const float g = std::sqrt(gx * gx + gz * gz);
    if (!(g > 1e-4f)) return h;
    const float angle = std::atan(g) * (180.f / 3.14159265f);
    const float w = Smoothstep(contourSlope, contourSlope + 15.f, angle) * wWall;
    if (!(w > 0.f)) return h;
    InterlockedIncrement(&contourPoints);
    const float ux = gx / g, uz = gz / g;
    const float tx = -uz, tz = ux;   // along the contour
    const float px = float(X), pz = float(Z);   // fine units
    const int K = 6;
    float sum = h, weight = 1.f;
    for (int k = 1; k <= K; ++k) {
        const float s = contourSmooth * float(F) * float(k) / K, wk = 1.f - float(k) / (K + 1);
        for (int side = -1; side <= 1; side += 2) {
            const float sx = px + tx * s * float(side), sz = pz + tz * s * float(side);
            float wTap = wk;
            if (contourSpireGuard) {
                float sgx, sgz;
                SampleGrad(sx, sz, F, sgx, sgz);
                const float smag = std::sqrt(sgx * sgx + sgz * sgz);
                const float cosAlign = smag > 1e-4f ? (sgx * ux + sgz * uz) / smag : 0.f;
                wTap *= Smoothstep(0.45f, 0.80f, cosAlign);
            }
            if (wTap > 0.f) {
                sum += wTap * SampleFine(sx, sz, F);
                weight += wTap;
            }
        }
    }
    // The face may only move along its own fall line, by at most contour_shift cells: the mean is held within the
    // surface heights that far up and down the gradient. A staircase is the face shifted to and fro along the fall
    // line by under a cell, so it is undone; a spine running down a slope (contour across it) is not cut into a notch.
    float hs = sum / weight;
    if (contourShift > 0.f) {
        const float d = contourShift * float(F);
        const float up = SampleFine(px + ux * d, pz + uz * d, F), dn = SampleFine(px - ux * d, pz - uz * d, F);
        hs = (std::max)((std::min)(h, (std::min)(up, dn)), (std::min)((std::max)(h, (std::max)(up, dn)), hs));
    }
    return h + (hs - h) * w;
}
static float LimitedBase(int X, int Z, int F);
// [mesh] rock_noise (see RockNoiseAt).
static float rockNoise = 0.f, rockNoiseSet = 0.f, rockNoiseSize = 6.f, rockNoiseSizeSet = 6.f;
static LONG rockAtFrom[16] = {}, rockAtTo[16] = {}; static float rockAtValue[16] = {}; static int rockAtCount = 0;
// [mesh] rock_noise_size_at, rock_side_at, rock_split_base_at=F-T:V,... (diagnostic): the same by camera frame.
static LONG rockSizeAtFrom[16] = {}, rockSizeAtTo[16] = {}; static float rockSizeAtValue[16] = {}; static int rockSizeAtCount = 0;
static float rockSide = 0.f, rockSideSet = 0.f;
static LONG rockSideAtFrom[16] = {}, rockSideAtTo[16] = {}; static float rockSideAtValue[16] = {}; static int rockSideAtCount = 0;
static bool rockSplitBase = false, rockSplitBaseSet = false;
// [mesh] rock_normal_mix=M (0..1, default 1 = old): on rock_noise ground the vertex normal is the relief's normal mixed
// toward the normal of the surface without the relief, by (1 - M) times the rock gate, so the relief shows mainly in
// outline and the renderer's slope-picked materials do not break into chips. rock_normal_mix_at (diagnostic).
static float rockNormalMix = 1.f, rockNormalMixSet = 1.f;
static LONG rockMixAtFrom[16] = {}, rockMixAtTo[16] = {}; static float rockMixAtValue[16] = {}; static int rockMixAtCount = 0;
static LONG rockBaseAtFrom[16] = {}, rockBaseAtTo[16] = {}; static float rockBaseAtValue[16] = {}; static int rockBaseAtCount = 0;
// [mesh] shore_continuous: distance from (x, z) on land to the field's zero line, at most reach.
static float ZeroLineDistance(float x, float z, float f, float reach) {
    float nearest = reach;
    const float dt = .75f;
    for (int k = 0; k < 12; ++k) {
        const float a = float(k) * 0.52359878f, dx = std::cos(a), dz = std::sin(a);
        float previous = f;
        for (float t = dt; t < nearest; t += dt) {
            const float g = FieldAt(x + dx * t, z + dz * t);
            if (!(g > 0.f)) { nearest = (std::min)(nearest, t - dt + dt * previous / (std::max)(previous - g, 1e-6f)); break; }
            previous = g;
        }
    }
    return nearest;
}
static float LimitedRaw(int X, int Z, int F) {
    const float h = LimitedBase(X, Z, F);
    if (!(shoreContinuous > 0.f) || !(fieldRange > 0.f) || !(h > 0.f) || !(h < shoreContinuousTop + shoreContinuousFade)) return h;
    EnsureField();
    const float step = terrain_heights::Cell / F, x = X * step, z = Z * step;
    const float f = FieldAt(x, z);
    if (!(f > 0.f)) return h;   // the water side: as before
    const float cap = shoreContinuous * ZeroLineDistance(x, z, f, h / shoreContinuous);
    if (!(cap < h)) return h;
    return h - (h - cap) * (1.f - Smoothstep(shoreContinuousTop, shoreContinuousTop + shoreContinuousFade, h));
}
// Limited() tiles (see "Height caches in tiles"): main thread only (the worker and idle fill compute directly, as
// before). A tile whose stamp or fine level is not current is refilled with NAN (the old whole-cache reset, per tile).
// Over [mesh] cache_mb the least recently used tile is reused.
struct LimitedTile { LONG stamp; int F; LONG used; float v[1]; };
static LimitedTile* limitedTiles[TileSide * TileSide] = {};
static int limitedTileCount = 0;
static LONG limitedUse = 0;
static LONG LimitedStampNow() {
    const DWORD v = DWORD(SurfStampNow()) ^ (DWORD(flagsCount) * 1000003u) ^ (DWORD(fieldVersion) * 2654435761u)
        ^ (DWORD(rockNoise * 4096.f) * 40503u) ^ (DWORD(rockNoiseSize * 4096.f) * 2246822519u);
    return v ? LONG(v) : 1;
}
static LimitedTile* LimitedTileAt(int tx, int tz, int F) {
    LimitedTile*& slot = limitedTiles[tz * TileSide + tx];
    if (slot && slot->F == F) return slot;
    if (slot) { free(slot); slot = nullptr; --limitedTileCount; }   // fine level changed
    const size_t bytes = offsetof(LimitedTile, v) + TileBytes(sizeof(float), F);
    LimitedTile* t = nullptr;
    if (cacheBudgetMb > 0 && size_t(limitedTileCount + 1) * bytes > size_t(cacheBudgetMb) << 20) {
        int oldest = -1;   // reuse the least recently used tile
        for (int k = 0; k < TileSide * TileSide; ++k)
            if (limitedTiles[k] && limitedTiles[k]->F == F && (oldest < 0 || limitedTiles[k]->used - limitedTiles[oldest]->used < 0)) oldest = k;
        if (oldest < 0) { NoteCacheFallback("limited"); return nullptr; }
        t = limitedTiles[oldest]; limitedTiles[oldest] = nullptr;
    } else {
        t = static_cast<LimitedTile*>(TileAlloc(bytes));
        if (!t) { NoteCacheFallback("limited"); return nullptr; }
        ++limitedTileCount;
    }
    t->F = F; t->stamp = 0;   // stamps are never 0: refilled on first use
    slot = t;
    return t;
}
static float Limited(int X, int Z, int F) {
    if (onWorker || fillInput || X < 0 || Z < 0 || X > Cells * F || Z > Cells * F) return LimitedRaw(X, Z, F);
    const int TP = TileCells * F;
    LimitedTile* t = LimitedTileAt(X / TP, Z / TP, F);
    if (!t) return LimitedRaw(X, Z, F);
    const LONG stamp = LimitedStampNow();
    if (t->stamp != stamp) {
        const size_t count = TileBytes(1, F);
        for (size_t k = 0; k < count; ++k) t->v[k] = NAN;
        t->stamp = stamp;
    }
    t->used = ++limitedUse;
    float& slot = t->v[size_t(Z % TP) * TP + size_t(X % TP)];
    if (!std::isnan(slot)) return slot;
    const float h = LimitedRaw(X, Z, F);
    slot = h;
    return h;
}
// [mesh] rock_noise=A (17 Dec 2026, trial; world units, 0 = off, old): small zero-mean relief on high, steep, unwalkable
// rock, so straight faceted ridge lines and skylines read as rock rather than flat polygons. Two octaves of value noise
// in world units, feature size [mesh] rock_noise_size (default 6; the finest octave is half that, near what the 2.5-unit
// fine grid can carry), peak about A, times the rock gate below. A pure function of world position: seamless across
// blocks and the same on every rebuild. The game's physics keeps its own smooth ground, so the mismatch is at most A
// (and only where the gate is on, where nothing walks); things the hook places follow the drawn ground through Limited.
// [mesh] rock_noise_at=F-T:A,... (diagnostic): over camera frames F..T rock_noise is A (same-run comparisons).
// (rock_noise settings are declared above LimitedStampNow, which keys the height cache on them.)
static float RockLattice(int ix, int iz, unsigned seed) {
    DWORD h = DWORD(ix) * 0x8da6b343u ^ DWORD(iz) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return float(h & 0xffffu) * (2.f / 65535.f) - 1.f;
}
static float RockValueNoise(float x, float z, unsigned seed) {
    const float fx = std::floor(x), fz = std::floor(z);
    const int ix = int(fx), iz = int(fz);
    const float tx = x - fx, tz = z - fz;
    const float u = tx * tx * tx * (tx * (tx * 6.f - 15.f) + 10.f), v = tz * tz * tz * (tz * (tz * 6.f - 15.f) + 10.f);
    const float a = RockLattice(ix, iz, seed), b = RockLattice(ix + 1, iz, seed);
    const float c = RockLattice(ix, iz + 1, seed), d = RockLattice(ix + 1, iz + 1, seed);
    return (a + (b - a) * u) + ((c + (d - c) * u) - (a + (b - a) * u)) * v;
}
// The rock gate at a grid node, 0..1: steep game ground (the complement of walk_dev's walk weight), or a sharp crest
// (the node at least ~1.5-4 units above the mean of its 8 neighbours, with steep ground beside it; NodeAngle reads a
// ridge top as flat). 0 within two cells of any node below altitude 4 (shores, wet ground).
static float RockNodeGate(int gx, int gz) {
    for (int dz = -2; dz <= 2; ++dz) for (int dx = -2; dx <= 2; ++dx) if (Alt(gx + dx, gz + dz) < 4) return 0.f;
    float steep = Smoothstep(walkSlope, walkSlope + 10.f, NodeAngle(gx, gz));
    if (steep >= 1.f) return 1.f;
    const float h = Game(gx, gz);
    float mean = 0.f, side = 0.f;
    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
        if (!dx && !dz) continue;
        mean += Game(gx + dx, gz + dz);
        side = (std::max)(side, NodeAngle(gx + dx, gz + dz));
    }
    const float crest = Smoothstep(1.5f, 4.f, h - mean / 8.f) * Smoothstep(walkSlope, walkSlope + 10.f, side);
    return (std::max)(steep, crest);
}
// [mesh] rock_noise: the gate per node, cached under the surface stamp (it read 25 altitudes and 9 slopes per node for
// every fine point: +2.7 ms per block). Shared by the main thread and the worker like the gradient cache; idle fill
// (fixed inputs) computes it directly. Two 1 MB arrays, allocated on first use; on failure computed directly.
static std::vector<float> rockGateValue;
static std::vector<LONG> rockGateStamp;
static volatile LONG rockGateState = 0;   // 0 not tried, 1 ready, 2 failed
static float CachedRockGate(int gx, int gz) {
    using terrain_heights::Side;
    if (fillInput || gx < 0 || gz < 0 || gx >= Side || gz >= Side) return RockNodeGate(gx, gz);
    if (rockGateState != 1) {
        static SRWLOCK lock = SRWLOCK_INIT;
        AcquireSRWLockExclusive(&lock);
        if (rockGateState == 0) {
            try { rockGateValue.assign(size_t(Side) * Side, 0.f); rockGateStamp.assign(size_t(Side) * Side, 0); MemoryBarrier(); rockGateState = 1; }
            catch (...) { rockGateValue.clear(); rockGateStamp.clear(); rockGateState = 2; NoteCacheFallback("rock-gate"); }
        }
        ReleaseSRWLockExclusive(&lock);
        if (rockGateState != 1) return RockNodeGate(gx, gz);
    }
    const size_t k = size_t(gz) * Side + gx;
    const LONG stamp = SurfStampNow();
    if (rockGateStamp[k] != stamp) {
        rockGateValue[k] = RockNodeGate(gx, gz);
        MemoryBarrier();
        rockGateStamp[k] = stamp;
    }
    return rockGateValue[k];
}
// [mesh] rock_side=D (18 Dec 2026, world units, 0 = off, old): sideways relief on cliffs. The drawn vertex moves by up
// to D horizontally along the large-scale fall line (in or out of the face), with its own noise of the same size, so
// the outline of a steep flank seen side-on breaks up, not only crests. Gate: the game's slope over walk_slope + 10
// degrees (faded in over 15 more), never within two cells of a node below altitude 4; a pure function of world
// position, so blocks agree on shared points. Heights for objects (Limited) are unchanged: on a 60-degree face a 1-unit
// shift is about 1.7 units of height where nothing stands; walkable ground has no shift.
static float RockSideNodeGate(int gx, int gz) {
    for (int dz = -2; dz <= 2; ++dz) for (int dx = -2; dx <= 2; ++dx) if (Alt(gx + dx, gz + dz) < 4) return 0.f;
    return Smoothstep(walkSlope + 10.f, walkSlope + 25.f, NodeAngle(gx, gz));
}
static bool RockSideAt(int X, int Z, int F, float& dx, float& dz) {
    dx = dz = 0.f;
    const float amp = rockSide;
    if (!(amp > 0.f)) return false;
    const float gate = Bilinear(X, Z, F, RockSideNodeGate);
    if (!(gate > 0.f)) return false;
    float gx, gz;
    SampleGrad(float(X), float(Z), F, gx, gz);
    const float g = std::sqrt(gx * gx + gz * gz);
    if (!(g > 1e-4f)) return false;
    const float step = terrain_heights::Cell / F, s = (std::max)(rockNoiseSize, .5f);
    const float x = X * step, z = Z * step;
    const float n = (RockValueNoise(x / s - 7.1f, z / s + 3.9f, 3u) + .5f * RockValueNoise(x * 2.f / s + 29.3f, z * 2.f / s + 11.2f, 4u)) * (1.f / 1.5f);
    const float d = amp * gate * n / g;
    dx = -gx * d; dz = -gz * d;
    return true;
}
static float RockNoiseAt(int X, int Z, int F) {
    const float amp = rockNoise;
    if (!(amp > 0.f)) return 0.f;
    const float gate = Bilinear(X, Z, F, CachedRockGate);
    if (!(gate > 0.f)) return 0.f;
    const float step = terrain_heights::Cell / F, s = (std::max)(rockNoiseSize, .5f);
    const float x = X * step, z = Z * step;
    const float n = RockValueNoise(x / s, z / s, 1u) + .5f * RockValueNoise(x * 2.f / s + 17.3f, z * 2.f / s - 41.7f, 2u);
    return amp * gate * n * (1.f / 1.5f);
}
static float LimitedBase(int X, int Z, int F) {
    if (shoreMesh && inlandOnly && ShoreOnlyPoint(X, Z, F)) return ShoreHeight(X, Z, F);
    const float h = ContourSmoothed(X, Z, F, Surface(X, Z, F));
    const float g = GameSurface(X, Z, F);
    float d = h - g;
    if (walkDev > 0) {
        const float w = Bilinear(X, Z, F, DryWeight) * (1.f - Smoothstep(walkSlope, walkSlope + 10.f, SlopeAt(X, Z, F)));
        if (w > 0) d += (walkDev * std::tanh(d / walkDev) - d) * w;
    }
    if (maxDev > 0) d = maxDev * std::tanh(d / maxDev);
    return g + d + RockNoiseAt(X, Z, F);
}

// [objects] ground_lift (ObjectsWhole.inc): the mesh's height minus the game's
// own ground at world (x, z), bilinear over the fine grid points round it (the
// mesh is linear between them). 0 where the mesh is off or does not draw.
static float GroundLift(float x, float z) {
    if (!enabled || flagsCount < 0) return 0.f;
    const int F = (std::max)(1, fine);
    const float step = terrain_heights::Cell / F;
    const float fx = x / step, fz = z / step;
    const int X = int(std::floor(fx)), Z = int(std::floor(fz));
    const float tx = fx - X, tz = fz - Z;
    if (inlandOnly && !shoreMesh) {
        int i, a, j, b; Locate(X, F, i, a); Locate(Z, F, j, b);
        if (ShoreCell(i, j)) return 0.f;
    }
    float d[4];
    for (int k = 0; k < 4; ++k) {
        const int px = X + (k & 1), pz = Z + (k >> 1);
        d[k] = Limited(px, pz, F) - GameSurface(px, pz, F);
        if (!std::isfinite(d[k])) return 0.f;
    }
    return (1 - tx) * (1 - tz) * d[0] + tx * (1 - tz) * d[1] + (1 - tx) * tz * d[2] + tx * tz * d[3];
}

// The game's own ground at world (x, z) (its planar triangles), NAN off the grid or before it is read.
static float GameHeight(float x, float z) {
    if (flagsCount < 0) return NAN;
    const int F = (std::max)(1, fine);
    const float step = terrain_heights::Cell / F;
    const int X = int(std::floor(x / step)), Z = int(std::floor(z / step));
    if (X < 0 || Z < 0 || X / F >= Cells - 1 || Z / F >= Cells - 1) return NAN;
    return GameSurface(X, Z, F);
}
// [objects] ground_lift_float=H (10 Dec 2026, user playtest: in the opening cutscene the advisors sank under the sea):
// the lift moves things standing on the ground with the drawn ground; a thing whose origin is more than H above the
// game's ground (hovering: the advisors over the shallows, birds) keeps the game's height, faded out from H to 2H.
// Over the sea the drawn seabed lies up to 5 below the game's, and the lift took the hovering advisors under the
// surface. 0 = old (every skinned thing follows the lift). [objects] ground_lift_float_alt=A-B,... (camera frames)
// turns the rule off inside the ranges (comparison shots).
static float liftFloat = 0.f;
static LONG liftFloatAltFrom[16] = {}, liftFloatAltTo[16] = {}; static int liftFloatAltCount = 0;
static volatile LONG liftFloated = 0;
static bool LiftFloatOn() { return liftFloat > 0.f; }
static float FloatWeight(float x, float y, float z) {
    if (!(liftFloat > 0.f)) return 1.f;
    if (liftFloatAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < liftFloatAltCount; ++k) if (camera >= liftFloatAltFrom[k] && camera <= liftFloatAltTo[k]) return 1.f;
    }
    const float g = GameHeight(x, z);
    if (!std::isfinite(g) || !std::isfinite(y)) return 1.f;
    const float above = y - g;
    if (above <= liftFloat) return 1.f;
    InterlockedIncrement(&liftFloated);
    return 1.f - Smoothstep(liftFloat, 2.f * liftFloat, above);
}

// [forest] (ForestTrees.inc): the drawn ground's height at world (x, z): the mesh
// where it draws (bilinear over its fine grid points), else the game's own
// planar triangles. NAN until the land's grid has been read.
static float DrawnHeight(float x, float z) {
    if (flagsCount < 0) return NAN;
    const int F = enabled ? (std::max)(1, fine) : 1;
    const float step = terrain_heights::Cell / F;
    const float fx = x / step, fz = z / step;
    const int X = int(std::floor(fx)), Z = int(std::floor(fz));
    if (X < 0 || Z < 0 || X / F >= Cells - 1 || Z / F >= Cells - 1) return NAN;
    const float tx = fx - X, tz = fz - Z;
    float d[4];
    for (int k = 0; k < 4; ++k) {
        const int px = X + (k & 1), pz = Z + (k >> 1);
        d[k] = enabled ? Limited(px, pz, F) : GameSurface(px, pz, F);
        if (!std::isfinite(d[k])) return NAN;
    }
    return (1 - tx) * (1 - tz) * d[0] + tx * (1 - tz) * d[1] + (1 - tx) * tz * d[2] + tx * tz * d[3];
}

// [objects] ground_lift: how far a figure standing on the game's ground at (x, z) moves to stand on the drawn
// ground, never below the sea surface. On a shore the game's ground rises from sea level at the last water node
// across the whole cell (up to ~2.7 at the altitude-4 node) while the drawn waterline lies near the land node
// (shore_min_water, as 2001 shows its water): figures on that slope floated up to ~1.5 above the drawn sand. In the
// water (game ground at sea level, drawn sea floor below it) they stay where the game puts them (lift 0).
static float FigureLift(float x, float z) {
    if (!enabled || flagsCount < 0) return 0.f;
    const int F = (std::max)(1, fine);
    const float step = terrain_heights::Cell / F;
    const float fx = x / step, fz = z / step;
    const int X = int(std::floor(fx)), Z = int(std::floor(fz));
    if (X < 0 || Z < 0 || X / F >= Cells - 1 || Z / F >= Cells - 1) return 0.f;
    if (inlandOnly && !shoreMesh) {
        int i, a, j, b; Locate(X, F, i, a); Locate(Z, F, j, b);
        if (ShoreCell(i, j)) return 0.f;
    }
    const float tx = fx - X, tz = fz - Z;
    float d[4], h[4];
    for (int k = 0; k < 4; ++k) {
        const int px = X + (k & 1), pz = Z + (k >> 1);
        const float lim = Limited(px, pz, F);
        const float gs = GameSurface(px, pz, F);
        if (!std::isfinite(lim) || !std::isfinite(gs)) return 0.f;
        h[k] = lim;
        d[k] = lim - gs;
    }
    const float w0 = (1.f - tx) * (1.f - tz), w1 = tx * (1.f - tz), w2 = (1.f - tx) * tz, w3 = tx * tz;
    const float dVal = w0 * d[0] + w1 * d[1] + w2 * d[2] + w3 * d[3];
    const float hVal = w0 * h[0] + w1 * h[1] + w2 * h[2] + w3 * h[3];
    const float sea = sea_surface::level;
    return (std::max)(hVal, sea) - (std::max)(hVal - dVal, sea);
}

// One block's mesh, with a vertex copy per texture mapping: a block is drawn
// with its page and with overlays (own textures and UVs) in the same frame.
static LONG memoryLogEvery = 0;
// [mesh] variant_lean=1 (19 Dec 2026, default 0): a variant's own vertex array (the block's positions with its UVs
// and colours) is freed once its static buffer holds it, and remade from the block and the colours last applied
// when it is needed again. Needs static_buffers=1 to save anything; the picture is the same.
static bool variantLean = false;
// [mesh] variant_vb_age=N (19 Dec 2026, default 0 = off): a variant unused for N bridge frames gives up its static
// buffer and drawn-index list; its map and colours stay, so it is remade unchanged when drawn again.
static LONG variantVbAge = 0;
static std::vector<Vertex> spareVertices;   // [mesh] variant_lean: one freed array kept for the next remake   // [mesh] memory_log_every (see LogMemory)
static bool staticBuffers = false;   // [mesh] static_buffers=0 (default): optional D3D7 static VB per Variant
static volatile LONG vbFailures = 0;
static void SafeReleaseVb(IDirect3DVertexBuffer7* b) {
    if (!b) return;
    __try { b->Release(); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
struct VbHandle {
    IDirect3DVertexBuffer7* buf = nullptr;
    IDirect3DDevice7* ownerDevice = nullptr;
    DWORD capacity = 0;
    bool dirty = true;
    VbHandle() = default;
    ~VbHandle() { Release(); }
    VbHandle(const VbHandle&) = delete;
    VbHandle& operator=(const VbHandle&) = delete;
    VbHandle(VbHandle&& o) noexcept : buf(o.buf), ownerDevice(o.ownerDevice), capacity(o.capacity), dirty(o.dirty) {
        o.buf = nullptr; o.ownerDevice = nullptr; o.capacity = 0; o.dirty = true;
    }
    VbHandle& operator=(VbHandle&& o) noexcept {
        if (this != &o) {
            Release();
            buf = o.buf; ownerDevice = o.ownerDevice; capacity = o.capacity; dirty = o.dirty;
            o.buf = nullptr; o.ownerDevice = nullptr; o.capacity = 0; o.dirty = true;
        }
        return *this;
    }
    void Release() {
        if (buf) { SafeReleaseVb(buf); buf = nullptr; }
        ownerDevice = nullptr; capacity = 0; dirty = true;
    }
};
struct Variant {
    float map[6] = {};
    unsigned pass = 0;
    const void* texture = nullptr;   // the stage-0 texture of the draws it serves
    LONG lastUse = 0;
    DWORD node[289][2] = {};   // the game's diffuse and specular at the grid nodes
    unsigned char known[289] = {};
    std::vector<Vertex> vertices;
    uint64_t cachedMask[4] = {};
    bool cachedMaskValid = false;
    std::vector<WORD> cachedDrawn;
    VbHandle vb;
    DWORD applied[289][2] = {};       // [mesh] variant_lean: node colours as of the last ApplyColours
    unsigned char appliedKnown[289] = {};
    bool coloured = false;            // ApplyColours has run (else the block's built colours stand)
    bool coloursDue = false;          // new node colours not applied yet: memory was refused
};
struct Entry {
    const void* block = nullptr;
    bool fillOnly = false;  // speculative until the first real draw validates it
    LONG fillEpoch = 0;
    int bx = 0, bz = 0;
    LONG version = 0;
    DWORD hash = 0;
    LONG hashVersion = 0;
    LONG hashEpoch = 0;
    LONG lastUse = 0;
    LONG retryAt = 0;   // memory was refused for its mesh: the frame of the next try (BuildNow)
    bool hasShore = false;
    bool hasShoreApron = false;
    bool hasSteep = false;
    uint64_t shoreMask[4] = {};
    uint64_t nearShoreMask[4] = {};
    uint64_t steepMask[4] = {};
    std::vector<Vertex> vertices;   // positions and normals; UVs and colours are per variant
    std::vector<WORD> indices;
    unsigned cellStart[257] = {};   // indices of cell (r, c) of the block: [c * 16 + r, c * 16 + r + 1)
    std::vector<Variant> variants;
    std::vector<unsigned char> alpha;   // [mesh] worker: each vertex's shore-field alpha, made with the mesh
    std::vector<unsigned short> colourNode, colourWeight;   // [mesh] worker: each vertex's grid cell (r * 17 + c) and 4 bilinear weights (sum 256)
    std::vector<DWORD> shape;   // [mesh] shape: each vertex's shape colour (RGB, alpha 0)
    std::vector<unsigned char> rockField;   // [mesh] rock_field: each vertex's rock-edge field (vertex colour red)
    std::vector<unsigned char> rockGame;    // [mesh] rock_field_game: each vertex's ground-table rock share (green)
};
static std::vector<Entry> cache;
// [mesh] settle_rebuild=N (20 Nov 2026): every cached block mesh is rebuilt once, N bridge frames
// after the first mesh draw of a land. Blocks built while the land was still loading kept stale
// shore colours and heights: straight-edged red wedges on Land 1's beaches at dusk that vanished
// whenever a setting change happened to rebuild the cache mid-run. 0 = off (old).
static LONG settleRebuild = 0, settleFirst = -1;
static bool settled = false;
static LONG Version() {
    using namespace terrain_heights;
    return LONG(filledCount * 7919 + LONG(filledFirst) * 31 + seabedCount * 131 + settingsVersion);
}
static LONG SurfStampNow() { const LONG v = LONG(DWORD(Version()) * 2654435761u + DWORD(surfEpoch)); return v ? v : 1; }
// The game changes altitudes after the land is first read (the save's
// landscape edits arrive after loading; the old path followed them because
// every drawn vertex rewrote the cache). Each drawn block's altitudes are read
// again; a mesh is rebuilt when any height it depends on (two nodes round the
// block) has changed.
namespace worker { static void AdvanceDistant(int bx, int bz, LONG previous, LONG current); }
static volatile LONG refreshedNodes = 0;
static void Refresh(const unsigned char* block, int bx, int bz) {
    using namespace terrain_heights;
    const float scale = filledScale;
    if (!(scale > 0)) return;
    const LONG frameStamp = Frames + 1;
    const int bIdx = (bx >= 0 && bz >= 0 && bx < Cells && bz < Cells) ? ((bx >> 4) * 32 + (bz >> 4)) : -1;
    if (!onWorker && bIdx >= 0 && blockRefreshStamp[bIdx] == frameStamp) return;
    unsigned char cells[289 * 8];
    if (!SafeCopy(cells, block, sizeof(cells))) return;
    if (!onWorker && bIdx >= 0) blockRefreshStamp[bIdx] = frameStamp;
    bool inland = true;
    LONG changed = 0;
    bool flagChanged = false;
    for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
        const int gx = bx + r, gz = bz + c;
        if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) continue;
        const unsigned char a = cells[8 * (r * 17 + c) + 4];
        unsigned char& old = altitude[gz * Side + gx];
        if (old != a) {
            // The pool flood can propagate globally. fieldLandAlt is capped at 4.
            if (old < 4 || a < 4) inland = false;
            old = a; ++changed; shoreDirty = true;
        }
        // The height cache (sea floor, old path) follows; the old path stores drawn
        // heights (0 below altitude 4) for the same nodes.
        const float h = a * scale;
        float& cached = heights[gz * Side + gx];
        if (!(cached == h || (a < 4 && cached == 0.f))) cached = h;
        if (gx < Cells && gz < Cells && r < 16 && c < 16) {
            const unsigned short nf = *reinterpret_cast<const unsigned short*>(cells + 8 * (r * 17 + c) + 6);
            unsigned short& of = cellFlags[gz * Cells + gx];
            if (of != nf) {
                if ((of ^ nf) & 0x80u) flagChanged = true;
                of = nf;
            }
        }
    }
    if (changed || flagChanged) InterlockedIncrement(&neighEpoch);
    if (changed) {
        InterlockedExchangeAdd(&refreshedNodes, changed);
        const LONG previous = surfEpoch;
        const LONG current = InterlockedIncrement(&surfEpoch);
        if (workerFill && inland) worker::AdvanceDistant(bx, bz, previous, current);
    }
}
static DWORD Neighbourhood(int bx, int bz) {
    DWORD hash = 2166136261u;
    for (int z = bz - 2; z <= bz + 18; ++z) for (int x = bx - 2; x <= bx + 18; ++x) {
        const float h = H(x, z);
        DWORD bits; memcpy(&bits, &h, 4);
        hash = (hash ^ bits) * 16777619u;
        hash = (hash ^ (DWORD(Flags(x, z)) & 0x80u)) * 16777619u;
    }
    return hash;
}

static void Build(Entry& e) {
    LARGE_INTEGER t0; QueryPerformanceCounter(&t0);
    const int F = fine;
    const int N = 18 * F + 1;              // fine points with a one-cell apron round the block
    const int X0 = (e.bx - 1) * F, Z0 = (e.bz - 1) * F;
    const float step = terrain_heights::Cell / F;
    AllocPoint();
    std::vector<float> y(size_t(N) * N);
    for (int pz = 0; pz < N; ++pz) for (int px = 0; px < N; ++px) {
        const int X = X0 + px, Z = Z0 + pz;
        float h = Limited(X, Z, F);
        y[size_t(pz) * N + px] = h;
    }
    // [mesh] rock_split_base=1: which faces count as cliff (cliff_split) is decided on the heights without rock_noise,
    // so the relief does not chop a face into ground- and cliff-shaded triangles (hard pale chips). [mesh] rock_side:
    // horizontal offsets per point.
    std::vector<float> y0, sx, sz;
    std::vector<float> mixW;   // rock_normal_mix: per point, how far the normal goes toward the surface without the relief
    if (rockNoise > 0.f && (rockSplitBase || rockNormalMix < 1.f)) {
        y0 = y;
        for (int pz = 0; pz < N; ++pz) for (int px = 0; px < N; ++px) y0[size_t(pz) * N + px] -= RockNoiseAt(X0 + px, Z0 + pz, F);
        if (rockNormalMix < 1.f) {
            mixW.assign(size_t(N) * N, 0.f);
            for (int pz = 0; pz < N; ++pz) for (int px = 0; px < N; ++px)
                mixW[size_t(pz) * N + px] = (1.f - rockNormalMix) * Bilinear(X0 + px, Z0 + pz, F, CachedRockGate);
        }
    }
    if (rockSide > 0.f) {
        sx.assign(size_t(N) * N, 0.f); sz.assign(size_t(N) * N, 0.f);
        for (int pz = 0; pz < N; ++pz) for (int px = 0; px < N; ++px) RockSideAt(X0 + px, Z0 + pz, F, sx[size_t(pz) * N + px], sz[size_t(pz) * N + px]);
    }
    // Face normals summed per point and per incident cell (slot: which side of the point the cell lies).
    AllocPoint();
    std::vector<float> acc(size_t(N) * N * 4 * 3, 0.f);
    // [mesh] cliff_split: unit face normals summed per point and per group (0 ground, 1 cliff).
    const float cliffSplitNow = cliffSplit;
    const bool cliffOn = cliffSplitNow > 0.f;
    const float cliffCos = std::cos(cliffSplitNow * 3.14159265f / 180.f);
    std::vector<float> accG;
    if (cliffOn) accG.assign(size_t(N) * N * 2 * 3, 0.f);
    auto forTriangles = [&](int ci, int cj, auto&& emit) {
        const int i = e.bx - 1 + ci, j = e.bz - 1 + cj;
        if (holes && (Flags(i, j) & 0x200)) return;
        if (inlandOnly && !shoreMesh && ShoreCell(i, j)) return;
        const int d = shoreMesh && inlandOnly && ShoreCell(i, j) ? GameDiagonal(i, j) : Diagonal(i, j);
        for (int b = 0; b < F; ++b) for (int a = 0; a < F; ++a) {
            const int x = ci * F + a, z = cj * F + b;
            const int p00[2] = {x, z}, p10[2] = {x + 1, z}, p01[2] = {x, z + 1}, p11[2] = {x + 1, z + 1};
            if (d == 0) { emit(p00, p11, p10); emit(p00, p01, p11); }
            else { emit(p00, p01, p10); emit(p10, p01, p11); }
        }
    };
    auto slot = [&](const int p[2], int ci, int cj) {
        return (p[0] < (ci + 1) * F ? 1 : 0) + (p[1] < (cj + 1) * F ? 2 : 0);
    };
    auto pos = [&](const int p[2], float out[3]) {
        out[0] = (X0 + p[0]) * step; out[1] = y[size_t(p[1]) * N + p[0]]; out[2] = (Z0 + p[1]) * step;
        if (!sx.empty()) { out[0] += sx[size_t(p[1]) * N + p[0]]; out[2] += sz[size_t(p[1]) * N + p[0]]; }
    };
    // The cliff_split group of a face: from its own normal, or with rock_split_base from the heights without the relief.
    auto baseGroup = [&](const int* p, const int* q, const int* r, int fallback) {
        if (y0.empty() || !rockSplitBase) return fallback;
        const float A[3] = {(X0 + p[0]) * step, y0[size_t(p[1]) * N + p[0]], (Z0 + p[1]) * step};
        const float B[3] = {(X0 + q[0]) * step, y0[size_t(q[1]) * N + q[0]], (Z0 + q[1]) * step};
        const float C[3] = {(X0 + r[0]) * step, y0[size_t(r[1]) * N + r[0]], (Z0 + r[1]) * step};
        const float u[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, v[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
        const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        return len > 1e-12f && std::abs(n[1]) / len < cliffCos ? 1 : 0;
    };
    for (int cj = 0; cj < 18; ++cj) for (int ci = 0; ci < 18; ++ci)
        forTriangles(ci, cj, [&](const int* p, const int* q, const int* r) {
            float A[3], B[3], C[3];
            pos(p, A); pos(q, B); pos(r, C);
            const float u[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, v[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
            float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (!(len > 1e-12f)) return;
            const float sign = n[1] < 0 ? -1.f : 1.f;
            const int group = baseGroup(p, q, r, sign * n[1] / len >= cliffCos ? 0 : 1);
            for (const int* pt : {p, q, r}) {
                float* s = &acc[((size_t(pt[1]) * N + pt[0]) * 4 + slot(pt, ci, cj)) * 3];
                for (int k = 0; k < 3; ++k) s[k] += sign * n[k] / len;
                if (cliffOn) {
                    float* g = &accG[((size_t(pt[1]) * N + pt[0]) * 2 + group) * 3];
                    for (int k = 0; k < 3; ++k) g[k] += sign * n[k] / len;
                }
            }
        });
    // [mesh] shore_normals: smoothed drawn heights over a two-cell wider apron, for shore normals.
    const bool smoothShore = shoreNormals && shoreMesh && inlandOnly;
    const int A = 2 * F, N2 = N + 2 * A;
    std::vector<float> sm;
    if (smoothShore) {
        sm.resize(size_t(N2) * N2);
        for (int pz = 0; pz < N2; ++pz) for (int px = 0; px < N2; ++px) {
            const int ax = px - A, az = pz - A;
            sm[size_t(pz) * N2 + px] = (ax >= 0 && az >= 0 && ax < N && az < N) ? y[size_t(az) * N + ax] : Limited(X0 + ax, Z0 + az, F);
        }
        const int R = (std::max)(1, F / 2);
        std::vector<float> tmp(sm.size());
        for (int pass = 0; pass < 2; ++pass) {
            for (int pz = 0; pz < N2; ++pz) for (int px = 0; px < N2; ++px) {
                float sum = 0; int n = 0;
                for (int k = -R; k <= R; ++k) { const int q = px + k; if (q < 0 || q >= N2) continue; sum += sm[size_t(pz) * N2 + q]; ++n; }
                tmp[size_t(pz) * N2 + px] = sum / float(n);
            }
            for (int pz = 0; pz < N2; ++pz) for (int px = 0; px < N2; ++px) {
                float sum = 0; int n = 0;
                for (int k = -R; k <= R; ++k) { const int q = pz + k; if (q < 0 || q >= N2) continue; sum += tmp[size_t(q) * N2 + px]; ++n; }
                sm[size_t(pz) * N2 + px] = sum / float(n);
            }
        }
    }
    auto touchesShore = [&](int X, int Z) {
        int i, a, j, b;
        Locate(X, F, i, a); Locate(Z, F, j, b);
        for (int di = (a == 0 ? -1 : 0); di <= 0; ++di) for (int dj = (b == 0 ? -1 : 0); dj <= 0; ++dj)
            if (ShoreCell(i + di, j + dj)) return true;
        return false;
    };
    // Vertices of the block itself (cells 1..16 of the apron grid), split where cells disagree.
    e.vertices.clear(); e.indices.clear();
    const int M = 16 * F + 1;
    std::vector<int> index(size_t(M) * M * 4, -1);
    std::vector<int> groupIndex;   // [mesh] cliff_split: per point, the ground and cliff vertices (-1: not split)
    if (cliffOn) groupIndex.assign(size_t(M) * M * 2, -1);
    for (int qz = 0; qz < M; ++qz) for (int qx = 0; qx < M; ++qx) {
        if (!qx && qz % (4 * F) == 0) AllocPoint();   // the vertex list grows
        const int px = qx + F, pz = qz + F;
        float n[4][3]; bool has[4] = {};
        for (int s = 0; s < 4; ++s) {
            const float* a = &acc[((size_t(pz) * N + px) * 4 + s) * 3];
            const float len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (len > 1e-6f) { has[s] = true; for (int k = 0; k < 3; ++k) n[s][k] = a[k] / len; }
        }
        float minDot = 1.f;
        for (int s = 0; s < 4; ++s) for (int t = s + 1; t < 4; ++t)
            if (has[s] && has[t]) minDot = (std::min)(minDot, n[s][0] * n[t][0] + n[s][1] * n[t][1] + n[s][2] * n[t][2]);
        const int p[2] = {px, pz};
        float P[3]; pos(p, P);
        auto add = [&](const float* normalIn) {
            float mixed[3];
            const float* normal = normalIn;
            if (!mixW.empty() && mixW[size_t(pz) * N + px] > 0.f) {   // rock_normal_mix
                const size_t c = size_t(pz) * N + px;
                const float dx = (y0[c + 1] - y0[c - 1]) / (2.f * step), dz = (y0[c + N] - y0[c - N]) / (2.f * step);
                const float bl = std::sqrt(dx * dx + 1.f + dz * dz), w = mixW[c];
                const float b[3] = {-dx / bl, 1.f / bl, -dz / bl};
                for (int k = 0; k < 3; ++k) mixed[k] = normalIn[k] + (b[k] - normalIn[k]) * w;
                const float ml = std::sqrt(mixed[0] * mixed[0] + mixed[1] * mixed[1] + mixed[2] * mixed[2]);
                if (ml > 1e-6f) { for (float& m : mixed) m /= ml; normal = mixed; }
            }
            Vertex v = {P[0], P[1], P[2], normal[0], normal[1], normal[2], 0xffffffffu, 0xff000000u, 0.f, 0.f};
            e.vertices.push_back(v);
            return int(e.vertices.size() - 1);
        };
        int* out = &index[(size_t(qz) * M + qx) * 4];
        bool grouped = false;
        if (cliffOn) {
            float g[2][3]; bool hg[2] = {};
            for (int k = 0; k < 2; ++k) {
                const float* a = &accG[((size_t(pz) * N + px) * 2 + k) * 3];
                const float len = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
                if (len > 1e-6f) { hg[k] = true; for (int c = 0; c < 3; ++c) g[k][c] = a[c] / len; }
            }
            if (hg[0] && hg[1] && g[0][0] * g[1][0] + g[0][1] * g[1][1] + g[0][2] * g[1][2] < cliffCos) {
                if (cliffNormalSmooth > 0.f) SmoothCliffNormal(X0 + px, Z0 + pz, F, cliffCos, g[1]);
                int* og = &groupIndex[(size_t(qz) * M + qx) * 2];
                og[0] = add(g[0]); og[1] = add(g[1]);
                for (int s = 0; s < 4; ++s) out[s] = og[0];   // not used: every triangle here takes its group's
                grouped = true;
            }
        }
        if (grouped) {
        } else if (smoothShore && touchesShore(X0 + px, Z0 + pz)) {
            const size_t c = size_t(pz + A) * N2 + (px + A);
            const float dx = (sm[c + 1] - sm[c - 1]) / (2.f * step), dz = (sm[c + N2] - sm[c - N2]) / (2.f * step);
            const float len = std::sqrt(dx * dx + 1.f + dz * dz);
            const float unit[3] = {-dx / len, 1.f / len, -dz / len};
            const int id = add(unit);
            for (int s = 0; s < 4; ++s) out[s] = id;
        } else if (minDot >= splitCos) {
            float sum[3] = {};
            for (int s = 0; s < 4; ++s) if (has[s]) for (int k = 0; k < 3; ++k) sum[k] += n[s][k];
            const float len = std::sqrt(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
            const float up[3] = {0, 1, 0};
            float unit[3] = {0, 1, 0};
            if (len > 1e-6f) {
                for (int k = 0; k < 3; ++k) unit[k] = sum[k] / len;
                if (cliffNormalSmooth > 0.f && unit[1] < cliffCos) SmoothCliffNormal(X0 + px, Z0 + pz, F, cliffCos, unit);
            }
            const int id = add(len > 1e-6f ? unit : up);
            for (int s = 0; s < 4; ++s) out[s] = id;
        } else {
            for (int s = 0; s < 4; ++s) if (has[s]) out[s] = add(n[s]);
        }
    }
    for (int cj = 1; cj <= 16; ++cj) for (int ci = 1; ci <= 16; ++ci) {
        if (ci == 1 && (cj & 3) == 1) AllocPoint();   // the index list grows
        e.cellStart[(cj - 1) * 16 + (ci - 1)] = unsigned(e.indices.size());
        forTriangles(ci, cj, [&](const int* p, const int* q, const int* r) {
            int group = 0;
            if (cliffOn) {
                float A[3], B[3], C[3];
                pos(p, A); pos(q, B); pos(r, C);
                const float u[3] = {B[0] - A[0], B[1] - A[1], B[2] - A[2]}, v[3] = {C[0] - A[0], C[1] - A[1], C[2] - A[2]};
                const float n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
                const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                group = baseGroup(p, q, r, len > 1e-12f && std::abs(n[1]) / len < cliffCos ? 1 : 0);
            }
            int ids[3]; int k = 0;
            for (const int* pt : {p, q, r}) {
                const size_t at = size_t(pt[1] - F) * M + (pt[0] - F);
                int id = index[at * 4 + slot(pt, ci, cj)];
                if (cliffOn && groupIndex[at * 2 + group] >= 0) id = groupIndex[at * 2 + group];
                ids[k++] = id;
            }
            if (ids[0] < 0 || ids[1] < 0 || ids[2] < 0) return;
            for (int id : ids) e.indices.push_back(WORD(id));
        });
    }
    e.cellStart[256] = unsigned(e.indices.size());
    e.version = fillInput ? fillInput->version : Version();
    e.hashVersion = 0; e.hashEpoch = 0;
    e.hasShore = false; e.hasShoreApron = false; e.hasSteep = false;
    memset(e.shoreMask, 0, sizeof(e.shoreMask));
    memset(e.nearShoreMask, 0, sizeof(e.nearShoreMask));
    memset(e.steepMask, 0, sizeof(e.steepMask));
    {
        bool shoreGrid[18][18] = {};
        for (int dc = -1; dc <= 16; ++dc) for (int dr = -1; dr <= 16; ++dr) {
            if (ShoreCell(e.bx + dr, e.bz + dc)) {
                shoreGrid[dc + 1][dr + 1] = true;
                e.hasShoreApron = true;
                if (dr >= 0 && dr < 16 && dc >= 0 && dc < 16) {
                    const int cell = dc * 16 + dr;
                    e.shoreMask[cell >> 6] |= (1ULL << (cell & 63));
                    e.hasShore = true;
                }
            }
        }
        if (e.hasShoreApron) {
            for (int c = 0; c < 16; ++c) for (int r = 0; r < 16; ++r) {
                bool nearS = false;
                for (int dc = -1; dc <= 1 && !nearS; ++dc) for (int dr = -1; dr <= 1; ++dr)
                    if (shoreGrid[c + 1 + dc][r + 1 + dr]) { nearS = true; break; }
                if (nearS) {
                    const int cell = c * 16 + r;
                    e.nearShoreMask[cell >> 6] |= (1ULL << (cell & 63));
                }
            }
        }
        for (int c = 0; c < 16; ++c) for (int r = 0; r < 16; ++r) {
            if (SteepCell(e.bx + r, e.bz + c)) {
                const int cell = c * 16 + r;
                e.steepMask[cell >> 6] |= (1ULL << (cell & 63));
                e.hasSteep = true;
            }
        }
    }
    e.variants.clear();
    // With the worker the shore-field alpha (a function of position only) is made here, once per
    // mesh, instead of in each colour refresh on the game thread (same values).
    e.alpha.clear(); e.colourNode.clear(); e.colourWeight.clear(); e.shape.clear(); e.rockField.clear(); e.rockGame.clear();
    if (workerOn) {
        // The colour refresh (ApplyColours) runs on the game thread whenever the game's node
        // colours change, which while the camera moves is 7-16 blocks a frame (0.17 ms each in
        // float): the cell and weights of each vertex are fixed by the mesh, so they are made here.
        const float x0 = e.bx * terrain_heights::Cell, z0 = e.bz * terrain_heights::Cell;
        AllocPoint();
        e.colourNode.resize(e.vertices.size()); e.colourWeight.resize(e.vertices.size() * 4);
        for (size_t k = 0; k < e.vertices.size(); ++k) {
            const Vertex& v = e.vertices[k];
            const float fx = (std::min)(16.f, (std::max)(0.f, (v.x - x0) / terrain_heights::Cell));
            const float fz = (std::min)(16.f, (std::max)(0.f, (v.z - z0) / terrain_heights::Cell));
            const int r = (std::min)(15, int(fx)), c = (std::min)(15, int(fz));
            const float tx = fx - r, tz = fz - c;
            unsigned short* w4 = &e.colourWeight[k * 4];
            w4[0] = (unsigned short)std::lround((1 - tx) * (1 - tz) * 256.f);
            w4[1] = (unsigned short)std::lround(tx * (1 - tz) * 256.f);
            w4[2] = (unsigned short)std::lround((1 - tx) * tz * 256.f);
            const int rest = 256 - int(w4[0]) - int(w4[1]) - int(w4[2]);
            w4[3] = (unsigned short)(std::max)(0, rest);
            e.colourNode[k] = (unsigned short)(r * 17 + c);
        }
    }
    if (workerOn && shapeOn && e.colourNode.size() == e.vertices.size()) {
        // Shape at the block's 17 x 17 grid nodes, then bilinear per vertex (the colour cell and weights above).
        const int gx0 = e.bx, gz0 = e.bz;   // the block corner in grid nodes (as the colour cells above)
        auto At = [gx0, gz0](int x, int z) {
            return fillInput ? fillInput->shapeHeights[(z - gz0 + 8) * 33 + x - gx0 + 8] : terrain_heights::At(x, z);
        };
        unsigned char node[289][3];
        for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
            const int gx = gx0 + r, gz = gz0 + c;
            const float h0 = At(gx, gz);
            unsigned char* out = node[r * 17 + c];
            out[0] = out[1] = 128; out[2] = 255;
            if (!std::isfinite(h0)) continue;
            float sum[2] = {}; int n[2] = {};
            for (int dz = -7; dz <= 7; ++dz) for (int dx = -7; dx <= 7; ++dx) {
                const int ring = (std::max)(std::abs(dx), std::abs(dz));
                const int band = ring >= 1 && ring <= 3 ? 0 : ring >= 4 ? 1 : -1;
                if (band < 0) continue;
                const float h = At(gx + dx, gz + dz);
                if (!std::isfinite(h)) continue;
                sum[band] += (h - h0) / float(dx * dx + dz * dz); ++n[band];
            }
            const float k0 = n[0] ? sum[0] / n[0] : 0.f, k1 = n[1] ? sum[1] / n[1] : 0.f;
            out[0] = (unsigned char)std::lround(127.5f + 127.5f * (std::max)(-1.f, (std::min)(1.f, k0 / shapeRangeMid)));
            out[1] = (unsigned char)std::lround(127.5f + 127.5f * (std::max)(-1.f, (std::min)(1.f, k1 / shapeRangeLarge)));
            static const int dir[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
            float occl = 0.f;
            for (const auto& d : dir) {
                float best = 0.f;
                const float stride = terrain_heights::Cell * std::sqrt(float(d[0] * d[0] + d[1] * d[1]));
                for (int k = 1; k <= 8; ++k) {
                    const float h = At(gx + d[0] * k, gz + d[1] * k);
                    if (!std::isfinite(h)) break;
                    const float rise = h - h0, run = stride * float(k);
                    if (rise > 0.f) best = (std::max)(best, rise / std::sqrt(rise * rise + run * run));
                }
                occl += best;
            }
            out[2] = (unsigned char)std::lround(255.f * (std::max)(0.f, 1.f - occl / 8.f));
        }
        static const int offset[4] = {0, 17, 1, 18};
        AllocPoint();
        e.shape.resize(e.vertices.size());
        for (size_t k = 0; k < e.vertices.size(); ++k) {
            const int base = e.colourNode[k];
            const unsigned short* w4 = &e.colourWeight[k * 4];
            int sum3[3] = {128, 128, 128};
            for (int j = 0; j < 4; ++j) for (int ch = 0; ch < 3; ++ch) sum3[ch] += node[base + offset[j]][ch] * w4[j];
            // D3D colour ARGB in a DWORD: red at bits 16-23.
            e.shape[k] = (DWORD((std::min)(255, sum3[0] >> 8)) << 16) | (DWORD((std::min)(255, sum3[1] >> 8)) << 8) | DWORD((std::min)(255, sum3[2] >> 8));
        }
    }
    if (workerOn && rockFieldRadius > 0.f && e.colourNode.size() == e.vertices.size()) {
        // Rock at the block's grid nodes and a K-node apron, blurred to the 17 x 17 nodes (or, with rock_field_inside,
        // a two-sided distance to the rock edge), then bilinear per vertex.
        const bool twoSided = rockFieldInside > 0.f;
        const float reach = twoSided ? (std::max)(rockFieldRadius, rockFieldInside) : rockFieldRadius;
        const int K = (std::max)(1, (std::min)(6, int(std::ceil(reach / terrain_heights::Cell)) + (twoSided ? 1 : 0)));
        const float sigma = (std::max)(.5f, .5f * rockFieldRadius / terrain_heights::Cell);
        const int S = 17 + 2 * K;
        const LONG landIndex = rockGameOn ? rock_ground::active : -1;
        const rock_ground::Land* land = landIndex >= 0 && landIndex < 5 ? &rock_ground::lands[landIndex] : nullptr;
        float rock[(17 + 12) * (17 + 12)];
        unsigned char gameNode[289] = {};
        // rock_field_fine: the fine heights over the apron (one extra fine point each side for the differences).
        std::vector<float> fy;
        const int FN = S * F + 3;   // fine points: from node (bx - K) less half a cell less one, F per node
        const int FX0 = (e.bx - K) * F - F / 2 - 1, FZ0 = (e.bz - K) * F - F / 2 - 1;
        if (rockFieldFine && F > 1) {
            fy.resize(size_t(FN) * FN);
            for (int pz = 0; pz < FN; ++pz) for (int px = 0; px < FN; ++px) fy[size_t(pz) * FN + px] = Limited(FX0 + px, FZ0 + pz, F);
        }
        for (int b = 0; b < S; ++b) for (int a = 0; a < S; ++a) {
            const int gx = e.bx - K + a, gz = e.bz - K + b;
            const float h0 = Game(gx, gz);
            float steepest = 0.f;
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dz) continue;
                const float run = terrain_heights::Cell * ((dx && dz) ? 1.41421356f : 1.f);
                steepest = (std::max)(steepest, std::fabs(Game(gx + dx, gz + dz) - h0) / run);
            }
            const float up = 1.f / std::sqrt(1.f + steepest * steepest);
            float v = 1.f - Smoothstep(rockFieldLo, (std::max)(rockFieldHi, rockFieldLo + 1e-3f), up);
            if (!fy.empty()) {
                // The steepest fine point within half a cell of the node (central differences on the fine heights).
                const float step2 = 2.f * terrain_heights::Cell / F;
                float worst = 1.f;
                const int cx = a * F + F / 2 + 1, cz = b * F + F / 2 + 1;   // the node in fy
                for (int qz = -F / 2; qz <= F / 2; ++qz) for (int qx = -F / 2; qx <= F / 2; ++qx) {
                    const int px = cx + qx, pz = cz + qz;
                    if (px < 1 || pz < 1 || px >= FN - 1 || pz >= FN - 1) continue;
                    const float ddx = (fy[size_t(pz) * FN + px + 1] - fy[size_t(pz) * FN + px - 1]) / step2;
                    const float ddz = (fy[size_t(pz + 1) * FN + px] - fy[size_t(pz - 1) * FN + px]) / step2;
                    worst = (std::min)(worst, 1.f / std::sqrt(1.f + ddx * ddx + ddz * ddz));
                }
                v = (std::max)(v, 1.f - Smoothstep(rockFieldLo, (std::max)(rockFieldHi, rockFieldLo + 1e-3f), worst));
            }
            if (land) {
                // The file's table share, 3 x 3 mean (single-node specks and one-node altitude lines count less),
                // rock from a mean of rock_field_game_lo..hi.
                using terrain_heights::Side;
                float m = 0.f;
                for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                    const int x = (std::max)(0, (std::min)(Side - 1, gx + dx)), z = (std::max)(0, (std::min)(Side - 1, gz + dz));
                    m += land->share[size_t(z) * Side + x];
                }
                m *= 1.f / (9.f * 255.f);
                const float g = Smoothstep(rockGameLo, (std::max)(rockGameHi, rockGameLo + 1e-3f), m);
                v = (std::max)(v, g);
                const int r = a - K, c = b - K;
                if (r >= 0 && r < 17 && c >= 0 && c < 17) gameNode[r * 17 + c] = (unsigned char)std::lround(255.f * g);
            }
            rock[b * S + a] = v;
        }
        float wk[13 * 13]; float wsum = 0.f;
        for (int dz = -K; dz <= K; ++dz) for (int dx = -K; dx <= K; ++dx) {
            const float d2 = float(dx * dx + dz * dz);
            const float v = d2 > float((K + .5f) * (K + .5f)) ? 0.f : std::exp(-d2 / (2.f * sigma * sigma));
            wk[(dz + K) * (2 * K + 1) + dx + K] = v; wsum += v;
        }
        unsigned char node[289];
        if (!twoSided) {
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                float sum = 0.f;
                for (int dz = -K; dz <= K; ++dz) for (int dx = -K; dx <= K; ++dx)
                    sum += wk[(dz + K) * (2 * K + 1) + dx + K] * rock[(c + K + dz) * S + r + K + dx];
                node[r * 17 + c] = (unsigned char)std::lround(255.f * (std::max)(0.f, (std::min)(1.f, sum / wsum)));
            }
        } else {
            // Two-sided: distance (nodes) to the nearest node of the other kind within K, less half a node (the edge
            // lies between them); 0.5 -/+ 0.5 x distance / reach. Then 3 x 3 binomial smoothing at the 17 x 17 nodes.
            float sd[(17 + 12) * (17 + 12)];
            float depth[(17 + 12) * (17 + 12)];   // rock_field_scale: rock nodes' distance to the edge (units)
            int nearest[(17 + 12) * (17 + 12)];   // grass nodes: the nearest rock node
            for (int b = 1; b < S - 1; ++b) for (int a = 1; a < S - 1; ++a) {
                const bool in = rock[b * S + a] >= .5f;
                float best = float((K + 1) * (K + 1));
                int bestAt = -1;
                for (int dz = -K; dz <= K; ++dz) {
                    const int bb = b + dz;
                    if (bb < 0 || bb >= S) continue;
                    for (int dx = -K; dx <= K; ++dx) {
                        const int aa = a + dx;
                        if (aa < 0 || aa >= S || (rock[bb * S + aa] >= .5f) == in) continue;
                        const float q = float(dx * dx + dz * dz);
                        if (q < best) { best = q; bestAt = bb * S + aa; }
                    }
                }
                const float d = (std::sqrt(best) - .5f) * terrain_heights::Cell;
                depth[b * S + a] = in ? d + .5f * terrain_heights::Cell : 0.f;
                nearest[b * S + a] = in ? -1 : bestAt;
                sd[b * S + a] = in ? .5f + .5f * (std::min)(1.f, d / rockFieldInside) : .5f - .5f * (std::min)(1.f, d / rockFieldRadius);
            }
            if (rockFieldScale > 0.f) {
                // The nearest rock node's depth sets this grass node's reach (rows and columns at the grid's rim keep
                // the full reach: their rock depth is not known).
                for (int b = 1; b < S - 1; ++b) for (int a = 1; a < S - 1; ++a) {
                    const int n = nearest[b * S + a];
                    if (rock[b * S + a] >= .5f || n < 0) continue;
                    const int nb = n / S, na = n % S;
                    if (nb < 1 || nb >= S - 1 || na < 1 || na >= S - 1) continue;
                    const float own = (std::max)(terrain_heights::Cell, (std::min)(rockFieldRadius, rockFieldScale * depth[n]));
                    const float d = .5f - sd[b * S + a];   // .5 x distance / rockFieldRadius
                    const float dist = 2.f * d * rockFieldRadius;
                    sd[b * S + a] = .5f - .5f * (std::min)(1.f, dist / own);
                }
            }
            static const float bw[3] = {.25f, .5f, .25f};
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                float sum = 0.f;
                for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx)
                    sum += bw[dz + 1] * bw[dx + 1] * sd[(c + K + dz) * S + r + K + dx];
                node[r * 17 + c] = (unsigned char)std::lround(255.f * (std::max)(0.f, (std::min)(1.f, sum)));
            }
        }
        static const int offset[4] = {0, 17, 1, 18};
        AllocPoint();
        e.rockField.resize(e.vertices.size());
        for (size_t k = 0; k < e.vertices.size(); ++k) {
            const int base = e.colourNode[k];
            const unsigned short* w4 = &e.colourWeight[k * 4];
            int sum = 128;
            for (int j = 0; j < 4; ++j) sum += node[base + offset[j]] * w4[j];
            e.rockField[k] = (unsigned char)(std::min)(255, sum >> 8);
        }
        if (rockGameOn) {
            e.rockGame.resize(e.vertices.size());
            for (size_t k = 0; k < e.vertices.size(); ++k) {
                const int base = e.colourNode[k];
                const unsigned short* w4 = &e.colourWeight[k * 4];
                int sum = 128;
                for (int j = 0; j < 4; ++j) sum += gameNode[base + offset[j]] * w4[j];
                e.rockGame[k] = (unsigned char)(std::min)(255, sum >> 8);
            }
        }
    }
    if (workerOn && FieldOn() && !field.empty()) {
        AllocPoint();
        e.alpha.resize(e.vertices.size());
        for (size_t k = 0; k < e.vertices.size(); ++k) {
            const Vertex& v = e.vertices[k];
            const int ci = int(std::floor(v.x / terrain_heights::Cell)), cj = int(std::floor(v.z / terrain_heights::Cell));
            e.alpha[k] = FieldAlpha(v.x, v.z, inlandOnly && !(shoreMesh && ShoreCell(ci, cj)));
        }
    }
    LARGE_INTEGER t1; QueryPerformanceCounter(&t1);
    InterlockedExchangeAdd64(&buildTicks, t1.QuadPart - t0.QuadPart);
    InterlockedIncrement(&builds);
    if (vertexHash && LogFile) {
        DWORD hv = 2166136261u;
        auto mix = [&](const void* data, size_t bytes) { const unsigned char* c = static_cast<const unsigned char*>(data); for (size_t k = 0; k < bytes; ++k) hv = (hv ^ c[k]) * 16777619u; };
        for (const Vertex& v : e.vertices) mix(&v.x, 6 * sizeof(float));
        if (!e.indices.empty()) mix(e.indices.data(), e.indices.size() * sizeof(e.indices[0]));
        LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"terrain-mesh-hash\",\"frame\":%ld,\"block\":[%d,%d],\"fine\":%d,\"worker\":%d,\"vertices\":%u,\"indices\":%u,\"hash\":\"%08lx\",\"ms\":%.2f}\n",
            Frames, e.bx, e.bz, F, (onWorker || fillInput) ? 1 : 0, unsigned(e.vertices.size()), unsigned(e.indices.size()), hv,
            1000.0 * double(t1.QuadPart - t0.QuadPart) / double(freq.QuadPart));
        ReleaseSRWLockExclusive(&LogLock);
    }
}
// Builds a block's mesh on the game thread. False: memory was refused. A mesh the block had then stands, complete (its
// replacement is built apart), else the block has none and the game's own terrain is drawn for it. Not tried again
// before RefusedRetry frames, and only one such block a frame: a refused build can cost as much as a good one.
static bool BuildNow(Entry& e) {
    static LONG retried = -1;
    if (e.retryAt) {
        if (Frames < e.retryAt || retried == Frames) return false;
        retried = Frames;
    }
    const bool had = !e.indices.empty();
    Entry fresh;
    fresh.block = e.block; fresh.bx = e.bx; fresh.bz = e.bz; fresh.lastUse = e.lastUse;
    frame_trace::Timer timing(frame_trace::BuildMs);
    try {
        if (!had) Build(e);
        else { Build(fresh); e = std::move(fresh); }
    } catch (...) {
        if (!had) e = std::move(fresh);   // half built: give its memory back
        e.retryAt = Frames + RefusedRetry;
        NoteRefused("block", e.bx, e.bz);
        return false;
    }
    e.retryAt = 0;
    return true;
}
static void ApplyMap(const Entry& e, Variant& w) {
    const float x0 = e.bx * terrain_heights::Cell, z0 = e.bz * terrain_heights::Cell;
    for (Vertex& v : w.vertices) {
        const float lx = v.x - x0, lz = v.z - z0;
        v.u = w.map[0] * lx + w.map[1] * lz + w.map[2];
        v.v = w.map[3] * lx + w.map[4] * lz + w.map[5];
    }
}
// [mesh] rock_field: the field in the vertex colour's red (green, blue and alpha kept).
static void StampRockField(const Entry& e, Variant& w) {
    if (e.rockField.size() != w.vertices.size()) return;
    for (size_t k = 0; k < w.vertices.size(); ++k)
        w.vertices[k].diffuse = (w.vertices[k].diffuse & 0xff00ffffu) | (DWORD(e.rockField[k]) << 16);
    if (e.rockGame.size() != w.vertices.size()) return;
    for (size_t k = 0; k < w.vertices.size(); ++k)
        w.vertices[k].diffuse = (w.vertices[k].diffuse & 0xffff00ffu) | (DWORD(e.rockGame[k]) << 8);
}
// Vertex colour: bilinear between the game's colours at the grid nodes
// (nodes the game did not draw take their nearest drawn neighbour's).
static void ApplyColours(const Entry& e, Variant& w) {
    DWORD node[289][2]; unsigned char have[289];
    memcpy(node, w.node, sizeof(node)); memcpy(have, w.known, sizeof(have));
    for (int pass = 0; pass < 32; ++pass) {
        bool missing = false, changed = false;
        unsigned char next[289]; memcpy(next, have, sizeof(next));
        for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
            if (have[r * 17 + c]) continue;
            missing = true;
            for (int k = 0; k < 4; ++k) {
                const int rr = r + (k == 0) - (k == 1), cc = c + (k == 2) - (k == 3);
                if (rr < 0 || cc < 0 || rr > 16 || cc > 16 || !have[rr * 17 + cc]) continue;
                node[r * 17 + c][0] = node[rr * 17 + cc][0]; node[r * 17 + c][1] = node[rr * 17 + cc][1]; next[r * 17 + c] = 1; changed = true; break;
            }
        }
        memcpy(have, next, sizeof(have));
        if (!missing || !changed) break;
    }
    const bool solid = terrain_heights::seabedDepth > 0;
    const float x0 = e.bx * terrain_heights::Cell, z0 = e.bz * terrain_heights::Cell;
    const bool madeAlpha = e.alpha.size() == w.vertices.size();
    const bool madeShape = e.shape.size() == w.vertices.size();
    if (e.colourNode.size() == w.vertices.size() && e.colourWeight.size() == w.vertices.size() * 4) {
        // Integer path (worker meshes): two 8-bit channels per multiply, rounded as the float path (within 1/255).
        static const int offset[4] = {0, 17, 1, 18};
        const bool diffuseUnused = madeShape && (solid || FieldOn());
        if (diffuseUnused) {
            const bool fieldOnNow = FieldOn();
            for (size_t k = 0; k < w.vertices.size(); ++k) {
                Vertex& v = w.vertices[k];
                const int base = e.colourNode[k];
                const unsigned short* w4 = &e.colourWeight[k * 4];
                DWORD lo = 0x00800080u, hi = 0x00800080u;
                for (int j = 0; j < 4; ++j) {
                    const DWORD q = node[base + offset[j]][1];
                    lo += (q & 0x00ff00ffu) * w4[j];
                    hi += ((q >> 8) & 0x00ff00ffu) * w4[j];
                }
                const DWORD outSpec = ((lo >> 8) & 0x00ff00ffu) | (hi & 0xff00ff00u);
                DWORD outDiff = e.shape[k];
                if (fieldOnNow && madeAlpha) outDiff |= (DWORD(e.alpha[k]) << 24);
                else if (fieldOnNow) {
                    const int ci = int(std::floor(v.x / terrain_heights::Cell)), cj = int(std::floor(v.z / terrain_heights::Cell));
                    outDiff |= (DWORD(FieldAlpha(v.x, v.z, inlandOnly && !(shoreMesh && ShoreCell(ci, cj)))) << 24);
                } else {
                    outDiff |= 0xff000000u;
                }
                v.diffuse = outDiff; v.specular = outSpec;
            }
            StampRockField(e, w);
            w.vb.dirty = true;
            return;
        }
        for (size_t k = 0; k < w.vertices.size(); ++k) {
            Vertex& v = w.vertices[k];
            const int base = e.colourNode[k];
            const unsigned short* w4 = &e.colourWeight[k * 4];
            DWORD out[2];
            for (int ch = 0; ch < 2; ++ch) {
                DWORD lo = 0x00800080u, hi = 0x00800080u;
                for (int j = 0; j < 4; ++j) {
                    const DWORD q = node[base + offset[j]][ch];
                    lo += (q & 0x00ff00ffu) * w4[j];
                    hi += ((q >> 8) & 0x00ff00ffu) * w4[j];
                }
                out[ch] = ((lo >> 8) & 0x00ff00ffu) | (hi & 0xff00ff00u);
            }
            if (solid) out[0] |= 0xff000000u;
            if (FieldOn() && madeAlpha) out[0] = (out[0] & 0x00ffffffu) | (DWORD(e.alpha[k]) << 24);
            else if (FieldOn()) {
                const int ci = int(std::floor(v.x / terrain_heights::Cell)), cj = int(std::floor(v.z / terrain_heights::Cell));
                out[0] = (out[0] & 0x00ffffffu) | (DWORD(FieldAlpha(v.x, v.z, inlandOnly && !(shoreMesh && ShoreCell(ci, cj)))) << 24);
            }
            if (madeShape) out[0] = (out[0] & 0xff000000u) | e.shape[k];
            v.diffuse = out[0]; v.specular = out[1];
        }
        StampRockField(e, w);
        w.vb.dirty = true;
        return;
    }
    size_t vertexIndex = 0;
    for (Vertex& v : w.vertices) {
        const size_t vk = vertexIndex++;
        const float fx = (std::min)(16.f, (std::max)(0.f, (v.x - x0) / terrain_heights::Cell));
        const float fz = (std::min)(16.f, (std::max)(0.f, (v.z - z0) / terrain_heights::Cell));
        const int r = (std::min)(15, int(fx)), c = (std::min)(15, int(fz));
        const float tx = fx - r, tz = fz - c;
        const float wt[4] = {(1 - tx) * (1 - tz), tx * (1 - tz), (1 - tx) * tz, tx * tz};
        DWORD out[2] = {};
        for (int ch = 0; ch < 2; ++ch) {
            const DWORD q[4] = {node[r * 17 + c][ch], node[(r + 1) * 17 + c][ch], node[r * 17 + c + 1][ch], node[(r + 1) * 17 + c + 1][ch]};
            for (int shift = 0; shift < 32; shift += 8) {
                float sum = 0;
                for (int k = 0; k < 4; ++k) sum += wt[k] * float((q[k] >> shift) & 0xff);
                out[ch] |= DWORD((std::min)(255.f, sum + .5f)) << shift;
            }
        }
        if (solid) out[0] |= 0xff000000u;   // as for the game's vertices: the material sets opacity
        if (FieldOn() && madeAlpha) out[0] = (out[0] & 0x00ffffffu) | (DWORD(e.alpha[vk]) << 24);
        else if (FieldOn()) {
            const int ci = int(std::floor(v.x / terrain_heights::Cell)), cj = int(std::floor(v.z / terrain_heights::Cell));
            out[0] = (out[0] & 0x00ffffffu) | (DWORD(FieldAlpha(v.x, v.z, inlandOnly && !(shoreMesh && ShoreCell(ci, cj)))) << 24);
        }
        v.diffuse = out[0]; v.specular = out[1];
    }
    StampRockField(e, w);
    w.vb.dirty = true;
}

// Per-frame totals for one logged frame: what the game sent against what was drawn.
static LONG countFrame = 0;
static LONG frameGameVertices = 0, frameGameTriangles = 0, frameVertices = 0, frameTriangles = 0, frameDraws = 0, frameKept = 0;
static bool statsDone = false;
// Whole-land figures, once: cells, triangles, and how far the surface leaves
// the game's triangles on dry land (raw and after mesh_max_dev).
static void LogStats() {
    statsDone = true;
    if (!LogFile) return;
    using namespace terrain_heights;
    const int F = fine;
    long long cells = 0, dry = 0, changedDiagonal = 0, holeFlags = 0;
    // Deviation of the drawn surface from the game's flat triangles on dry
    // ground (every corner altitude 4 or more), by the game's slope:
    // < 15, 15-30, 30-45, >= 45 degrees. Per class: samples, > 0.25, > 0.5,
    // > 1, > 2 units, and the maximum; the raw surface (before walk_dev) too.
    long long n[4] = {}, over[4][4] = {}, overRaw[4][4] = {};
    float worst[4] = {}, worstRaw[4] = {};
    static const float limits[4] = {.25f, .5f, 1.f, 2.f};
    for (int j = 0; j < Cells; ++j) for (int i = 0; i < Cells; ++i) {
        if (!std::isfinite(heights[j * Side + i])) continue;
        ++cells;
        if (Flags(i, j) & 0x200) ++holeFlags;
        if (Diagonal(i, j) != GameDiagonal(i, j)) ++changedDiagonal;
        if ((std::min)((std::min)(Alt(i, j), Alt(i + 1, j)), (std::min)(Alt(i, j + 1), Alt(i + 1, j + 1))) < 4) continue;
        ++dry;
        for (int z = 0; z < F; ++z) for (int x = 0; x < F; ++x) {
            const int X = i * F + x, Z = j * F + z;
            const float g = GameSurface(X, Z, F);
            const float dl = std::abs(Limited(X, Z, F) - g), dr = std::abs(Surface(X, Z, F) - g);
            const float angle = SlopeAt(X, Z, F);
            const int k = angle < 15.f ? 0 : angle < 30.f ? 1 : angle < 45.f ? 2 : 3;
            ++n[k];
            worst[k] = (std::max)(worst[k], dl); worstRaw[k] = (std::max)(worstRaw[k], dr);
            for (int m = 0; m < 4; ++m) { if (dl > limits[m]) ++over[k][m]; if (dr > limits[m]) ++overRaw[k][m]; }
        }
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-mesh-stats\",\"frame\":%ld,\"fine\":%d,\"diagonal\":%d,\"diag_max\":%.2f,\"walk_dev\":%.2f,\"walk_slope\":%.1f,\"crease\":%.1f,"
        "\"cells\":%lld,\"hole_cells\":%lld,\"dry_cells\":%lld,\"diagonals_changed\":%lld,\"game_triangles\":%lld,\"mesh_triangles\":%lld,\"classes\":[",
        Frames, F, diagonal, diagMax, walkDev, walkSlope, creaseHi, cells, holeFlags, dry, changedDiagonal, 2 * cells, 2LL * F * F * cells);
    for (int k = 0; k < 4; ++k)
        fprintf(LogFile, "%s{\"samples\":%lld,\"over\":[%lld,%lld,%lld,%lld],\"max\":%.3f,\"raw_over\":[%lld,%lld,%lld,%lld],\"raw_max\":%.3f}",
            k ? "," : "", n[k], over[k][0], over[k][1], over[k][2], over[k][3], worst[k], overRaw[k][0], overRaw[k][1], overRaw[k][2], overRaw[k][3], worstRaw[k]);
    fprintf(LogFile, "],\"class_degrees\":[0,15,30,45]}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
static void CountFrame(DWORD gameVertices, DWORD gameIndices, const Entry* e, size_t drawnTriangles = 0) {
    const LONG frame = Frames;
    if (frame != statsFrame) return;
    if (countFrame != frame) {
        countFrame = frame;
        frameGameVertices = frameGameTriangles = frameVertices = frameTriangles = frameDraws = frameKept = 0;
    }
    frameGameVertices += LONG(gameVertices); frameGameTriangles += LONG(gameIndices / 3);
    if (e) { frameVertices += LONG(e->vertices.size()); frameTriangles += LONG(drawnTriangles); ++frameDraws; }
    else ++frameKept;
}
static void LogFrame() {
    static LONG logged = 0;
    if (!LogFile || countFrame == 0 || Frames <= countFrame || logged == countFrame) return;
    logged = countFrame;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-mesh-frame\",\"frame\":%ld,\"replaced_draws\":%ld,\"kept_draws\":%ld,"
        "\"game_vertices\":%ld,\"game_triangles\":%ld,\"mesh_vertices\":%ld,\"mesh_triangles\":%ld,"
        "\"filled_cells\":%ld,\"fill_near\":%ld,\"replaced_total\":%ld,\"kept_total\":%ld,\"refused_block\":%ld,\"refused_fit\":%ld,\"refused_shape\":%ld,\"cached_fit\":%ld,\"refreshed_nodes\":%ld,\"variants\":%ld,\"builds\":%ld,\"cache\":%zu}\n",
        countFrame, frameDraws, frameKept, frameGameVertices, frameGameTriangles, frameVertices, frameTriangles,
        filledCells, fillNear, replaced, kept, refusedBlock, refusedFit, refusedShape, cachedFit, refreshedNodes, variantsMade, builds, cache.size());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"mesh", L"enabled", 0, configuration) != 0;
    inlandOnly = GetPrivateProfileIntW(L"mesh", L"inland_only", 0, configuration) != 0;
    cellLog = GetPrivateProfileIntW(L"mesh", L"cell_log", 0, configuration) != 0;
    { const UINT fill = GetPrivateProfileIntW(L"mesh", L"shore_fill", 0, configuration); shoreFill = fill != 0; shoreFillNearOnly = fill == 2; }
    diagSteep = GetPrivateProfileIntW(L"mesh", L"diag_steep", 0, configuration) != 0;
    diagSteepSet = diagSteep;
    const int f = int(GetPrivateProfileIntW(L"mesh", L"fine", 4, configuration));
    fine = f == 1 || f == 2 || f == 4 || f == 8 ? f : 4;
    // [mesh] dense_needs_large_address=1: dense terrain only with the 4 GB executable; otherwise the pre-dense values
    // (fine<=4, no rock relief). dense_assume_small_address=1 (debug) acts as if the executable were 2 GB.
    const int fineIni = fine;
    const bool denseFallback = GetPrivateProfileIntW(L"mesh", L"dense_needs_large_address", 0, configuration) != 0 &&
        (GetPrivateProfileIntW(L"mesh", L"dense_assume_small_address", 0, configuration) != 0 || !bw_address_space::LargeAddressAware());
    if (denseFallback && fine > 4) fine = 4;
    diagonal = (std::min)(2, (std::max)(0, int(GetPrivateProfileIntW(L"mesh", L"diagonal", 2, configuration))));
    smooth = GetPrivateProfileIntW(L"mesh", L"smooth", 1, configuration) != 0;
    cacheBlocks = (std::max)(16, (std::min)(1024, int(GetPrivateProfileIntW(L"mesh", L"cache", 160, configuration))));
    keptLog = LONG(GetPrivateProfileIntW(L"mesh", L"kept_log", 0, configuration));
    vertexHash = GetPrivateProfileIntW(L"mesh", L"vertex_hash", 0, configuration) != 0;
    cacheBudgetMb = (std::max)(0, int(GetPrivateProfileIntW(L"mesh", L"cache_mb", 0, configuration)));
    workerOn = GetPrivateProfileIntW(L"mesh", L"worker", 0, configuration) != 0 && inlandOnly;
    shapeOn = GetPrivateProfileIntW(L"mesh", L"shape", 0, configuration) != 0;
    {
        wchar_t text[32] = {};
        rockFieldRadius = 0.f;
        GetPrivateProfileStringW(L"mesh", L"rock_field", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f) rockFieldRadius = (std::min)(60.f, v); }
        GetPrivateProfileStringW(L"mesh", L"rock_field_lo", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v)) rockFieldLo = v; }
        GetPrivateProfileStringW(L"mesh", L"rock_field_hi", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v)) rockFieldHi = v; }
        rockFieldFine = GetPrivateProfileIntW(L"mesh", L"rock_field_fine", 0, configuration) != 0;
        rockFieldScale = 0.f;
        GetPrivateProfileStringW(L"mesh", L"rock_field_scale", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f) rockFieldScale = (std::min)(20.f, v); }
        rockFieldInside = 0.f;
        GetPrivateProfileStringW(L"mesh", L"rock_field_inside", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > 0.f) rockFieldInside = (std::min)(60.f, v); }
        const bool wasGame = rockGameOn;
        rockGameOn = rockFieldRadius > 0.f && workerOn && GetPrivateProfileIntW(L"mesh", L"rock_field_game", 0, configuration) != 0;
        GetPrivateProfileStringW(L"mesh", L"rock_field_game_lo", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v)) rockGameLo = v; }
        GetPrivateProfileStringW(L"mesh", L"rock_field_game_hi", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v)) rockGameHi = v; }
        if (rockGameOn) {
            rock_ground::Load();
            if (!wasGame) flagsCount = -1;   // identify the land at the next flags fill
        }
        if (rockFieldRadius > 0.f && !workerOn && LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-rock-field\",\"warning\":\"rock_field needs worker=1; off\"}\n");
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"mesh", L"shape_range", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > .01f) shapeRangeMid = v; }
        GetPrivateProfileStringW(L"mesh", L"shape_range_large", L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v > .01f) shapeRangeLarge = v; }
    }
    workerRing = (std::max)(1, (std::min)(4, int(GetPrivateProfileIntW(L"mesh", L"worker_ring", 2, configuration))));
    // Leave 16 slots for demand loads. Fine=8 has a much larger working set.
    const int fill = int(GetPrivateProfileIntW(L"mesh", L"worker_fill", 0, configuration));
    workerFill = workerOn && fine <= 4 && fill > 0 ? (std::min)({fill, 192, cacheBlocks - 16}) : 0;
    workerFillAll = workerOn && GetPrivateProfileIntW(L"mesh", L"worker_fill_all", 0, configuration) != 0;
    workerFillMb = size_t((std::max)(8, (std::min)(1024, int(GetPrivateProfileIntW(L"mesh", L"worker_fill_mb", 64, configuration)))));
    if (workerFillAll) workerFill = (std::max)(16, cacheBlocks - 16);
    failAllocEvery = LONG(GetPrivateProfileIntW(L"mesh", L"fail_alloc_every", 0, configuration));
    failAllocUntil = LONG(GetPrivateProfileIntW(L"mesh", L"fail_alloc_until", 0, configuration));
    try { cache.reserve(size_t(cacheBlocks)); } catch (...) { NoteRefused("cache", -1, -1); }   // it then grows as needed
    statsFrame = LONG(GetPrivateProfileIntW(L"mesh", L"stats_frame", 2000, configuration));
    holes = GetPrivateProfileIntW(L"mesh", L"holes", 0, configuration) != 0;
    compare = GetPrivateProfileIntW(L"mesh", L"compare", 0, configuration) != 0;
    auto readFloat = [&](const wchar_t* key, float& value, float lo, float hi) {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"mesh", key, L"", text, 32, configuration);
        if (text[0]) { const float v = float(_wtof(text)); if (std::isfinite(v) && v >= lo && v <= hi) value = v; }
    };
    readFloat(L"crease", creaseHi, 1.f, 180.f);
    readFloat(L"max_dev", maxDev, 0.f, 100.f);
    readFloat(L"waterline_depth", waterlineDepth, .021f, 5.f);
    readFloat(L"shore_field", fieldRange, 0.f, 100.f);
    shoreMesh = GetPrivateProfileIntW(L"mesh", L"shore_mesh", 0, configuration) != 0;
    settleRebuild = LONG(GetPrivateProfileIntW(L"mesh", L"settle_rebuild", 0, configuration));
    shoreSmooth = GetPrivateProfileIntW(L"mesh", L"shore_smooth", 0, configuration) != 0;
    shoreNormals = GetPrivateProfileIntW(L"mesh", L"shore_normals", 0, configuration) != 0;
    fieldCubic = GetPrivateProfileIntW(L"mesh", L"shore_cubic", 0, configuration) != 0;
    readFloat(L"shore_squash", shoreSquash, .01f, 100.f);
    readFloat(L"shore_lift", shoreLift, 0.f, 10.f);
    readFloat(L"shore_slope", shoreSlope, 0.f, 100.f);
    readFloat(L"shore_slope_depth", shoreSlopeDepth, 0.f, 10.f);
    readFloat(L"shore_continuous", shoreContinuous, 0.f, 100.f);
    shoreContinuousSet = shoreContinuous;
    readFloat(L"shore_continuous_top", shoreContinuousTop, 0.f, 100.f);
    readFloat(L"shore_continuous_fade", shoreContinuousFade, .01f, 100.f);
    readFloat(L"cliff_split", cliffSplit, 0.f, 89.f);
    cliffSplitSet = cliffSplit;
    auto readAt = [&](const wchar_t* key, LONG* from, LONG* to, float* value, int& count) {
        wchar_t t[512] = {};
        GetPrivateProfileStringW(L"mesh", key, L"", t, 512, configuration);
        count = 0;
        for (wchar_t* q = t; *q && count < 16;) {
            wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
            if (e == q || *e != L'-') break;
            wchar_t* bStart = e + 1; const long b = wcstol(bStart, &e, 10);
            if (e == bStart || *e != L':') break;
            wchar_t* vStart = e + 1; const double v = wcstod(vStart, &e);
            if (e == vStart || !std::isfinite(v)) break;
            from[count] = a; to[count] = b; value[count] = float(v); ++count;
            q = e; while (*q == L',' || *q == L' ') ++q;
        }
    };
    readAt(L"cliff_split_at", cliffAtFrom, cliffAtTo, cliffAtValue, cliffAtCount);
    readAt(L"diag_steep_at", steepAtFrom, steepAtTo, steepAtValue, steepAtCount);
    readFloat(L"contour_smooth", contourSmooth, 0.f, 4.f);
    contourSmoothSet = contourSmooth;
    readFloat(L"contour_slope", contourSlope, 0.f, 89.f);
    contourTan = std::tan(contourSlope * 3.14159265f / 180.f);
    staticBuffers = GetPrivateProfileIntW(L"mesh", L"static_buffers", 0, configuration) != 0;
    variantLean = GetPrivateProfileIntW(L"mesh", L"variant_lean", 0, configuration) != 0;
    variantVbAge = LONG(GetPrivateProfileIntW(L"mesh", L"variant_vb_age", 0, configuration));
    memoryLogEvery = LONG(GetPrivateProfileIntW(L"mesh", L"memory_log_every", 0, configuration));
    readFloat(L"contour_shift", contourShift, 0.f, 4.f);
    contourSpireGuard = GetPrivateProfileIntW(L"mesh", L"contour_spire_guard", 1, configuration) != 0;
    readFloat(L"cliff_normal_smooth", cliffNormalSmooth, 0.f, 1.f);
    cliffNormalSmoothSet = cliffNormalSmooth;
    { wchar_t t[64] = {}; GetPrivateProfileStringW(L"mesh", L"contour_all_cells", L"", t, 64, configuration);
      wchar_t* e = nullptr; const long a = wcstol(t, &e, 10); if (e != t && *e == L'-') { contourAllFrom = a; contourAllTo = wcstol(e + 1, nullptr, 10); } }
    readAt(L"contour_smooth_at", contourAtFrom, contourAtTo, contourAtValue, contourAtCount);
    readAt(L"shore_continuous_at", continuousAtFrom, continuousAtTo, continuousAtValue, continuousAtCount);
    readAt(L"cliff_normal_smooth_at", cliffSmoothAtFrom, cliffSmoothAtTo, cliffSmoothAtValue, cliffSmoothAtCount);
    readFloat(L"rock_noise", rockNoise, 0.f, 10.f);
    rockNoiseSet = rockNoise;
    readFloat(L"rock_noise_size", rockNoiseSize, .5f, 100.f);
    rockNoiseSizeSet = rockNoiseSize;
    readAt(L"rock_noise_size_at", rockSizeAtFrom, rockSizeAtTo, rockSizeAtValue, rockSizeAtCount);
    readFloat(L"rock_side", rockSide, 0.f, 4.f);
    rockSideSet = rockSide;
    readAt(L"rock_side_at", rockSideAtFrom, rockSideAtTo, rockSideAtValue, rockSideAtCount);
    rockSplitBase = rockSplitBaseSet = GetPrivateProfileIntW(L"mesh", L"rock_split_base", 0, configuration) != 0;
    readFloat(L"rock_normal_mix", rockNormalMix, 0.f, 1.f);
    rockNormalMixSet = rockNormalMix;
    readAt(L"rock_normal_mix_at", rockMixAtFrom, rockMixAtTo, rockMixAtValue, rockMixAtCount);
    readAt(L"rock_split_base_at", rockBaseAtFrom, rockBaseAtTo, rockBaseAtValue, rockBaseAtCount);
    readAt(L"rock_noise_at", rockAtFrom, rockAtTo, rockAtValue, rockAtCount);
    if (denseFallback) {
        const float noiseIni = rockNoise; const bool splitIni = rockSplitBase;
        rockNoise = rockNoiseSet = 0.f;
        rockSplitBase = rockSplitBaseSet = false;
        if (LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-dense-fallback\",\"reason\":\"not large-address-aware\",\"ini_fine\":%d,\"ini_rock_noise\":%.2f,\"ini_rock_split_base\":%d,\"fine\":%d,\"rock_noise\":%.2f,\"rock_split_base\":%d}\n",
                fineIni, noiseIni, splitIni ? 1 : 0, fine, rockNoise, rockSplitBase ? 1 : 0);
            fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (contourSmooth > 0.f || contourAtCount || cliffNormalSmooth > 0.f || cliffSmoothAtCount) SurfCacheAlloc(fine);
    readFloat(L"shore_pivot", fieldPivot, 0.f, 255.f);
    readFloat(L"shore_gain", fieldGain, .01f, 100.f);
    readFloat(L"shore_min", fieldMin, 0.f, 10.f);
    readFloat(L"shore_min_water", fieldMinWater, 0.f, 100.f);
    fieldLandAlt = (std::max)(1, (std::min)(4, int(GetPrivateProfileIntW(L"mesh", L"shore_land_alt", 4, configuration))));
    readFloat(L"shore_land_max", fieldLandMax, 0.f, 100.f);
    fieldLandMaxSet = fieldLandMax;
    readAt(L"shore_land_max_at", landMaxFrom, landMaxTo, landMaxValue, landMaxCount);
    readFloat(L"shore_alt_max", fieldAltMax, 0.f, 255.f);
    fieldAltMaxSet = fieldAltMax;
    readAt(L"shore_alt_max_at", altMaxFrom, altMaxTo, altMaxValue, altMaxCount);
    {   // [mesh] grid_dump=F:path (diagnostic)
        wchar_t t[MAX_PATH + 16] = {};
        GetPrivateProfileStringW(L"mesh", L"grid_dump", L"", t, MAX_PATH + 16, configuration);
        wchar_t* e = nullptr; const long at = wcstol(t, &e, 10);
        if (e != t && *e == L':' && e[1]) { gridDumpAt = at; wcscpy_s(gridDumpPath, e + 1); }
    }
    fieldBlur = (std::max)(0, (std::min)(8, int(GetPrivateProfileIntW(L"mesh", L"shore_blur", 2, configuration))));
    fieldPoolMax = (std::max)(0, (std::min)(64, int(GetPrivateProfileIntW(L"mesh", L"shore_pool_max", 0, configuration))));
    field.clear(); fieldCount = -3; shoreDirty = true;
    readFloat(L"diag_max", diagMax, 0.f, 1000.f);
    readFloat(L"walk_dev", walkDev, 0.f, 100.f);
    readFloat(L"walk_slope", walkSlope, 0.f, 90.f);
    readFloat(L"overshoot", overshoot, 0.f, 100.f);
    float split = 40.f;
    readFloat(L"split_angle", split, 0.f, 180.f);
    splitCos = std::cos(split * 3.14159265f / 180.f);
}

#include "TerrainWorker.inc"
// Replaces one marked landscape draw; false keeps the game's geometry.
// [mesh] kept_log=N (diagnostic, 5 Dec 2026): up to N lines naming each landscape draw left on the game's
// triangles (block not found, no UV fit, nothing covered) with the capture camera frame, and every frame in
// which the game's camera (0xEA1D28) changed between two landscape draws. 0 = off.
static void NoteKept(const char* reason, DWORD count, DWORD indexCount, int candidates, int votes) {
    static volatile LONG lines = 0;
    if (!keptLog || !LogFile || InterlockedIncrement(&lines) > keptLog) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-mesh-kept\",\"frame\":%ld,\"camera\":%ld,\"why\":\"%s\",\"count\":%lu,\"indices\":%lu,\"candidates\":%d,\"votes\":%d}\n",
        Frames, bw_capture::CameraFrameNow(), reason, count, indexCount, candidates, votes);
    ReleaseSRWLockExclusive(&LogLock);
}
static void NoteCamera() {
    if (!keptLog || !LogFile) return;
    static LONG frame = -1; static float first[12] = {}; static bool reported = false;
    float now[12]; memcpy(now, reinterpret_cast<const void*>(0x00ea1d28), sizeof(now));
    if (frame != Frames) { frame = Frames; memcpy(first, now, sizeof(now)); reported = false; return; }
    if (reported || !memcmp(first, now, sizeof(now))) return;
    reported = true;
    static volatile LONG lines = 0;
    if (InterlockedIncrement(&lines) > keptLog) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-camera-changed\",\"frame\":%ld,\"camera\":%ld,\"t_first\":[%.2f,%.2f,%.2f],\"t_now\":[%.2f,%.2f,%.2f]}\n",
        Frames, bw_capture::CameraFrameNow(), first[9], first[10], first[11], now[9], now[10], now[11]);
    ReleaseSRWLockExclusive(&LogLock);
}
// [mesh] grid_dump=F:path (diagnostic, 8 Dec 2026): at capture camera frame F write the land's grid to path:
// int Side, then per node (gz * Side + gx) the altitude byte, the shore field (float), the drawn node height H
// (float) and the game's vertex specular alpha seen on a landscape draw so far (byte, 0 = never seen: stored +1).
static bool gridDumped = false;
static std::vector<unsigned char> gridSpec;
static void GridDumpNote(int bx, int bz, const DWORD (*colour)[2], const unsigned char* seen) {
    using terrain_heights::Side;
    if (!gridDumpAt || gridDumped) return;
    if (gridSpec.empty()) gridSpec.assign(size_t(Side) * Side, 0);
    for (int r = 0; r <= 16; ++r) for (int c = 0; c <= 16; ++c) {
        if (!seen[r * 17 + c]) continue;
        const int gx = bx + r, gz = bz + c;
        if (gx < 0 || gz < 0 || gx >= Side || gz >= Side) continue;
        gridSpec[size_t(gz) * Side + gx] = (unsigned char)(std::min)(DWORD(255), (colour[r * 17 + c][1] >> 24) + DWORD(1));
    }
    if (bw_capture::CameraFrameNow() < gridDumpAt) return;
    gridDumped = true;
    EnsureField();
    FILE* f = _wfsopen(gridDumpPath, L"wb", _SH_DENYNO);
    if (!f) return;
    const int side = Side; fwrite(&side, 4, 1, f);
    fwrite(altitude, 1, size_t(Side) * Side, f);
    std::vector<float> h(size_t(Side) * Side);
    fwrite(field.data(), 4, field.size(), f);
    for (int z = 0; z < Side; ++z) for (int x = 0; x < Side; ++x) h[size_t(z) * Side + x] = H(x, z);
    fwrite(h.data(), 4, h.size(), f);
    fwrite(gridSpec.data(), 1, gridSpec.size(), f);
    fclose(f);
    if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"terrain-grid-dump\",\"frame\":%ld,\"camera\":%ld,\"side\":%d}\n", Frames, bw_capture::CameraFrameNow(), side); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
}
struct CachedCamera {
    LONG frame = -1;
    float raw[12] = {};
    float cotX = 0.f, cotY = 0.f, halfW = 0.f, halfH = 0.f, nearPlane = 0.f;
    CpuCamera cpu;
    D3DMATRIX view = {};
    D3DMATRIX proj = {};
    float invHalfW = 0.f, invHalfH = 0.f, invCotX = 0.f, invCotY = 0.f;
};
static const CachedCamera& GetCachedCamera() {
    static CachedCamera c;
    const float* m = reinterpret_cast<const float*>(0x00ea1d28);
    const float cotX = *reinterpret_cast<const float*>(0x00e83a00);
    const float cotY = *reinterpret_cast<const float*>(0x00e83a04);
    const float halfW = *reinterpret_cast<const float*>(0x00e839f0);
    const float halfH = *reinterpret_cast<const float*>(0x00e839f4);
    const float nearPlane = *reinterpret_cast<const float*>(0x00e839e0);
    if (c.frame == Frames && c.cpu.valid &&
        c.cotX == cotX && c.cotY == cotY && c.halfW == halfW && c.halfH == halfH && c.nearPlane == nearPlane &&
        memcmp(c.raw, m, sizeof(c.raw)) == 0)
        return c;
    c.frame = Frames;
    memcpy(c.raw, m, sizeof(c.raw));
    c.cotX = cotX; c.cotY = cotY; c.halfW = halfW; c.halfH = halfH; c.nearPlane = nearPlane;
    c.cpu = CpuCamera::Read();
    if (c.cpu.valid) {
        c.view = c.cpu.View();
        c.proj = c.cpu.Projection();
        c.invHalfW = 1.f / c.cpu.halfW;
        c.invHalfH = 1.f / c.cpu.halfH;
        c.invCotX = 1.f / c.cpu.cotX;
        c.invCotY = 1.f / c.cpu.cotY;
    }
    return c;
}
static const unsigned char* ResolveBlock(int bx, int bz, float& x0, float& z0) {
    if (bx < 0 || bz < 0 || bx >= Cells || bz >= Cells) return nullptr;
    __try {
        const unsigned char slot = *reinterpret_cast<const unsigned char*>(uintptr_t(0x00e9c964 + (bz >> 4) + (bx >> 4) * 32));
        if (!slot) return nullptr;
        const DWORD pointer = *reinterpret_cast<const DWORD*>(uintptr_t(0x00e9c564 + 4 * slot));
        if (!pointer) return nullptr;
        const unsigned char* block = reinterpret_cast<const unsigned char*>(uintptr_t(pointer));
        x0 = *reinterpret_cast<const float*>(block + 0x90c);
        z0 = *reinterpret_cast<const float*>(block + 0x910);
        return block;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}
// [mesh] memory_log_every=N (19 Dec 2026, diagnostic, default 0 = off): every N bridge frames, log
// what the block cache holds (bytes by array, live variants, static buffers).
static void AgeVariants() {
    static LONG last = 0;
    if (variantVbAge <= 0 || Frames - last < 64) return;
    last = Frames;
    for (Entry& e : cache) for (Variant& w : e.variants)
        if (w.lastUse < Frames - variantVbAge && (w.vb.buf || !w.cachedDrawn.empty())) {
            if (variantLean || !w.vertices.empty()) {   // without lean the CPU copy remains and remakes the buffer
                w.vb.Release();
                std::vector<WORD>().swap(w.cachedDrawn); w.cachedMaskValid = false;
            }
        }
}
static void LogMemory() {
    static LONG last = -1;
    if (memoryLogEvery <= 0 || !LogFile || Frames == last || Frames % memoryLogEvery) return;
    last = Frames;
    long long idle[3] = {}; long long blocks = 0, variants = 0, vbs = 0, entryVerts = 0, entryIdx = 0, aux = 0, varVerts = 0, varDrawn = 0, vbBytes = 0, varFixed = 0, entryFixed = 0;
    for (const Entry& e : cache) {
        if (!e.block) continue;
        ++blocks; entryFixed += sizeof(Entry);
        entryVerts += (long long)e.vertices.capacity() * sizeof(Vertex);
        entryIdx += (long long)e.indices.capacity() * sizeof(WORD);
        aux += (long long)e.alpha.capacity() + (long long)(e.colourNode.capacity() + e.colourWeight.capacity()) * 2 +
            (long long)e.shape.capacity() * 4 + (long long)e.rockField.capacity() + (long long)e.rockGame.capacity();
        for (const Variant& w : e.variants) {
            if (w.vb.buf) { idle[0] += w.lastUse < Frames - 300; idle[1] += w.lastUse < Frames - 1000; idle[2] += w.lastUse < Frames - 3000; }
            ++variants; varFixed += sizeof(Variant);
            varVerts += (long long)w.vertices.capacity() * sizeof(Vertex);
            varDrawn += (long long)w.cachedDrawn.capacity() * sizeof(WORD);
            if (w.vb.buf) { ++vbs; vbBytes += (long long)w.vb.capacity * sizeof(Vertex); }
        }
    }
    const long long mb = 1 << 20;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-mesh-memory\",\"frame\":%ld,\"blocks\":%lld,\"variants\":%lld,\"vbs\":%lld,"
        "\"entry_vertices_mb\":%.1f,\"entry_indices_mb\":%.1f,\"entry_aux_mb\":%.1f,\"entry_fixed_mb\":%.1f,"
        "\"variant_vertices_mb\":%.1f,\"variant_drawn_mb\":%.1f,\"variant_fixed_mb\":%.1f,\"vb_mb\":%.1f,\"vb_idle_300_1000_3000\":[%lld,%lld,%lld]}\n",
        Frames, blocks, variants, vbs, double(entryVerts) / mb, double(entryIdx) / mb, double(aux) / mb, double(entryFixed) / mb,
        double(varVerts) / mb, double(varDrawn) / mb, double(varFixed) / mb, double(vbBytes) / mb, idle[0], idle[1], idle[2]);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
static bool VbReady(IDirect3DDevice7* d, const Variant& w, DWORD vCount) {
    return staticBuffers && vbFailures <= 4 && w.vb.buf && w.vb.ownerDevice == d && w.vb.capacity >= vCount && !w.vb.dirty;
}
// [mesh] variant_lean: the variant's vertex array again, as it was when its colours were last applied.
static void EnsureVertices(const Entry& e, Variant& w) {
    if (!w.vertices.empty() || e.vertices.empty()) return;
    AllocPoint();
    w.vertices.swap(spareVertices);
    w.vertices.assign(e.vertices.begin(), e.vertices.end());
    ApplyMap(e, w);
    DWORD node[289][2]; unsigned char known[289];
    memcpy(node, w.node, sizeof(node)); memcpy(known, w.known, sizeof(known));
    memcpy(w.node, w.applied, sizeof(node)); memcpy(w.known, w.appliedKnown, sizeof(known));
    const bool dirty = w.vb.dirty;
    if (w.coloured) ApplyColours(e, w);
    w.vb.dirty = dirty;   // same data as the buffer holds
    memcpy(w.node, node, sizeof(node)); memcpy(w.known, known, sizeof(known));
}
static bool DrawVariantVb(IDirect3DDevice7* d, Variant& w, DWORD vCount, const WORD* idxPtr, DWORD idxCount, HRESULT& hr) {
    if (!staticBuffers || vbFailures > 4 || vCount == 0 || (w.vertices.size() != vCount && (w.vb.dirty || !w.vb.buf))) return false;
    if (!w.vb.buf || w.vb.ownerDevice != d || w.vb.capacity < vCount) {
        w.vb.Release();
        IDirect3D7* d3d = nullptr;
        if (FAILED(d->GetDirect3D(&d3d)) || !d3d) { InterlockedIncrement(&vbFailures); return false; }
        D3DVERTEXBUFFERDESC desc = {};
        desc.dwSize = sizeof(desc);
        desc.dwCaps = D3DVBCAPS_WRITEONLY;
        desc.dwFVF = Fvf;
        desc.dwNumVertices = vCount;
        IDirect3DVertexBuffer7* b = nullptr;
        const HRESULT cr = d3d->CreateVertexBuffer(&desc, &b, 0);
        d3d->Release();
        if (FAILED(cr) || !b) { if (b) SafeReleaseVb(b); InterlockedIncrement(&vbFailures); return false; }
        w.vb.buf = b;
        w.vb.ownerDevice = d;
        w.vb.capacity = vCount;
        w.vb.dirty = true;
    }
    if (w.vb.dirty) {
        void* dst = nullptr;
        DWORD sz = 0;
        if (FAILED(w.vb.buf->Lock(DDLOCK_WAIT | DDLOCK_WRITEONLY, &dst, &sz)) || !dst) {
            w.vb.Release();
            InterlockedIncrement(&vbFailures);
            return false;
        }
        memcpy(dst, w.vertices.data(), size_t(vCount) * sizeof(Vertex));
        w.vb.buf->Unlock();
        w.vb.dirty = false;
    }
    hr = reinterpret_cast<IndexedVbFn>(OriginalTable[32])(d, D3DPT_TRIANGLELIST, w.vb.buf, 0, vCount, const_cast<WORD*>(idxPtr), idxCount, 0);
    if (FAILED(hr)) {
        w.vb.Release();
        InterlockedIncrement(&vbFailures);
        return false;
    }
    return true;
}
// Throws only before it has changed any device state, and only if memory is refused (Draw, below).
static bool DrawBlock(IDirect3DDevice7* d, unsigned submission, DWORD fvf, const void* data, DWORD count, const WORD* indices, DWORD indexCount) {
    if (!reflection_pass::Active()) NoteCamera();
    if (settleRebuild > 0 && !settled) {
        if (settleFirst < 0) settleFirst = Frames;
        else if (Frames >= settleFirst + settleRebuild) { settled = true; ++settingsVersion; }
    }
    if (!enabled) return false;
    AgeVariants();
    LogMemory();
    if (cliffAtCount) {   // [mesh] cliff_split_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = cliffSplitSet;
        for (int k = 0; k < cliffAtCount; ++k) if (c >= cliffAtFrom[k] && c <= cliffAtTo[k]) now = cliffAtValue[k];
        if (now != cliffSplit) { AcquireSRWLockExclusive(&fieldLock); cliffSplit = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (steepAtCount) {   // [mesh] diag_steep_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        bool now = diagSteepSet;
        for (int k = 0; k < steepAtCount; ++k) if (c >= steepAtFrom[k] && c <= steepAtTo[k]) now = steepAtValue[k] != 0.f;
        if (now != diagSteep) { AcquireSRWLockExclusive(&fieldLock); diagSteep = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (landMaxCount) {   // [mesh] shore_land_max_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = fieldLandMaxSet;
        for (int k = 0; k < landMaxCount; ++k) if (c >= landMaxFrom[k] && c <= landMaxTo[k]) now = landMaxValue[k];
        if (now != fieldLandMax) {
            AcquireSRWLockExclusive(&fieldLock); fieldLandMax = now; fieldCount = -3; shoreDirty = true; ++fieldVersion; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock);
            if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"terrain-shore-land-max\",\"frame\":%ld,\"camera\":%ld,\"shore_land_max\":%.2f}\n", Frames, c, fieldLandMax); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
        }
    }
    if (altMaxCount) {   // [mesh] shore_alt_max_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = fieldAltMaxSet;
        for (int k = 0; k < altMaxCount; ++k) if (c >= altMaxFrom[k] && c <= altMaxTo[k]) now = (std::max)(0.f, (std::min)(255.f, altMaxValue[k]));
        if (now != fieldAltMax) {
            AcquireSRWLockExclusive(&fieldLock); fieldAltMax = now; fieldCount = -3; shoreDirty = true; ++fieldVersion; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock);
            if (LogFile) { AcquireSRWLockExclusive(&LogLock); fprintf(LogFile, "{\"event\":\"terrain-shore-alt-max\",\"frame\":%ld,\"camera\":%ld,\"shore_alt_max\":%.2f}\n", Frames, c, fieldAltMax); fflush(LogFile); ReleaseSRWLockExclusive(&LogLock); }
        }
    }
    if (continuousAtCount) {   // [mesh] shore_continuous_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = shoreContinuousSet;
        for (int k = 0; k < continuousAtCount; ++k) if (c >= continuousAtFrom[k] && c <= continuousAtTo[k]) now = (std::max)(0.f, continuousAtValue[k]);
        if (now != shoreContinuous) { AcquireSRWLockExclusive(&fieldLock); shoreContinuous = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (contourAtCount) {   // [mesh] contour_smooth_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = contourSmoothSet;
        for (int k = 0; k < contourAtCount; ++k) if (c >= contourAtFrom[k] && c <= contourAtTo[k]) now = (std::max)(0.f, (std::min)(4.f, contourAtValue[k]));
        if (now != contourSmooth) { AcquireSRWLockExclusive(&fieldLock); contourSmooth = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (cliffSmoothAtCount) {   // [mesh] cliff_normal_smooth_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = cliffNormalSmoothSet;
        for (int k = 0; k < cliffSmoothAtCount; ++k) if (c >= cliffSmoothAtFrom[k] && c <= cliffSmoothAtTo[k]) now = (std::max)(0.f, (std::min)(1.f, cliffSmoothAtValue[k]));
        if (now != cliffNormalSmooth) { AcquireSRWLockExclusive(&fieldLock); cliffNormalSmooth = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (rockAtCount) {   // [mesh] rock_noise_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = rockNoiseSet;
        for (int k = 0; k < rockAtCount; ++k) if (c >= rockAtFrom[k] && c <= rockAtTo[k]) now = (std::max)(0.f, (std::min)(10.f, rockAtValue[k]));
        if (now != rockNoise) { AcquireSRWLockExclusive(&fieldLock); rockNoise = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (rockMixAtCount) {   // [mesh] rock_normal_mix_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float now = rockNormalMixSet;
        for (int k = 0; k < rockMixAtCount; ++k) if (c >= rockMixAtFrom[k] && c <= rockMixAtTo[k]) now = (std::max)(0.f, (std::min)(1.f, rockMixAtValue[k]));
        if (now != rockNormalMix) { AcquireSRWLockExclusive(&fieldLock); rockNormalMix = now; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock); }
    }
    if (rockSizeAtCount || rockSideAtCount || rockBaseAtCount) {   // [mesh] rock_noise_size_at, rock_side_at, rock_split_base_at (diagnostic)
        const LONG c = bw_capture::CameraFrameNow();
        float size = rockNoiseSizeSet, side = rockSideSet; bool base = rockSplitBaseSet;
        for (int k = 0; k < rockSizeAtCount; ++k) if (c >= rockSizeAtFrom[k] && c <= rockSizeAtTo[k]) size = (std::max)(.5f, (std::min)(100.f, rockSizeAtValue[k]));
        for (int k = 0; k < rockSideAtCount; ++k) if (c >= rockSideAtFrom[k] && c <= rockSideAtTo[k]) side = (std::max)(0.f, (std::min)(4.f, rockSideAtValue[k]));
        for (int k = 0; k < rockBaseAtCount; ++k) if (c >= rockBaseAtFrom[k] && c <= rockBaseAtTo[k]) base = rockBaseAtValue[k] != 0.f;
        if (size != rockNoiseSize || side != rockSide || base != rockSplitBase) {
            AcquireSRWLockExclusive(&fieldLock); rockNoiseSize = size; rockSide = side; rockSplitBase = base; ++settingsVersion; ReleaseSRWLockExclusive(&fieldLock);
        }
    }
    {   // [mesh] rock_noise: log each value in use, with the mesh build time so far
        static float logged = -1.f, loggedSize = -1.f, loggedSide = -1.f; static int loggedBase = -1;
        if (LogFile && (rockNoise > 0.f || rockAtCount || rockNoiseSet > 0.f || rockSide > 0.f || rockSideAtCount) &&
            (rockNoise != logged || rockNoiseSize != loggedSize || rockSide != loggedSide || int(rockSplitBase) != loggedBase)) {
            logged = rockNoise; loggedSize = rockNoiseSize; loggedSide = rockSide; loggedBase = int(rockSplitBase);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-rock-noise\",\"frame\":%ld,\"camera\":%ld,\"rock_noise\":%.2f,\"rock_noise_size\":%.2f,\"rock_side\":%.2f,\"rock_split_base\":%d,\"builds\":%ld,\"build_ms_mean\":%.2f}\n",
                Frames, bw_capture::CameraFrameNow(), rockNoise, rockNoiseSize, rockSide, int(rockSplitBase), builds, BuildMsMean());
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    {   // [mesh] contour_smooth / cliff_normal_smooth: log each value in use (and the points moved so far)
        static float logged = -1.f, loggedNorm = -1.f; static LONG loggedFrame = 0;
        if (LogFile && (contourSmooth != logged || cliffNormalSmooth != loggedNorm || ((contourSmooth > 0.f || cliffNormalSmooth > 0.f) && Frames - loggedFrame >= 600))) {
            logged = contourSmooth; loggedNorm = cliffNormalSmooth; loggedFrame = Frames;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-contour\",\"frame\":%ld,\"camera\":%ld,\"contour_smooth\":%.2f,\"contour_slope\":%.1f,\"contour_shift\":%.2f,\"contour_spire_guard\":%d,\"cliff_normal_smooth\":%.2f,\"points\":%ld,\"builds\":%ld,\"build_ms_mean\":%.2f}\n",
                Frames, bw_capture::CameraFrameNow(), contourSmooth, contourSlope, contourShift, contourSpireGuard ? 1 : 0, cliffNormalSmooth, contourPoints, builds, BuildMsMean());
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    LogFrame();
    if ((submission != 1 && submission != 2) || reflection_pass::Active() || fvf != 0x1c4u || !data || !indices || !count || !indexCount) {
        why = "shape"; InterlockedIncrement(&refusedShape); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false;
    }
    const CachedCamera& cam = GetCachedCamera();
    const CpuCamera& cpu = cam.cpu;
    if (!cpu.valid) { why = "camera"; NoteKept(why, count, indexCount, 0, 0); InterlockedIncrement(&refusedBlock); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false; }
    // Remember only the main outdoor camera. The object list is still one
    // frame behind during terrain submission, so sample it at EndScene.
    if (forest_trees::distantRange > 0.f && !BWTourGameColour && !interior::Inside())
        forest_trees::NoteOutdoorCamera(d, cpu);
    if (workerOn) worker::BeginFrame(cpu);
    // Which block: the game's vertex buffer holds the block's 17x17 grid in
    // order (vertex r*17+c is node (r,c), 0x874AA0; clipped vertices follow),
    // so each drawn grid vertex names the block origin. Majority of those
    // votes, then the game's block map (a block pointer found on the stack
    // was sometimes a neighbour's).
    const auto* source = static_cast<const unsigned char*>(data);
    static thread_local std::vector<float> worldScratch, worldYScratch;
    static thread_local std::vector<unsigned char> unprojScratch, seenScratch, onNodeScratch;
    static thread_local std::vector<WORD> uniqueVerts;
    if (worldScratch.size() < size_t(count) * 2) { AllocPoint(); worldScratch.resize(size_t(count) * 2); }
    if (unprojScratch.size() < size_t(count)) unprojScratch.resize(size_t(count));
    memset(unprojScratch.data(), 0, size_t(count));
    if (compare) {
        if (worldYScratch.size() < size_t(count)) worldYScratch.resize(size_t(count));
    }
    float* world = worldScratch.data();
    float* worldY = compare ? worldYScratch.data() : nullptr;
    unsigned char* unproj = unprojScratch.data();
    int votes[8][3] = {}; int candidates = 0;
    const float invHalfW = cam.invHalfW, invHalfH = cam.invHalfH, invCotX = cam.invCotX, invCotY = cam.invCotY;
    const float nearPlane = cpu.nearPlane;
    const float tx = cpu.t[0], ty = cpu.t[1], tz = cpu.t[2];
    const float* inv = cpu.inv;
    for (DWORD k = 0; k < indexCount; ++k) {
        const WORD i = indices[k];
        if (i >= count || unproj[i]) continue;
        unproj[i] = 1;
        const TLVertex& p = *reinterpret_cast<const TLVertex*>(source + size_t(i) * 32);
        const float wDepth = p.rhw > 0.f ? nearPlane / p.rhw : 0.f;
        if (!(wDepth > 0.f) || !std::isfinite(wDepth)) continue;
        const float vx = (p.x * invHalfW - 1.f) * wDepth * invCotX - tx;
        const float vy = (1.f - p.y * invHalfH) * wDepth * invCotY - ty;
        const float vz = wDepth - tz;
        const float wx = vx * inv[0] + vy * inv[3] + vz * inv[6];
        const float wy = vx * inv[1] + vy * inv[4] + vz * inv[7];
        const float wz = vx * inv[2] + vy * inv[5] + vz * inv[8];
        if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
        unproj[i] = 2;
        world[size_t(i) * 2] = wx; world[size_t(i) * 2 + 1] = wz;
        if (worldY) worldY[i] = wy;
        if (i >= 289) continue;
        const float ox = wx - 10.f * float(i / 17), oz = wz - 10.f * float(i % 17);
        const int gx = int(std::lround(ox / 160.f)) * 16, gz = int(std::lround(oz / 160.f)) * 16;
        if (std::abs(ox - gx * 10.f) > .05f || std::abs(oz - gz * 10.f) > .05f) continue;
        int n = 0;
        while (n < candidates && (votes[n][0] != gx || votes[n][1] != gz)) ++n;
        if (n == candidates) { if (candidates == 8) continue; votes[n][0] = gx; votes[n][1] = gz; votes[n][2] = 0; ++candidates; }
        ++votes[n][2];
    }
    int best = -1;
    for (int n = 0; n < candidates; ++n) if (best < 0 || votes[n][2] > votes[best][2]) best = n;
    const unsigned char* block = nullptr;
    int bx = 0, bz = 0;
    float x0 = 0, z0 = 0;
    // Small draws (a few triangles) may carry only one or two grid vertices;
    // one consistent candidate is enough, the block map confirms it.
    if (best >= 0 && (votes[best][2] >= 3 || candidates == 1)) {
        bx = votes[best][0]; bz = votes[best][1];
        block = ResolveBlock(bx, bz, x0, z0);
    }
    if (!block ||
        std::abs(x0 - bx * terrain_heights::Cell) > .05f || std::abs(z0 - bz * terrain_heights::Cell) > .05f) {
        static volatile LONG logged = 0;
        if (LogFile && InterlockedIncrement(&logged) <= 6) {
            // What the draw is: its votes, size and where its first vertices lie.
            float wx = NAN, wz = NAN;
            for (DWORD k = 0; k < indexCount; ++k) if (indices[k] < count && unproj[indices[k]] == 2) {
                wx = world[size_t(indices[k]) * 2]; wz = world[size_t(indices[k]) * 2 + 1]; break; }
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-no-block\",\"frame\":%ld,\"pass\":%u,\"count\":%lu,\"indices\":%lu,\"candidates\":%d,\"best\":[%d,%d,%d],\"block\":%d,\"first\":[%.1f,%.1f]}\n",
                Frames, submission, count, indexCount, candidates, best >= 0 ? votes[best][0] : -1, best >= 0 ? votes[best][1] : -1,
                best >= 0 ? votes[best][2] : 0, block ? 1 : 0, wx, wz);
            ReleaseSRWLockExclusive(&LogLock);
        }
        why = "block"; NoteKept(why, count, indexCount, candidates, best >= 0 ? votes[best][2] : 0); InterlockedIncrement(&refusedBlock); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false;
    }
    terrain_heights::Init();
    if (terrain_heights::fromGame) terrain_heights::FillFromGame();
    // inland_only: the sea floor is built where it was before the mesh, by the
    // pre-mesh path (Prepare) after it has recorded its first draw's heights;
    // building it here first changed which ground near the camera counted as sea.
    // shore_fill=0 or 2 leaves (almost) nothing on the pre-mesh path, so the mesh builds it then (20 Nov 2026).
    // shore_continuous draws every near-shore cell by the mesh, so shore_fill has nothing left either: in the main
    // menu no draw reached the pre-mesh path, the sea floor and the sea's depth grid were never built, and the sea
    // plane showed as a mosaic of square blocks (10 Dec 2026). The mesh builds it then too.
    if (!inlandOnly || !shoreFill || shoreFillNearOnly || shoreContinuous > 0.f) {
        static LONG retryAt = 0;
        if (Frames >= retryAt) {
            try { terrain_heights::BuildSeabed(); }
            catch (...) { retryAt = Frames + RefusedRetry; NoteRefused("sea-floor", -1, -1); }   // not marked as built: the old one serves
        }
    }
    FillFlags();
    BuildShore();
    if (!statsDone && statsFrame > 0 && Frames >= statsFrame) LogStats();
    // The game's own vertices: an affine UV map over world x/z, and node colours.
    if (seenScratch.size() < size_t(count)) seenScratch.resize(size_t(count));
    if (onNodeScratch.size() < size_t(count)) onNodeScratch.resize(size_t(count));
    unsigned char* seen = seenScratch.data();
    unsigned char* onNode = onNodeScratch.data();
    memset(seen, 0, size_t(count));
    memset(onNode, 0, size_t(count));
    uniqueVerts.clear();
    // Normal equations of the fit: [0] grid nodes only (exact game vertices),
    // [1] non-node vertices (merged with [0] only if [0] fails).
    struct NormalEq {
        double sxx = 0., sxz = 0., szz = 0., sx = 0., sz = 0.;
        double ru0 = 0., ru1 = 0., ru2 = 0.;
        double rv0 = 0., rv1 = 0., rv2 = 0.;
    } eq[2];
    int used[2] = {};
    DWORD nodeColour[289][2]; unsigned char nodeSeen[289] = {};
    const float bxWorld = bx * terrain_heights::Cell, bzWorld = bz * terrain_heights::Cell;
    const float invCell = 1.f / terrain_heights::Cell;
    for (DWORD k = 0; k < indexCount; ++k) {
        const WORD i = indices[k];
        if (i >= count || seen[i]) continue;
        if (unproj[i] != 2) continue;
        seen[i] = 1;
        uniqueVerts.push_back(i);
        const TLVertex& p = *reinterpret_cast<const TLVertex*>(source + size_t(i) * 32);
        const float lx = world[size_t(i) * 2] - bxWorld, lz = world[size_t(i) * 2 + 1] - bzWorld;
        world[size_t(i) * 2] = lx; world[size_t(i) * 2 + 1] = lz;
        const float gx = lx * invCell, gz = lz * invCell;
        const int r = int(std::lround(gx)), c = int(std::lround(gz));
        const bool node = r >= 0 && c >= 0 && r <= 16 && c <= 16 && std::abs(gx - r) < .005f && std::abs(gz - c) < .005f;
        if (node) { nodeColour[r * 17 + c][0] = p.diffuse; nodeColour[r * 17 + c][1] = p.specular; nodeSeen[r * 17 + c] = 1; onNode[i] = 1; }
        NormalEq& dst = eq[node ? 0 : 1];
        const double dlx = lx, dlz = lz, du = p.u, dv = p.v;
        dst.sxx += dlx * dlx; dst.sxz += dlx * dlz; dst.szz += dlz * dlz;
        dst.sx += dlx; dst.sz += dlz;
        dst.ru0 += dlx * du; dst.ru1 += dlz * du; dst.ru2 += du;
        dst.rv0 += dlx * dv; dst.rv1 += dlz * dv; dst.rv2 += dv;
        ++used[node ? 0 : 1];
    }
    used[1] += used[0];
    float map[6] = {}; bool fitted = false;
    float worstNodes = -1, worstAll = -1;
    for (int set = 0; set < 2 && !fitted; ++set) {
        if (set == 1) {
            eq[1].sxx += eq[0].sxx; eq[1].sxz += eq[0].sxz; eq[1].szz += eq[0].szz;
            eq[1].sx += eq[0].sx; eq[1].sz += eq[0].sz;
            eq[1].ru0 += eq[0].ru0; eq[1].ru1 += eq[0].ru1; eq[1].ru2 += eq[0].ru2;
            eq[1].rv0 += eq[0].rv0; eq[1].rv1 += eq[0].rv1; eq[1].rv2 += eq[0].rv2;
        }
        const NormalEq& e2 = eq[set];
        const double q[3][3] = {
            {e2.sxx, e2.sxz, e2.sx},
            {e2.sxz, e2.szz, e2.sz},
            {e2.sx,  e2.sz,  double(used[set])}
        };
        const double ru[3] = {e2.ru0, e2.ru1, e2.ru2};
        const double rv[3] = {e2.rv0, e2.rv1, e2.rv2};
        const double det = q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) + q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
        if (used[set] < 3 || !(std::abs(det) > 1e-3)) continue;
        auto solve = [&](const double rhs[3], float out[3]) {
            for (int col = 0; col < 3; ++col) {
                double t[3][3];
                for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) t[y][x] = x == col ? rhs[y] : q[y][x];
                out[col] = float((t[0][0] * (t[1][1] * t[2][2] - t[1][2] * t[2][1]) - t[0][1] * (t[1][0] * t[2][2] - t[1][2] * t[2][0]) + t[0][2] * (t[1][0] * t[2][1] - t[1][1] * t[2][0])) / det);
            }
        };
        solve(ru, map); solve(rv, map + 3);
        float worst = 0;
        for (WORD i : uniqueVerts) if (set == 1 || onNode[i]) {
            const TLVertex& p = *reinterpret_cast<const TLVertex*>(source + size_t(i) * 32);
            const float lx = world[size_t(i) * 2], lz = world[size_t(i) * 2 + 1];
            worst = (std::max)(worst, (std::max)(std::abs(map[0] * lx + map[1] * lz + map[2] - p.u), std::abs(map[3] * lx + map[4] * lz + map[5] - p.v)));
        }
        (set ? worstAll : worstNodes) = worst;
        fitted = worst < (set ? .004f : .001f);
    }
    {
        static volatile LONG logged[3] = {};
        const int kind = fitted ? (submission == 1 ? 0 : 1) : 2;
        if (LogFile && InterlockedIncrement(&logged[kind]) <= 4) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-uv\",\"frame\":%ld,\"pass\":%u,\"block\":[%d,%d],\"nodes\":%d,\"all\":%d,\"fitted\":%d,\"map\":[%.6g,%.6g,%.6g,%.6g,%.6g,%.6g],\"worst_nodes\":%.5f,\"worst_all\":%.5f}\n",
                Frames, submission, bx, bz, used[0], used[1], fitted ? 1 : 0, map[0], map[1], map[2], map[3], map[4], map[5], worstNodes, worstAll);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    GridDumpNote(bx, bz, nodeColour, nodeSeen);
    // The block's mesh (least recently used blocks are dropped).
    Entry* e = nullptr;
    Refresh(block, bx, bz);
    BuildShore();
    const LONG version = Version();
    const LONG curNeighEpoch = neighEpoch;
    for (Entry& c : cache) if (c.block == block && c.bx == bx && c.bz == bz) { e = &c; break; }
    DWORD hash = 0;
    if (e && !e->fillOnly && e->version == version && e->hashVersion == version && e->hashEpoch == curNeighEpoch) {
        hash = e->hash;
    } else {
        hash = Neighbourhood(bx, bz);
    }
    if (workerOn) worker::Drawn(bx, bz);
    // Never use the normal stale-draw grace period for a speculative mesh.
    if (e && e->fillOnly) {
        if (e->version != version || e->hash != hash || e->fillEpoch != surfEpoch) {
            *e = Entry();
            e->block = block; e->bx = bx; e->bz = bz;
            e->version = version; e->hash = ~hash;   // force the synchronous branch below
        } else {
            e->fillOnly = false;
            ++worker::fillHits;
        }
    }
    // With background fill enabled, never submit the old geometry after a
    // neighbourhood change. Build the affected block in the existing synchronous
    // branch. Keep the normal worker path for settings-only invalidations.
    const bool changedGeometry = workerFill && e && e->hash != hash;
    if (workerOn && e && !changedGeometry && (e->version != version || e->hash != hash) && !e->indices.empty()) {
        // Heights changed under a built mesh: the old one is drawn until the worker's is swapped in.
        worker::Queue(block, bx, bz, version, hash);
        InterlockedIncrement(&worker::staleDraws);
    } else {
    if (!e) {
        if (int(cache.size()) < cacheBlocks) { cache.emplace_back(); e = &cache.back(); }
        else {
            e = &cache[0];
            for (Entry& c : cache) if (c.lastUse < e->lastUse) e = &c;
            *e = Entry();
        }
        e->block = block; e->bx = bx; e->bz = bz; e->version = 0;
    }
    if ((e->version != version || e->hash != hash) && BuildNow(*e)) {
        if (workerOn) InterlockedIncrement(&worker::syncBuilds);
        e->hash = hash;
        if (LogFile && builds <= 400) {
            IDirectDrawSurface7* texture = nullptr;
            DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
            if (SUCCEEDED(d->GetTexture(0, &texture)) && texture) { texture->GetSurfaceDesc(&desc); texture->Release(); }
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-block\",\"frame\":%ld,\"block\":[%d,%d],\"pass\":%u,\"fine\":%d,\"vertices\":%zu,\"triangles\":%zu,\"game_vertices\":%lu,\"game_triangles\":%lu,"
                "\"nodes\":%d,\"all\":%d,\"votes\":%d,\"fitted\":%d,\"worst_nodes\":%.5f,\"worst_all\":%.5f,\"map\":[%.6g,%.6g,%.6g,%.6g,%.6g,%.6g],\"tex\":[%lu,%lu]}\n",
                Frames, bx, bz, submission, fine, e->vertices.size(), e->indices.size() / 3, count, indexCount / 3,
                used[0], used[1], votes[best][2], fitted ? 1 : 0, worstNodes, worstAll, map[0], map[1], map[2], map[3], map[4], map[5], desc.dwWidth, desc.dwHeight);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (!e->fillOnly && e->version == version && e->hash == hash) {
        e->hashVersion = version;
        e->hashEpoch = curNeighEpoch;
    }
    }
    e->lastUse = Frames;
    if (e->indices.empty() || e->vertices.size() > 65535) { if (e->retryAt) why = "memory"; InterlockedIncrement(&refusedShape); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false; }
    // The variant for this draw's texture mapping. Without a fit of its own a
    // draw takes the block's last variant of the same submission (pages are
    // pooled, so maps differ between blocks); else the game's geometry.
    Variant* w = nullptr;
    const void* boundTexture = nullptr;
    {
        IDirectDrawSurface7* t = nullptr;
        if (SUCCEEDED(d->GetTexture(0, &t)) && t) { boundTexture = t; t->Release(); }
    }
    if (fitted) {
        for (Variant& c : e->variants) {
            const bool same = c.pass == submission && c.texture == boundTexture &&
                std::abs(c.map[0] - map[0]) <= 5e-6f && std::abs(c.map[1] - map[1]) <= 5e-6f &&
                std::abs(c.map[3] - map[3]) <= 5e-6f && std::abs(c.map[4] - map[4]) <= 5e-6f &&
                std::abs(c.map[2] - map[2]) <= 2e-4f && std::abs(c.map[5] - map[5]) <= 2e-4f;
            if (same) { w = &c; break; }
        }
    } else {
        for (Variant& c : e->variants) if (c.pass == submission && c.texture == boundTexture && (!w || c.lastUse > w->lastUse)) w = &c;
        if (!w) { why = "fit"; NoteKept(why, count, indexCount, candidates, votes[best][2]); InterlockedIncrement(&refusedFit); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false; }
        InterlockedIncrement(&cachedFit);
    }
    if (!w) {
        if (e->variants.size() < 8) { e->variants.emplace_back(); w = &e->variants.back(); }
        else {
            w = &e->variants[0];
            for (Variant& c : e->variants) if (c.lastUse < w->lastUse) w = &c;
            *w = Variant();
        }
        frame_trace::Timer timing(frame_trace::VariantMs);
        memcpy(w->map, map, sizeof(map)); w->pass = submission; w->texture = boundTexture;
        AllocPoint();
        w->vertices = e->vertices;   // refused: made below or in EnsureVertices at a later draw
        ApplyMap(*e, *w);
        InterlockedIncrement(&variantsMade);
    }
    w->lastUse = Frames;
    const size_t blockVertices = e->vertices.size();
    const bool diffuseUnused = e->colourNode.size() == blockVertices && e->colourWeight.size() == blockVertices * 4 &&
        e->shape.size() == blockVertices && (terrain_heights::seabedDepth > 0 || FieldOn());
    bool coloursChanged = w->coloursDue;
    for (int k = 0; k < 289; ++k) if (nodeSeen[k]) {
        if (!w->known[k] || ((w->node[k][1] ^ nodeColour[k][1]) & 0xff000000u) != 0 || (!diffuseUnused && w->node[k][0] != nodeColour[k][0])) {
            w->node[k][0] = nodeColour[k][0]; w->node[k][1] = nodeColour[k][1]; w->known[k] = 1; coloursChanged = true;
        } else {
            w->node[k][0] = nodeColour[k][0];
            w->node[k][1] = nodeColour[k][1];
        }
    }
    if (coloursChanged) {
        frame_trace::Timer timing(frame_trace::ColourMs);
        w->coloursDue = true;
        try {
            if (w->vertices.empty()) { AllocPoint(); w->vertices.swap(spareVertices); w->vertices.assign(e->vertices.begin(), e->vertices.end()); ApplyMap(*e, *w); }
            ApplyColours(*e, *w);
            memcpy(w->applied, w->node, sizeof(w->applied)); memcpy(w->appliedKnown, w->known, sizeof(w->appliedKnown)); w->coloured = true;
            w->coloursDue = false;
        } catch (...) {
            if (!VbReady(d, *w, DWORD(blockVertices))) throw;
            NoteRefused("colours", bx, bz);   // the buffer still holds the mesh with its last colours
        }
    }

    if (compare) {
        // The game's drawn grid vertices against the mesh's heights at the same nodes.
        static volatile LONG examples = 0;
        static LONG nodes = 0, off = 0; static float worst = 0;
        const int M = 16 * fine + 1;
        for (DWORD i = 0; i < count && i < 289 && Frames >= statsFrame - 1 && Frames <= statsFrame; ++i) {
            if (!seen[i] || !onNode[i] || !std::isfinite(worldY[i])) continue;
            const int r = int(i / 17), c = int(i % 17), gx = bx + r, gz = bz + c;
            const float ours = Game(gx, gz);
            float mesh = NAN;   // the built vertex there (after lowering)
            const float px = float(gx) * terrain_heights::Cell, pz = float(gz) * terrain_heights::Cell;
            for (const Vertex& v : e->vertices) if (v.x == px && v.z == pz) { mesh = v.y; break; }
            const float lowered = worldY[i] - (terrain_heights::seabedDepth > 0 ? terrain_heights::SeabedAtWorld(px, pz) : 0.f);
            const float dy = std::abs(worldY[i] - ours);
            ++nodes; worst = (std::max)(worst, dy);
            if (dy > .01f || !(std::abs(lowered - mesh) < .01f)) {
                ++off;
                if (LogFile && InterlockedIncrement(&examples) <= 40) {
                    unsigned char alt = 0; SafeCopy(&alt, block + 8 * i + 4, 1);
                    AcquireSRWLockExclusive(&LogLock);
                    fprintf(LogFile, "{\"event\":\"terrain-mesh-compare\",\"frame\":%ld,\"node\":[%d,%d],\"pass\":%u,\"game_y\":%.3f,\"ours\":%.3f,\"cache\":%.3f,\"alt\":%u,\"game_lowered\":%.3f,\"mesh_y\":%.3f}\n",
                        Frames, gx, gz, submission, worldY[i], ours, terrain_heights::At(gx, gz), alt, lowered, mesh);
                    ReleaseSRWLockExclusive(&LogLock);
                }
            }
        }
        if (LogFile && Frames == statsFrame + 1) {
            static LONG once = 0;
            if (!once) { once = 1; AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"terrain-mesh-compare-total\",\"nodes\":%ld,\"off\":%ld,\"worst\":%.3f,\"M\":%d}\n", nodes, off, worst, M);
                ReleaseSRWLockExclusive(&LogLock); }
        }
        InterlockedIncrement(&kept);
        return false;
    }
    // Only the cells this draw of the game covers: a block is drawn more than
    // once a frame (its page, and overlays such as building footprints and
    // shore patches with textures of their own over a few cells), and the
    // game leaves out cells off screen or facing away. Each game triangle
    // (clipped ones too) lies in one cell: the one under its centroid.
    bool covered[256] = {}, gameCell[256] = {}, filled[256] = {};
    shoreIndices.clear();
    shoreVertexCount = 0;
    const float inv3Cell = 1.f / (3.f * terrain_heights::Cell);
    const bool splitShoreOut = inlandOnly && !shoreMesh && e->hasShore;
    for (DWORD k = 0; k + 2 < indexCount; k += 3) {
        float cx = 0, cz = 0; bool ok = true;
        for (int v = 0; v < 3; ++v) {
            const WORD i = indices[k + v];
            if (i >= count || !seen[i]) { ok = false; break; }
            cx += world[size_t(i) * 2]; cz += world[size_t(i) * 2 + 1];
        }
        const int r = ok ? (std::max)(0, (std::min)(15, int(std::floor(cx * inv3Cell)))) : 0;
        const int c = ok ? (std::max)(0, (std::min)(15, int(std::floor(cz * inv3Cell)))) : 0;
        const int cell = c * 16 + r;
        if (ok) gameCell[cell] = true;
        if (inlandOnly && (!ok || (splitShoreOut && ((e->shoreMask[cell >> 6] >> (cell & 63)) & 1ULL)))) {
            shoreIndices.insert(shoreIndices.end(), indices + k, indices + k + 3);
            continue;
        }
        if (!ok) continue;
        covered[cell] = true;
    }
    // [mesh] contour_smooth: the game leaves out cells off screen or facing away (judged on its own triangles). Once
    // the staircase on a cliff is smoothed, a face can turn toward the camera over a cell the game left out, or a lip
    // lowered by the smoothing can uncover ground behind it that the game left out: the sky showed through V-shaped
    // holes (Land 2, launches cp1-cp5; gone with every cell drawn, cp6). So within two cells of a drawn steep cell
    // every non-shore cell is drawn too (a few more triangles; decals are not drawn on cliffs).
    if (contourSmooth > 0.f) {
        if (e->hasSteep) {
            bool add[256] = {};
            for (int c = 0; c < 16; ++c) for (int r = 0; r < 16; ++r) {
                const int cell = c * 16 + r;
                if (!covered[cell] || !((e->steepMask[cell >> 6] >> (cell & 63)) & 1ULL)) continue;
                const int cLo = (std::max)(0, c - 2), cHi = (std::min)(15, c + 2);
                const int rLo = (std::max)(0, r - 2), rHi = (std::min)(15, r + 2);
                for (int cc = cLo; cc <= cHi; ++cc) for (int rr = rLo; rr <= rHi; ++rr) {
                    const int nc = cc * 16 + rr;
                    if (!covered[nc] && !((e->shoreMask[nc >> 6] >> (nc & 63)) & 1ULL)) add[nc] = true;
                }
            }
            for (int k = 0; k < 256; ++k) if (add[k]) covered[k] = true;
        }
        const LONG cf = bw_capture::CameraFrameNow();
        if (cf >= contourAllFrom && cf <= contourAllTo)
            for (int k = 0; k < 256; ++k) if (!((e->shoreMask[k >> 6] >> (k & 63)) & 1ULL)) covered[k] = true;
    }
    // [mesh] shore_continuous: the game leaves out cells it judges hidden or facing away on its own heights. With the
    // beach lowered toward the water, ground behind a beach ridge it left out came into view as a see-through window
    // (the sea and the scene behind). So every cell of the block within one cell of a shore cell is drawn.
    if (shoreContinuous > 0.f && shoreMesh && inlandOnly && e->hasShoreApron)
        for (int k = 0; k < 256; ++k)
            if (!covered[k] && ((e->nearShoreMask[k >> 6] >> (k & 63)) & 1ULL)) covered[k] = true;
    // [mesh] shore_fill=1: shore cells without a game triangle and without seabed.
    const size_t gameShoreIndices = shoreIndices.size();
    if (inlandOnly && shoreFill && fitted && e->hasShore) {
        bool anyUncoveredShore = false;
        for (int k = 0; k < 256; ++k) {
            if (!gameCell[k] && !covered[k] && ((e->shoreMask[k >> 6] >> (k & 63)) & 1ULL)) {
                anyUncoveredShore = true;
                break;
            }
        }
        if (anyUncoveredShore) {
        DWORD colour[289][2] = {}; unsigned char have[289];
        for (int k = 0; k < 289; ++k) { have[k] = nodeSeen[k]; if (have[k]) { colour[k][0] = nodeColour[k][0]; colour[k][1] = nodeColour[k][1]; } }
        for (int pass = 0; pass < 32; ++pass) {   // nodes this draw did not reach take a drawn neighbour's colours
            bool missing = false, changed = false;
            unsigned char next[289]; memcpy(next, have, sizeof(next));
            for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
                if (have[r * 17 + c]) continue;
                missing = true;
                for (int k = 0; k < 4; ++k) {
                    const int rr = r + (k == 0) - (k == 1), cc = c + (k == 2) - (k == 3);
                    if (rr < 0 || cc < 0 || rr > 16 || cc > 16 || !have[rr * 17 + cc]) continue;
                    colour[r * 17 + c][0] = colour[rr * 17 + cc][0]; colour[r * 17 + c][1] = colour[rr * 17 + cc][1];
                    next[r * 17 + c] = 1; changed = true; break;
                }
            }
            memcpy(have, next, sizeof(have));
            if (!missing || !changed) break;
        }
        // Screen vertex of grid node (r, c) of this block through the game's
        // camera (the inverse of CpuCamera::Unproject).
        auto project = [&](int r, int c, TLVertex& out) {
            const int gx = bx + r, gz = bz + c;
            const float P[3] = {float(gx) * terrain_heights::Cell, Game(gx, gz), float(gz) * terrain_heights::Cell};
            float v[3];
            for (int k = 0; k < 3; ++k) v[k] = P[0] * cpu.r[0 * 3 + k] + P[1] * cpu.r[1 * 3 + k] + P[2] * cpu.r[2 * 3 + k] + cpu.t[k];
            if (!(v[2] > cpu.nearPlane * 1.001f) || !have[r * 17 + c]) return false;
            out.rhw = cpu.nearPlane / v[2]; out.z = 1.f - out.rhw;
            out.x = cpu.halfW * (1.f + cpu.cotX * v[0] / v[2]);
            out.y = cpu.halfH * (1.f - cpu.cotY * v[1] / v[2]);
            const float lx = float(r) * terrain_heights::Cell, lz = float(c) * terrain_heights::Cell;
            out.u = map[0] * lx + map[1] * lz + map[2]; out.v = map[3] * lx + map[4] * lz + map[5];
            out.diffuse = colour[r * 17 + c][0]; out.specular = colour[r * 17 + c][1];
            if (rockFieldRadius > 0.f) out.diffuse &= rockGameOn ? 0xff0000ffu : 0xff00ffffu;   // [mesh] rock_field: no rock here
            return std::isfinite(out.x) && std::isfinite(out.y) && out.z >= 0.f && out.z < 1.f;
        };
        LONG made = 0;
        // Cells reaching behind the near plane cannot be screen vertices: they
        // are drawn in world space instead, as the pre-mesh path would convert
        // them (sea-floor lowering at the grid nodes, normals from the height
        // cache, opaque diffuse), in a draw of their own.
        static std::vector<Vertex> nearVertices; static std::vector<WORD> nearIndices;
        nearVertices.clear(); nearIndices.clear();
        auto worldNode = [&](int r, int c) {
            const int gx = bx + r, gz = bz + c;
            Vertex v = {};
            v.x = float(gx) * terrain_heights::Cell; v.z = float(gz) * terrain_heights::Cell;
            v.y = Game(gx, gz) - (terrain_heights::seabedDepth > 0 ? terrain_heights::SeabedAt(gx, gz) : 0.f);
            float n[3] = {0, 1, 0};
            terrain_heights::NormalAt(v.x, v.z, n);
            v.nx = n[0]; v.ny = n[1]; v.nz = n[2];
            v.diffuse = colour[r * 17 + c][0] | (terrain_heights::seabedDepth > 0 ? 0xff000000u : 0u); v.specular = colour[r * 17 + c][1];
            if (FieldOn()) v.diffuse = (v.diffuse & 0x00ffffffu) | (DWORD(FieldAlpha(v.x, v.z, false)) << 24);
            if (rockFieldRadius > 0.f) v.diffuse &= rockGameOn ? 0xff0000ffu : 0xff00ffffu;   // [mesh] rock_field: no rock here
            const float lx = float(r) * terrain_heights::Cell, lz = float(c) * terrain_heights::Cell;
            v.u = map[0] * lx + map[1] * lz + map[2]; v.v = map[3] * lx + map[4] * lz + map[5];
            return v;
        };
        for (int c = 0; c < 16; ++c) for (int r = 0; r < 16; ++r) {
            const int gx = bx + r, gz = bz + c;
            if (gameCell[c * 16 + r] || !ShoreCell(gx, gz) || covered[c * 16 + r]) continue;
            // A cell with a dry corner (altitude 4+) is ground above the water
            // that the seabed (always under the water) cannot stand in for.
            const int top = (std::max)((std::max)(Alt(gx, gz), Alt(gx + 1, gz)), (std::max)(Alt(gx, gz + 1), Alt(gx + 1, gz + 1)));
            if (top < 4 && seabed_mesh::CoversCell(gx, gz)) continue;
            TLVertex q[4];   // nodes (r,c) (r+1,c) (r,c+1) (r+1,c+1)
            static const WORD clear[6] = {0, 2, 3, 0, 3, 1}, set[6] = {0, 2, 1, 2, 3, 1};
            if (!project(r, c, q[0]) || !project(r + 1, c, q[1]) || !project(r, c + 1, q[2]) || !project(r + 1, c + 1, q[3])) {
                if (!have[r * 17 + c] || !have[(r + 1) * 17 + c] || !have[r * 17 + c + 1] || !have[(r + 1) * 17 + c + 1]) continue;
                InterlockedIncrement(&fillNear);
                const WORD nb = WORD(nearVertices.size());
                nearVertices.push_back(worldNode(r, c)); nearVertices.push_back(worldNode(r + 1, c));
                nearVertices.push_back(worldNode(r, c + 1)); nearVertices.push_back(worldNode(r + 1, c + 1));
                const WORD* nt = GameDiagonal(gx, gz) ? set : clear;
                for (int k = 0; k < 6; ++k) nearIndices.push_back(WORD(nb + nt[k]));
                filled[c * 16 + r] = true;
                continue;
            }
            if (shoreFillNearOnly) continue;   // [mesh] shore_fill=2: only the world-space cells at the camera
            if (shoreVertexCount == 0) {
                shoreVertices.assign(source, source + size_t(count) * 32);
                shoreVertexCount = count;
            }
            if (shoreVertexCount + 4 > 65535) break;
            const WORD base = WORD(shoreVertexCount);
            shoreVertices.insert(shoreVertices.end(), reinterpret_cast<const unsigned char*>(q), reinterpret_cast<const unsigned char*>(q) + sizeof(q));
            shoreVertexCount += 4;
            // The game's triangles (index build 0x876910): flag 0x80 clear =
            // (r,c)(r,c+1)(r+1,c+1) and (r,c)(r+1,c+1)(r+1,c); set = diagonal (r+1,c)-(r,c+1).
            const WORD* t = GameDiagonal(gx, gz) ? set : clear;
            for (int k = 0; k < 6; ++k) shoreIndices.push_back(WORD(base + t[k]));
            filled[c * 16 + r] = true; ++made;
            static volatile LONG logged = 0;
            if (LogFile && InterlockedIncrement(&logged) <= 60) {
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"terrain-mesh-fill\",\"frame\":%ld,\"cell\":[%d,%d],\"pass\":%u,\"alt\":[%d,%d,%d,%d],\"flags\":\"%04x\",\"raw\":[%.2f,%.2f,%.2f,%.2f]}\n",
                    Frames, gx, gz, submission, Alt(gx, gz), Alt(gx + 1, gz), Alt(gx, gz + 1), Alt(gx + 1, gz + 1), unsigned(Flags(gx, gz)),
                    terrain_heights::At(gx, gz), terrain_heights::At(gx + 1, gz), terrain_heights::At(gx, gz + 1), terrain_heights::At(gx + 1, gz + 1));
                ReleaseSRWLockExclusive(&LogLock);
            }
        }
        if (made) InterlockedExchangeAdd(&filledCells, made);
        if (!nearIndices.empty() && !diag_hide::On(2)) {
            D3DMATRIX world0, view, projection;
            DWORD lighting = 0, cull = 0;
            if (SUCCEEDED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &world0)) && SUCCEEDED(d->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) &&
                SUCCEEDED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection))) {
                d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting); d->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
                D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
                D3DMATRIX cpuView = cam.view, cpuProjection = cam.proj;
                d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
                reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
                d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE); d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
                reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, nearVertices.data(), DWORD(nearVertices.size()),
                    nearIndices.data(), DWORD(nearIndices.size()), 0);
                d->SetRenderState(D3DRENDERSTATE_CULLMODE, cull); d->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
                d->SetTransform(D3DTRANSFORMSTATE_WORLD, &world0); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
                reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &projection);
            }
        }
        }
    }
    // [mesh] cell_log=1: at the stats frame, the cell map of each block with
    // shore cells: M mesh, S shore with game triangles kept, s shore without
    // any game triangle, . inland without (row r = x cell, column c = z cell).
    if (cellLog && Frames == statsFrame && LogFile) {
        char cellMap[16 * 17 + 1]; int n = 0; bool anyShore = false;
        int keptPerCell[256] = {};
        for (size_t k = 0; k + 2 < gameShoreIndices; k += 3) {
            float cx = 0, cz = 0; bool ok = true;
            for (int v = 0; v < 3; ++v) { const WORD i = shoreIndices[k + v]; if (i >= count || !seen[i]) { ok = false; break; } cx += world[size_t(i) * 2]; cz += world[size_t(i) * 2 + 1]; }
            if (!ok) continue;
            const int r = (std::max)(0, (std::min)(15, int(std::floor(cx / (3.f * terrain_heights::Cell)))));
            const int c = (std::max)(0, (std::min)(15, int(std::floor(cz / (3.f * terrain_heights::Cell)))));
            ++keptPerCell[c * 16 + r];
        }
        for (int r = 0; r < 16; ++r) {
            for (int c = 0; c < 16; ++c) {
                const bool shore = ShoreCell(bx + r, bz + c); anyShore = anyShore || shore;
                cellMap[n++] = covered[c * 16 + r] ? 'M' : shore ? (keptPerCell[c * 16 + r] ? 'S' : filled[c * 16 + r] ? 'F' : 's') : '.';
            }
            cellMap[n++] = '/';
        }
        cellMap[n] = 0;
        if (anyShore) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-cells\",\"frame\":%ld,\"block\":[%d,%d],\"pass\":%u,\"game_tris\":%lu,\"shore_tris\":%zu,\"map\":\"%s\"}\n",
                Frames, bx, bz, submission, indexCount / 3, shoreIndices.size() / 3, cellMap);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    uint64_t mask[4] = {};
    for (int cell = 0; cell < 256; ++cell) if (covered[cell]) mask[cell >> 6] |= (1ULL << (cell & 63));
    const WORD* drawnPtr = nullptr;
    DWORD drawnCount = 0;
    if ((mask[0] | mask[1] | mask[2] | mask[3]) == 0ULL) {
        drawnCount = 0;
    } else if ((mask[0] & mask[1] & mask[2] & mask[3]) == ~0ULL) {
        drawnPtr = e->indices.data();
        drawnCount = DWORD(e->indices.size());
    } else {
        if (!w->cachedMaskValid || memcmp(w->cachedMask, mask, sizeof(mask)) != 0) {
            size_t total = 0;
            int cell = 0;
            while (cell < 256) {
                while (cell < 256 && !covered[cell]) ++cell;
                if (cell >= 256) break;
                const int start = cell;
                while (cell < 256 && covered[cell]) ++cell;
                total += size_t(e->cellStart[cell] - e->cellStart[start]);
            }
            AllocPoint();
            w->cachedDrawn.resize(total);
            if (total) {
                WORD* dst = w->cachedDrawn.data();
                cell = 0;
                while (cell < 256) {
                    while (cell < 256 && !covered[cell]) ++cell;
                    if (cell >= 256) break;
                    const int start = cell;
                    while (cell < 256 && covered[cell]) ++cell;
                    const size_t n = size_t(e->cellStart[cell] - e->cellStart[start]);
                    if (n) {
                        memcpy(dst, e->indices.data() + e->cellStart[start], n * sizeof(WORD));
                        dst += n;
                    }
                }
            }
            memcpy(w->cachedMask, mask, sizeof(mask));
            w->cachedMaskValid = true;
        }
        drawnPtr = w->cachedDrawn.data();
        drawnCount = DWORD(w->cachedDrawn.size());
    }
    if (drawnCount == 0) { why = "empty"; NoteKept(why, count, indexCount, candidates, votes[best][2]); shoreIndices.clear(); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr); return false; }
    D3DMATRIX world0, view, projection;
    DWORD lighting = 0, cull = 0;
    if (FAILED(d->GetTransform(D3DTRANSFORMSTATE_WORLD, &world0)) || FAILED(d->GetTransform(D3DTRANSFORMSTATE_VIEW, &view)) ||
        FAILED(d->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection))) { InterlockedIncrement(&kept); return false; }
    d->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
    d->GetRenderState(D3DRENDERSTATE_CULLMODE, &cull);
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
    D3DMATRIX cpuView = cam.view, cpuProjection = cam.proj;
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    d->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    HRESULT hr = S_OK;
    bool refused = false;   // memory: the state is put back first
    if (!diag_hide::On(4)) try {
        const DWORD vCount = DWORD(e->vertices.size());
        if (!VbReady(d, *w, vCount)) { frame_trace::Timer timing(frame_trace::ColourMs); EnsureVertices(*e, *w); }
        if (DrawVariantVb(d, *w, vCount, drawnPtr, drawnCount, hr)) {
            if (variantLean && SUCCEEDED(hr) && !w->vertices.empty()) { spareVertices.swap(w->vertices); std::vector<Vertex>().swap(w->vertices); }
        } else {
            EnsureVertices(*e, *w);
            hr = reinterpret_cast<IndexedFn>(OriginalTable[26])(d, D3DPT_TRIANGLELIST, Fvf, w->vertices.data(), DWORD(w->vertices.size()),
                const_cast<WORD*>(drawnPtr), drawnCount, 0);
        }
    } catch (...) { refused = true; }
    d->SetRenderState(D3DRENDERSTATE_CULLMODE, cull);
    d->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
    d->SetTransform(D3DTRANSFORMSTATE_WORLD, &world0); d->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    reinterpret_cast<TransformFn>(OriginalTable[11])(d, D3DTRANSFORMSTATE_PROJECTION, &projection);
    if (refused) { why = "memory"; NoteRefused("vertices", bx, bz); }
    if (refused || FAILED(hr)) { InterlockedIncrement(&kept); return false; }
    if (ground_cover::enabled && !diag_hide::On(4)) {
        try { ground_cover::Collect(d, *e, *w, covered, cpu); }
        catch (...) {   // the ground is drawn: only plants are missing. A patch cut short must not be read again.
            for (auto& patch : ground_cover::patches) if (patch.block == e->block) patch.block = nullptr;
            NoteRefused("ground-cover", bx, bz);
        }
    }
    why = fitted ? "mesh" : "mesh-cached-fit";
    InterlockedIncrement(&replaced);
    CountFrame(count, indexCount, e, size_t(drawnCount) / 3);
    return true;
}
static bool Draw(IDirect3DDevice7* d, unsigned submission, DWORD fvf, const void* data, DWORD count, const WORD* indices, DWORD indexCount) {
    try { return DrawBlock(d, submission, fvf, data, count, indices, indexCount); }
    catch (...) {   // memory refused: this draw stays the game's own terrain
        why = "memory"; NoteRefused("draw", -1, -1); InterlockedIncrement(&kept); CountFrame(count, indexCount, nullptr);
        return false;
    }
}
} // namespace terrain_mesh
