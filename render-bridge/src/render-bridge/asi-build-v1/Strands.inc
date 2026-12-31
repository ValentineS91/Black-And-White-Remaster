// [objects] strand_fix (18 Dec 2026): the game's own hair strands (creature whiskers, head and face hair, mane and tail
// strands with a texture) drawn as thin hairs in world space.
//
// How the game draws them (read in runblack.exe 1.42): the strand method 0x847060 (this = the strand object) takes the
// spring-simulated points ([this+0x34], float3 each, count [[this+0x60]+0x5c], 4 on a whisker) and builds a
// camera-facing ribbon in WORLD space in its own frame: two vertices per point at body+0x10c (stride 12, left then right,
// offset by the half width at body+0x4c along cross(point - camera, segment)), one colour per vertex at body+0x6c, uv per
// vertex at body+0x2ec (u = i / (n - 1) along, v = 0 and 0.25 across). With a texture ([desc+0x60] == 1, [desc+0x78])
// it calls 0x81C090 (return 0x84769B), which projects them on the CPU into the TL buffer 0xE437E0 and draws one indexed
// list through 0x82F810 (DIP return 0x82F919, 0x81C5B6 at +0x30, 0x84769B at +0x50). A vertex in front of the near plane
// is flagged (0xE3B5E0) and left unprojected (view-space values in the TL slots); triangles that cross it are clipped by
// 0x81A760. Such a draw is refused by world conversion ("vertex-depth": its referenced vertices fail the z/rhw check), is
// then drawn in screen space and held by ui_defer as interface: flat, unlit and over the subtitles.
//
// With strand_fix=1 the draw is replaced: the frame of 0x847060 sits at a fixed place above the DIP's return slot
// (body = slot + 0x50 + 4 + 0x18, the six arguments of 0x81C090), so the game's exact world points are read from there,
// checked against the TL vertices the game projected (refused, old path, when they disagree by more than 4 pixels), and
// a new strip is built from the points (midpoints of the game's pairs) with side vectors across the view from the camera.
// Defaults (18 Dec 2026, launch L6) draw the 2001 ribbon itself in world space: the game's width (strand_width=1), no
// geometric taper (strand_tip=1), the game's texture coordinates (strand_uv_span=0: v 0..0.25, the whole width of the
// tapered hair in the texture, so the texture's alpha gives the taper and the ribbon looks as it did) and one card per
// strand (strand_hairs=1). It is drawn as world geometry (identity world, the game's CPU camera) with culling off,
// never through screen-space conversion, so it can never reach ui_defer.
// Alternatives kept as options (launches L3-L5, rejected on look): strand_width/strand_tip < 1 narrow and taper the card
// geometrically; strand_uv_span > 0 limits v to the core of the hair in the replacement texture (band v < 0.25, centre
// 0.5 + 0.03 t^2, half width 0.20 -> 0.016 of the band), which with a wide ribbon makes a flat opaque plank;
// strand_hairs > 1 draws a ribbon wider than strand_hair_spacing (0.06) as up to that many fine hairs each
// strand_hair_width (0.012) wide (the mandrill's crest then reads as a porcupine fan).
// A strand whose simulated points are NaN (seen: 6 to 9 of the tiger's 14 whiskers, from their first frame, never
// recovering) is repaired (strand_repair=1, default): see Repair below; the frame it is seen in, it is drawn from its last
// valid points carried with its owner's root for at most strand_hold frames (150) and strand_hold_move world units (3),
// else dropped (the old path drew it as screen-space junk).
// strand_follow=1 (default with strand_fix): a strand whose root lies in the box of a giant creature's replacement drawn
// this frame or the last (objects_whole::skinned_replace::strandOwners) moves with it: first by the offset from its root to the nearest
// vertex of the posed replacement when that is under strand_anchor world units (the root then sits on the sculpt's
// surface), then by the replacement's ground lift and its foreground scale toward the eye.
// strand_fix_alt=A-B,... (diagnostic) camera frames where strand_fix is flipped (same-run comparisons).
// strand_own_colour=1 (29 Dec 2026, default 0): the strand is drawn in the colour the creature's bank gives its set. The set
// holds three (neutral, evil, good: red at desc+8, green at +0x14, blue at +0x20) and the game blends them by the alignment at
// desc+0x64 (0x847710), multiplies by its light and gives the result to every vertex. The renderer takes a vertex colour for
// baked lighting and divides it by its largest component, which removes the light but also how dark the set is: the wolf's
// grey tail (93,96,79) and near-black evil one (30,25,25) were both drawn almost white, the mandrill's black crest yellow. The
// texture factor is not divided, so the un-lit colour goes there. strand_white (228, the tiger's whiskers, whose look the user
// approved on 18 Dec 2026) is the component drawn as full white, so those stay as they were.
// strand_own_colour_alt=A-B,... (diagnostic): camera frames where strand_own_colour is flipped.
// strand_log=A-B (diagnostic) bridge frames: one line per strand draw (points, check, owner, anchor) and the strand
// counters; with strand_fix=0 also whether the old path would refuse it and how many were held as interface.
// 0 = the game's ribbon left to the old path (old).
namespace strand_fix {
static int mode = 0;
static bool follow = true;
static float widthScale = 1.f, tipScale = 1.f, uvSpan = 0.f, anchorMax = .5f, hairSpacing = .06f, hairHalfMax = .006f;
static int hairsMax = 1;
static bool repair = true;
static bool tlColour = true;   // strand_tl_colour
static LONG repairFrom = 0;    // strand_repair_from=F (diagnostic): no repair before camera frame F
static int holdFrames = 150;
static float holdMove = 3.f;
static LONG altFrom[64] = {}, altTo[64] = {}; static int altCount = 0;
static bool ownColour = false;   // strand_own_colour
static float ownWhite = 228.f;   // strand_white
static LONG ownAltFrom[64] = {}, ownAltTo[64] = {}; static int ownAltCount = 0;
// strand colour begin (compiled by tools/tests/test_strand_colour.py)
// rgb[channel][neutral, evil, good] and the alignment (-1 evil to 1 good): the game's blend, cut to a whole number as it
// does, then scaled so that `white` is full and no component passes 255 (the hue is kept). Alpha 254: never a bridge mark.
static unsigned long OwnColour(const long rgb[3][3], float alignment, float white) {
    float a = alignment >= -1.f && alignment <= 1.f ? alignment : alignment > 1.f ? 1.f : alignment < -1.f ? -1.f : 0.f;   // NaN: 0
    const int to = a < 0.f ? 1 : 2;
    if (a < 0.f) a = -a;
    float c[3], most = 0.f;
    for (int k = 0; k < 3; ++k) {
        const long v = long((1.f - a) * float(rgb[k][0]) + a * float(rgb[k][to]));
        c[k] = float(v < 0 ? 0 : v > 255 ? 255 : v);
        if (c[k] > most) most = c[k];
    }
    float s = white > 0.f ? 255.f / white : 1.f;
    if (most * s > 255.f) s = 255.f / most;
    unsigned long out = 0xFEul;
    for (int k = 0; k < 3; ++k) out = (out << 8) | (unsigned long)(c[k] * s + .5f);
    return out;
}
// strand colour end
static LONG logFrom = 0, logTo = -1;
static LONG poisonFrom = 0, poisonTo = -1;   // strand_test_nan=A-B (diagnostic, camera frames)
static volatile LONG poisoned = 0;
static volatile LONG seen = 0, drawn = 0, left = 0, refused = 0, checkedDraws = 0, uncheckable = 0, wouldRefuse = 0,
    followed = 0, anchored = 0, lifted = 0, scaled = 0;
static volatile LONG dropped = 0, held = 0, repaired = 0, repairFailed = 0, repairedKink = 0, repairedLength = 0;
static const char* lastRefusal = "";
static float worstError = 0.f;
static bool Now() {
    bool on = mode != 0;
    if (altCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < altCount; ++k) if (camera >= altFrom[k] && camera <= altTo[k]) { on = !on; break; }
    }
    return on;
}
static bool OwnColourNow() {
    bool on = ownColour;
    if (ownAltCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < ownAltCount; ++k) if (camera >= ownAltFrom[k] && camera <= ownAltTo[k]) { on = !on; break; }
    }
    return on;
}
static void ReadRanges(const wchar_t* key, const wchar_t* configuration, LONG* from, LONG* to, int& count) {
    wchar_t t[1024] = {};
    GetPrivateProfileStringW(L"objects", key, L"", t, 1024, configuration);
    count = 0;
    for (wchar_t* q = t; *q && count < 64;) {
        wchar_t* e = nullptr; const long a = wcstol(q, &e, 10);
        if (e == q || *e != L'-') break;
        const long b = wcstol(e + 1, &e, 10);
        from[count] = a; to[count] = b; ++count;
        q = e; while (*q == L',' || *q == L' ') ++q;
    }
}
static bool LogNow() { return logTo >= logFrom && Frames >= logFrom && Frames <= logTo && LogFile; }
static float ReadFloat(const wchar_t* key, float fallback, const wchar_t* configuration) {
    wchar_t t[64] = {};
    GetPrivateProfileStringW(L"objects", key, L"", t, 64, configuration);
    if (!t[0]) return fallback;
    const float v = float(_wtof(t));
    return std::isfinite(v) ? v : fallback;
}
static void Configure(const wchar_t* configuration) {
    mode = int(GetPrivateProfileIntW(L"objects", L"strand_fix", 0, configuration));
    follow = GetPrivateProfileIntW(L"objects", L"strand_follow", 1, configuration) != 0;
    widthScale = (std::max)(.01f, ReadFloat(L"strand_width", 1.f, configuration));
    tipScale = (std::max)(0.f, (std::min)(1.f, ReadFloat(L"strand_tip", 1.f, configuration)));
    uvSpan = (std::max)(0.f, (std::min)(1.f, ReadFloat(L"strand_uv_span", 0.f, configuration)));
    anchorMax = (std::max)(0.f, ReadFloat(L"strand_anchor", .5f, configuration));
    hairSpacing = (std::max)(.001f, ReadFloat(L"strand_hair_spacing", .06f, configuration));
    hairHalfMax = (std::max)(.0005f, ReadFloat(L"strand_hair_width", .012f, configuration) * .5f);
    hairsMax = (std::max)(1, (std::min)(16, int(GetPrivateProfileIntW(L"objects", L"strand_hairs", 1, configuration))));
    repair = GetPrivateProfileIntW(L"objects", L"strand_repair", 1, configuration) != 0;
    tlColour = GetPrivateProfileIntW(L"objects", L"strand_tl_colour", 1, configuration) != 0;
    repairFrom = LONG(GetPrivateProfileIntW(L"objects", L"strand_repair_from", 0, configuration));
    holdFrames = int(GetPrivateProfileIntW(L"objects", L"strand_hold", 150, configuration));
    holdMove = (std::max)(0.f, ReadFloat(L"strand_hold_move", 3.f, configuration));
    ownColour = GetPrivateProfileIntW(L"objects", L"strand_own_colour", 0, configuration) != 0;
    ownWhite = (std::max)(1.f, ReadFloat(L"strand_white", 228.f, configuration));
    ReadRanges(L"strand_own_colour_alt", configuration, ownAltFrom, ownAltTo, ownAltCount);
    ReadRanges(L"strand_fix_alt", configuration, altFrom, altTo, altCount);
    wchar_t t[128] = {};
    GetPrivateProfileStringW(L"objects", L"strand_log", L"", t, 128, configuration);
    wchar_t* e = nullptr;
    const long a = wcstol(t, &e, 10);
    if (e != t && *e == L'-') { logFrom = a; logTo = wcstol(e + 1, nullptr, 10); }
    t[0] = 0; GetPrivateProfileStringW(L"objects", L"strand_test_nan", L"", t, 128, configuration);
    const long pa = wcstol(t, &e, 10);
    if (e != t && *e == L'-') { poisonFrom = pa; poisonTo = wcstol(e + 1, nullptr, 10); }
}
static void LogCounters(LONG frame) {
    if ((!mode && !altCount && logTo < logFrom) || !LogFile) return;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"strand-fix\",\"frame\":%ld,\"mode\":%d,\"seen\":%ld,\"drawn\":%ld,\"left_old\":%ld,\"refused\":%ld,\"last_refusal\":\"%s\",\"checked\":%ld,\"uncheckable\":%ld,\"worst_px\":%.2f,\"old_would_refuse\":%ld,\"held_as_ui\":%ld,\"dropped_nan\":%ld,\"owner_notes\":%ld,\"followed\":%ld,\"anchored\":%ld,\"lifted\":%ld,\"scaled\":%ld,\"held\":%ld,\"repaired\":%ld,\"repair_failed\":%ld,\"repaired_kink\":%ld,\"repaired_length\":%ld,\"test_nan\":%ld}\n",
        frame, mode, seen, drawn, left, refused, lastRefusal, checkedDraws, uncheckable, worstError, wouldRefuse, StrandDrawsHeldAsUi,
        dropped, objects_whole::skinned_replace::strandOwnerNotes, followed, anchored, lifted, scaled, held, repaired, repairFailed, repairedKink, repairedLength, poisoned);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
struct AnchorCache { std::uint64_t key = 0; DWORD vertex = 0; LONG frame = -100000; };
static std::unordered_map<DWORD, AnchorCache> anchors;   // by strand object
// strand_hold: the last valid points of each strand (world, as drawn) and its owner's root then.
struct HoldCache { LONG frame = -100000; DWORD n = 0, object = 0; float root[3] = {}; float P[32][3]; DWORD colour[64]; float uv[64][2]; };
static std::unordered_map<DWORD, HoldCache> holds;   // by strand object
// strand_repair (ScanSet below): the game's state of a strand is three arrays of n float3 at [this+0x34] (allocated with n * 36 bytes by
// 0x847D20, not cleared): the points, a copy of the points made each step by 0x8467C0, and a third array. The root point
// is moved toward its attachment by a spring (pos += k * (attach - pos)), so a NaN never leaves once it is in. A strand
// whose state holds a NaN takes the whole state of a valid sibling of the same set (the strand objects are 0x64 bytes
// apart in their owner's array, [owner+0x74]); the game then simulates it from there toward its own attachment.
struct RepairInfo { int tries = 0; bool logged = false; };
static std::unordered_map<DWORD, RepairInfo> repairs;
// One strand set (same descriptor, objects 0x64 apart around `self`): every member's state is read; a member is broken
// when its state is not finite, or its points (array 1) are implausible against the set: a segment length off the set's
// median for that segment by more than half of it, or (in a set whose strands are straight: median of the sharpest
// turn's cosine above 0.85) a turn sharper than 60 degrees. A broken member takes the state of the nearest sound member,
// its two point arrays moved by the difference of their roots (when the broken root is finite and within 3 units),
// the third array as the sibling has it.
struct Member { DWORD self = 0, buffer = 0; bool finite = false, broken = false; const char* why = ""; float v[32 * 9]; };
static void ScanSet(DWORD self, DWORD desc, DWORD n, bool log) {
    static Member members[49];
    int count = 0;
    for (int k = -24; k <= 24; ++k) {
        const DWORD other = self + DWORD(k * 0x64);
        DWORD od = 0, ob = 0;
        if (!SafeCopy(&od, reinterpret_cast<const void*>(uintptr_t(other) + 0x60), 4) || od != desc ||
            !SafeCopy(&ob, reinterpret_cast<const void*>(uintptr_t(other) + 0x34), 4) || !ob) continue;
        Member& m = members[count];
        m.self = other; m.buffer = ob; m.broken = false; m.why = "";
        if (!SafeCopy(m.v, reinterpret_cast<const void*>(uintptr_t(ob)), size_t(n) * 36)) continue;
        m.finite = true;
        for (DWORD i = 0; i < n * 9 && m.finite; ++i) m.finite = std::isfinite(m.v[i]) && std::abs(m.v[i]) <= 1e6f;
        if (!m.finite) { m.broken = true; m.why = "nan"; }
        ++count;
    }
    if (count < 1) return;
    auto seg = [&](const Member& m, DWORD i) { const float* a = m.v + 3 * i; const float* b = a + 3;
        return std::sqrt((b[0] - a[0]) * (b[0] - a[0]) + (b[1] - a[1]) * (b[1] - a[1]) + (b[2] - a[2]) * (b[2] - a[2])); };
    auto minCos = [&](const Member& m) { float c = 1.f;
        for (DWORD i = 1; i + 1 < n; ++i) {
            const float* a = m.v + 3 * (i - 1); const float* b = m.v + 3 * i; const float* d = m.v + 3 * (i + 1);
            const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {d[0] - b[0], d[1] - b[1], d[2] - b[2]};
            const float lu = std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]), lw = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
            if (lu > 1e-6f && lw > 1e-6f) c = (std::min)(c, (u[0] * w[0] + u[1] * w[1] + u[2] * w[2]) / (lu * lw));
        }
        return c; };
    auto median = [](std::vector<float>& x) { if (x.empty()) return 0.f; std::nth_element(x.begin(), x.begin() + x.size() / 2, x.end()); return x[x.size() / 2]; };
    std::vector<float> tmp;
    float medSeg[32] = {};
    for (DWORD i = 0; i + 1 < n; ++i) { tmp.clear(); for (int m = 0; m < count; ++m) if (members[m].finite) tmp.push_back(seg(members[m], i)); medSeg[i] = median(tmp); }
    tmp.clear(); for (int m = 0; m < count; ++m) if (members[m].finite) tmp.push_back(minCos(members[m]));
    const int sound = int(tmp.size());
    const float medCos = median(tmp);
    if (sound >= 3) for (int m = 0; m < count; ++m) {
        Member& x = members[m];
        if (!x.finite) continue;
        for (DWORD i = 0; i + 1 < n && !x.broken; ++i)
            if (medSeg[i] > 1e-5f && std::abs(seg(x, i) - medSeg[i]) > .5f * medSeg[i]) { x.broken = true; x.why = "length"; }
        if (!x.broken && medCos > .85f && minCos(x) < .5f) { x.broken = true; x.why = "kink"; }
    }
    for (int m = 0; m < count; ++m) {
        Member& x = members[m];
        RepairInfo& r = repairs[x.self];
        if (repairs.size() > 4096) repairs.clear();
        if (log && !r.logged && LogFile) {   // strand_log: every member's state once
            r.logged = true;
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"strand-state\",\"frame\":%ld,\"self\":\"%08lx\",\"desc\":\"%08lx\",\"n\":%lu,\"broken\":\"%s\",\"min_cos\":%.3f,\"set_cos\":%.3f,\"state\":[",
                Frames, x.self, desc, n, x.why, x.finite ? minCos(x) : -9.f, medCos);
            for (DWORD i = 0; i < n * 9; ++i) fprintf(LogFile, "%s%.5g", i ? "," : "", x.v[i]);
            fprintf(LogFile, "]}\n");
            ReleaseSRWLockExclusive(&LogLock);
        }
        if (!x.broken || r.tries >= 8) continue;
        // The nearest sound member.
        int best = -1;
        for (int d = 1; d < count && best < 0; ++d) {
            if (m - d >= 0 && !members[m - d].broken) best = m - d;
            else if (m + d < count && !members[m + d].broken) best = m + d;
        }
        if (best < 0) { InterlockedIncrement(&repairFailed); ++r.tries; continue; }
        const Member& g = members[best];
        float out[32 * 9];
        memcpy(out, g.v, size_t(n) * 36);
        float dr[3] = {};
        if (std::isfinite(x.v[0]) && std::isfinite(x.v[1]) && std::isfinite(x.v[2])) {
            for (int j = 0; j < 3; ++j) dr[j] = x.v[j] - g.v[j];
            if (std::sqrt(dr[0] * dr[0] + dr[1] * dr[1] + dr[2] * dr[2]) > 3.f) dr[0] = dr[1] = dr[2] = 0.f;
        }
        for (DWORD i = 0; i < 2 * n; ++i) for (int j = 0; j < 3; ++j) out[3 * i + j] += dr[j];
        ++r.tries;
        if (!SafeCopy(reinterpret_cast<void*>(uintptr_t(x.buffer)), out, size_t(n) * 36)) { InterlockedIncrement(&repairFailed); continue; }
        InterlockedIncrement(&repaired);
        if (!strcmp(x.why, "kink")) InterlockedIncrement(&repairedKink); else if (!strcmp(x.why, "length")) InterlockedIncrement(&repairedLength);
        if (log && LogFile) {
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"strand-repair\",\"frame\":%ld,\"self\":\"%08lx\",\"from\":\"%08lx\",\"n\":%lu,\"why\":\"%s\",\"try\":%d,\"moved\":[%.3f,%.3f,%.3f]}\n",
                Frames, x.self, g.self, n, x.why, r.tries, dr[0], dr[1], dr[2]);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
}
// A refused draw goes back to the old path only when world conversion takes it; one the old path would hold as interface
// is dropped for the frame instead (strand_fix never lets a strand reach ui_defer).
static thread_local bool dropOnRefuse = false;
static thread_local HRESULT* refuseResult = nullptr;
// The stage-0 texture's key (objects_whole::TextureKey), cached by surface for strand_log.
static std::uint64_t TextureKeyCached(IDirect3DDevice7* device) {
    static std::unordered_map<IDirectDrawSurface7*, std::uint64_t> keys;
    IDirectDrawSurface7* t = nullptr;
    if (FAILED(device->GetTexture(0, &t)) || !t) return 0;
    t->Release();
    auto it = keys.find(t);
    if (it != keys.end()) return it->second;
    if (keys.size() > 256) keys.clear();
    return keys[t] = objects_whole::TextureKey(device);
}
static bool Refuse(const char* why) {
    lastRefusal = why; InterlockedIncrement(&refused);
    if (dropOnRefuse && refuseResult) { *refuseResult = S_OK; return true; }
    StrandDrawPending = true;
    return false;
}

static bool Draw(IDirect3DDevice7* device, void* caller, const void* returnSlot, D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count,
        WORD* indices, DWORD indexCount, DWORD flags, HRESULT& result) {
    StrandDrawPending = false;
    if (caller != reinterpret_cast<void*>(0x0082f919) || fvf != 0x1c4u || !returnSlot) return false;
    const bool on = Now(), log = LogNow();
    if (!on && !log) return false;
    if (log) { static LONG lastCounters = -1; if (Frames / 300 != lastCounters) { lastCounters = Frames / 300; LogCounters(Frames); } }
    const unsigned char* slot = static_cast<const unsigned char*>(returnSlot);
    DWORD parent = 0, grand = 0;
    if (!SafeCopy(&parent, slot + 0x30, 4) || parent != 0x0081c5b6u || !SafeCopy(&grand, slot + 0x50, 4) || grand != 0x0084769bu) return false;
    InterlockedIncrement(&seen);
    // Would the old path refuse it? (the vertex-depth test of world conversion on the referenced vertices)
    bool oldRefuses = false;
    if (vertices && indices) {
        for (DWORD k = 0; k < indexCount && !oldRefuses; ++k) {
            if (indices[k] >= count) continue;
            TLVertex p = {};
            if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + size_t(indices[k]) * 32, sizeof(p))) break;
            oldRefuses = !std::isfinite(p.z) || !std::isfinite(p.rhw) || p.rhw <= 0 || p.z < 0 || p.z >= 1 || std::abs(p.z + p.rhw - 1) > .002f;
        }
    }
    if (oldRefuses) InterlockedIncrement(&wouldRefuse);
    dropOnRefuse = on && oldRefuses; refuseResult = &result;
    // The frame of the strand method 0x847060.
    const unsigned char* body = slot + 0x50 + 4 + 0x18;
    DWORD self = 0, desc = 0, n = 0; float half = 0.f;
    if (!SafeCopy(&self, body + 0x5c, 4) || !self || !SafeCopy(&desc, reinterpret_cast<const void*>(uintptr_t(self) + 0x60), 4) || !desc ||
        !SafeCopy(&n, reinterpret_cast<const void*>(uintptr_t(desc) + 0x5c), 4) || !SafeCopy(&half, body + 0x4c, 4)) {
        if (!on) { StrandDrawPending = true; InterlockedIncrement(&left); return false; }
        return Refuse("frame-unreadable");
    }
    float wv[64][3] = {}, uv[64][2] = {}; DWORD colour[64] = {};
    const bool sane = n >= 2 && n <= 32 && std::isfinite(half) && half > 0.f && half < 10.f &&
        SafeCopy(wv, body + 0x10c, size_t(n) * 24) && SafeCopy(colour, body + 0x6c, size_t(n) * 8) && SafeCopy(uv, body + 0x2ec, size_t(n) * 16);
    // strand_test_nan (diagnostic): one strand in three gets NaN written over its whole game state (3 x n float3) once in the
    // window, to exercise strand_repair and strand_hold (the frame after, the game draws it from NaN points).
    if (sane && on && poisonTo >= poisonFrom) {
        const LONG camera = bw_capture::CameraFrameNow();
        static std::unordered_map<DWORD, LONG> done;
        if (camera >= poisonFrom && camera <= poisonTo && (self / 0x64u) % 3u == 0u && done[self] != poisonFrom) {
            done[self] = poisonFrom;
            DWORD buffer = 0;
            const DWORD nan = 0x7fc00000u;   // quiet NaN
            DWORD fill[32 * 9];
            for (DWORD& f : fill) f = nan;
            if (SafeCopy(&buffer, reinterpret_cast<const void*>(uintptr_t(self) + 0x34), 4) && buffer &&
                SafeCopy(reinterpret_cast<void*>(uintptr_t(buffer)), fill, size_t(n) * 36)) InterlockedIncrement(&poisoned);
        }
    }
    bool finite = sane;
    for (DWORD i = 0; finite && i < 2 * n; ++i) finite = std::isfinite(wv[i][0]) && std::isfinite(wv[i][1]) && std::isfinite(wv[i][2]);
    const CpuCamera& cpu = CpuCamera::Read();
    // Check the frame against the TL vertices the game projected (unflagged, on screen).
    float err = 0.f; int checkedVerts = 0, flagged = 0;
    if (finite && cpu.valid && vertices) {
        for (DWORD i = 0; i < 2 * n && i < count; ++i) {
            DWORD flag = 0;
            if (!SafeCopy(&flag, reinterpret_cast<const void*>(0x00e3b5e0 + size_t(i) * 4), 4)) break;
            if (flag) { ++flagged; continue; }
            TLVertex p = {};
            if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + size_t(i) * 32, sizeof(p))) break;
            if (!(p.x > 1.f && p.y > 1.f && p.x < 2.f * cpu.halfW - 1.f && p.y < 2.f * cpu.halfH - 1.f)) continue;
            const float* q = wv[i];
            float v[3];
            for (int j = 0; j < 3; ++j) v[j] = q[0] * cpu.r[j] + q[1] * cpu.r[3 + j] + q[2] * cpu.r[6 + j] + cpu.t[j];
            if (!(v[2] > 1e-4f)) continue;
            const float sx = (cpu.cotX * v[0] / v[2] + 1.f) * cpu.halfW, sy = cpu.halfH * (1.f - cpu.cotY * v[1] / v[2]);
            err = (std::max)(err, (std::max)(std::abs(sx - p.x), std::abs(sy - p.y)));
            ++checkedVerts;
        }
    }
    if (checkedVerts) { InterlockedIncrement(&checkedDraws); if (err > worstError) worstError = err; } else InterlockedIncrement(&uncheckable);
    // Points (game frame) and the owner.
    float P[32][3];
    for (DWORD i = 0; i < n && finite; ++i) for (int j = 0; j < 3; ++j) P[i][j] = .5f * (wv[2 * i][j] + wv[2 * i + 1][j]);
    const objects_whole::skinned_replace::StrandOwner* owner = nullptr;
    float nearestRoot = -1.f; int nearestKind = -1; LONG nearestFrame = -1;   // strand_log: the closest record seen, box or not
    float anchor[3] = {}, anchorDist = -1.f;
    if (finite && follow) {
        float best = 1e30f;
        for (const auto& o : objects_whole::skinned_replace::strandOwners) {
            if (o.frame < 0) continue;
            {
                const float dx = P[0][0] - o.root[0], dy = P[0][1] - o.root[1], dz = P[0][2] - o.root[2], d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (nearestRoot < 0.f || d < nearestRoot) { nearestRoot = d; nearestKind = o.kind; nearestFrame = o.frame; }
            }
            if (o.frame < Frames - 1 || o.frame > Frames) continue;
            bool inside = true;
            for (int j = 0; j < 3 && inside; ++j) { const float r = P[0][j] - o.root[j]; inside = r >= o.lo[j] - .5f && r <= o.hi[j] + .5f; }
            if (!inside) continue;
            const float d = (P[0][0] - o.root[0]) * (P[0][0] - o.root[0]) + (P[0][2] - o.root[2]) * (P[0][2] - o.root[2]);
            if (d < best || (owner && o.frame > owner->frame && o.object == owner->object)) { best = d; owner = &o; }
        }
        if (owner && anchorMax > 0.f) {
            // The nearest posed vertex among the owner's parts drawn in the owner's frame (cached by strand for 120 frames).
            AnchorCache& c = anchors[self];
            auto vertexAt = [&](std::uint64_t key, DWORD index, float out[3]) -> bool {
                auto it = objects_whole::skinned_replace::instances.find(key);
                if (it == objects_whole::skinned_replace::instances.end() || size_t(index) * 40 + 12 > it->second.verts.size()) return false;
                memcpy(out, it->second.verts.data() + size_t(index) * 40, 12);
                return true;
            };
            bool cached = false;
            if (Frames - c.frame < 120) {
                for (const auto& o : objects_whole::skinned_replace::strandOwners)
                    if (o.frame == owner->frame && o.key == c.key) {
                        float q[3];
                        if (vertexAt(c.key, c.vertex, q)) { for (int j = 0; j < 3; ++j) anchor[j] = q[j] + o.root[j] - P[0][j]; cached = true; }
                        break;
                    }
            }
            if (!cached) {
                float bestD = 1e30f;
                for (const auto& o : objects_whole::skinned_replace::strandOwners) {
                    if (o.frame != owner->frame || o.object != owner->object) continue;
                    auto it = objects_whole::skinned_replace::instances.find(o.key);
                    if (it == objects_whole::skinned_replace::instances.end()) continue;
                    const std::vector<unsigned char>& verts = it->second.verts;
                    const float rel[3] = {P[0][0] - o.root[0], P[0][1] - o.root[1], P[0][2] - o.root[2]};
                    for (size_t i = 0; i + 1 <= verts.size() / 40; ++i) {
                        const float* q = reinterpret_cast<const float*>(verts.data() + i * 40);
                        const float dx = q[0] - rel[0], dy = q[1] - rel[1], dz = q[2] - rel[2], d = dx * dx + dy * dy + dz * dz;
                        if (d < bestD) { bestD = d; c.key = o.key; c.vertex = DWORD(i); for (int j = 0; j < 3; ++j) anchor[j] = q[j] - rel[j]; }
                    }
                }
                if (bestD < 1e29f) { c.frame = Frames; cached = true; }
            }
            if (cached) {
                anchorDist = std::sqrt(anchor[0] * anchor[0] + anchor[1] * anchor[1] + anchor[2] * anchor[2]);
                if (!(anchorDist <= anchorMax)) { anchor[0] = anchor[1] = anchor[2] = 0.f; }
            }
            if (anchors.size() > 4096) anchors.clear();
        }
    }
    auto logLine = [&](const char* what) {
        if (!log) return;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"strand\",\"frame\":%ld,\"camera\":%ld,\"what\":\"%s\",\"self\":\"%08lx\",\"n\":%lu,\"half\":%.4f,\"dip_count\":%lu,\"dip_indices\":%lu,\"flagged\":%d,\"checked\":%d,\"err_px\":%.2f,\"old_refuses\":%d,"
            "\"owner\":\"%08lx\",\"owner_frame\":%ld,\"lift\":%.3f,\"scale\":%.3f,\"anchor\":[%.3f,%.3f,%.3f],\"anchor_dist\":%.3f,\"nearest\":[%.2f,%d,%ld],\"colour\":\"%08lx\",\"texture\":\"%016llX\",\"uv0\":[%.3f,%.3f],\"p\":[",
            Frames, bw_capture::CameraFrameNow(), what, self, n, half, count, indexCount, flagged, checkedVerts, err, oldRefuses ? 1 : 0,
            owner ? owner->object : 0ul, owner ? owner->frame : -1l, owner ? owner->lift : 0.f, owner ? owner->scale : 1.f, anchor[0], anchor[1], anchor[2], anchorDist, nearestRoot, nearestKind, nearestFrame,
            colour[0], static_cast<unsigned long long>(TextureKeyCached(device)), uv[0][0], uv[0][1]);
        for (DWORD i = 0; finite && i < n; ++i) fprintf(LogFile, "%s[%.3f,%.3f,%.3f]", i ? "," : "", P[i][0], P[i][1], P[i][2]);
        fprintf(LogFile, "]}\n");
        ReleaseSRWLockExclusive(&LogLock);
    };
    if (!on) { logLine("old"); StrandDrawPending = true; InterlockedIncrement(&left); return false; }
    if (!sane) { logLine("insane"); return Refuse("frame-values"); }
    bool fromHold = false;
    if (!finite) {
        // A strand the game simulated to NaN: its state is repaired from a sibling for the next step, and this frame it is
        // drawn from its last valid points carried with its owner (strand_hold frames at most); else dropped.
        if (repair && bw_capture::CameraFrameNow() >= repairFrom) ScanSet(self, desc, n, log);
        auto it = holds.find(self);
        bool ok = it != holds.end() && it->second.n == n && Frames - it->second.frame <= holdFrames;
        float d[3] = {};
        if (ok && it->second.object) {
            const objects_whole::skinned_replace::StrandOwner* o = nullptr;
            for (const auto& q : objects_whole::skinned_replace::strandOwners)
                if (q.object == it->second.object && q.frame >= Frames - 1 && q.frame <= Frames && (!o || q.frame > o->frame)) o = &q;
            if (o) for (int j = 0; j < 3; ++j) d[j] = o->root[j] - it->second.root[j];
            else ok = Frames - it->second.frame <= 10;
            ok = ok && std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) <= holdMove;
        }
        if (!ok) { logLine("nan"); lastRefusal = "frame-nan"; InterlockedIncrement(&refused); InterlockedIncrement(&dropped); result = S_OK; return true; }
        for (DWORD i = 0; i < n; ++i) for (int j = 0; j < 3; ++j) P[i][j] = it->second.P[i][j] + d[j];
        memcpy(colour, it->second.colour, sizeof(colour)); memcpy(uv, it->second.uv, sizeof(uv));
        for (DWORD i = 0; i < n; ++i) for (int k = 0; k < 2; ++k) for (int j = 0; j < 3; ++j) wv[2 * i + k][j] = P[i][j];
        fromHold = true; finite = true; InterlockedIncrement(&held);
        logLine("held");
    }
    if (!cpu.valid) return Refuse("camera");
    // A strand whose whole state is NaN is not drawn by the game at all (strand_test_nan, launch L8), so its siblings
    // look for it: twice a second per strand set, a valid strand repairs the NaN strands of its set (same descriptor).
    if (repair && !fromHold && bw_capture::CameraFrameNow() >= repairFrom) {
        static std::unordered_map<DWORD, LONG> scanned;   // by descriptor
        LONG& last = scanned[desc];
        if (Frames - last >= 15 || Frames < last) {
            last = Frames;
            if (scanned.size() > 1024) scanned.clear();
            ScanSet(self, desc, n, log);
        }
    }
    if (checkedVerts && err > 4.f) { logLine("mismatch"); return Refuse("frame-mismatch"); }
    // Move with the creature.
    float s = 1.f, eyeS[3] = {};
    if (owner) {
        InterlockedIncrement(&followed);
        if (anchor[0] != 0.f || anchor[1] != 0.f || anchor[2] != 0.f) InterlockedIncrement(&anchored);
        if (owner->lift != 0.f) InterlockedIncrement(&lifted);
        s = owner->scale; memcpy(eyeS, owner->eye, sizeof(eyeS));
        if (s != 1.f) InterlockedIncrement(&scaled);
        for (DWORD i = 0; i < n; ++i) {
            for (int j = 0; j < 3; ++j) P[i][j] += anchor[j];
            P[i][1] += owner->lift;
            if (s != 1.f && s > 0.f) for (int j = 0; j < 3; ++j) P[i][j] = eyeS[j] + (P[i][j] - eyeS[j]) * s;
        }
    }
    if (!fromHold && holdFrames > 0) {
        HoldCache& hc = holds[self];
        if (holds.size() > 4096) { holds.clear(); }
        else {
            hc.frame = Frames; hc.n = n; hc.object = owner ? owner->object : 0;
            if (owner) memcpy(hc.root, owner->root, sizeof(hc.root));
            memcpy(hc.P, P, sizeof(float) * 3 * n); memcpy(hc.colour, colour, sizeof(colour)); memcpy(hc.uv, uv, sizeof(uv));
        }
    }
    float eye[3];
    for (int j = 0; j < 3; ++j) eye[j] = -(cpu.t[0] * cpu.inv[0 * 3 + j] + cpu.t[1] * cpu.inv[1 * 3 + j] + cpu.t[2] * cpu.inv[2 * 3 + j]);
    // strand_tl_colour=1 (default): the colours the game gave its projected vertices (diffuse and specular, as the old
    // world-converted draw used them); the frame's colours where a TL vertex is missing.
    const DWORD colour0 = colour[0];
    DWORD specular[64] = {}, tl0[2] = {};
    if (vertices && !fromHold) for (DWORD i = 0; i < 2 * n && i < count; ++i) {
        TLVertex p = {};
        if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + size_t(i) * 32, sizeof(p))) break;
        if (!i) { tl0[0] = p.diffuse; tl0[1] = p.specular; }
        if (tlColour) { colour[i] = p.diffuse; specular[i] = p.specular; }
    }
    // strand_own_colour: only over the game's own MODULATE of the strand texture by the colour.
    DWORD own = 0, colourOp = 0;
    if (OwnColourNow() && SUCCEEDED(device->GetTextureStageState(0, D3DTSS_COLOROP, &colourOp)) && colourOp == D3DTOP_MODULATE) {
        long sets[3][3] = {}; float alignment = 0.f;
        if (SafeCopy(sets, reinterpret_cast<const void*>(uintptr_t(desc) + 8), sizeof(sets)) &&
            SafeCopy(&alignment, reinterpret_cast<const void*>(uintptr_t(desc) + 0x64), 4)) own = DWORD(OwnColour(sets, alignment, ownWhite));
    }
    if (log) {
        DWORD st[8] = {};
        device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &st[0]); device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &st[1]);
        device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &st[2]); device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &st[3]);
        device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &st[4]); device->GetTextureStageState(0, D3DTSS_COLOROP, &st[5]);
        device->GetTextureStageState(0, D3DTSS_ALPHAOP, &st[6]); device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &st[7]);
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"strand-colour\",\"frame\":%ld,\"self\":\"%08lx\",\"half\":%.4f,\"frame_colour\":\"%08lx\",\"tl\":[\"%08lx\",\"%08lx\"],\"blend\":%lu,\"src\":%lu,\"dst\":%lu,\"atest\":%lu,\"zwrite\":%lu,\"colorop\":%lu,\"alphaop\":%lu,\"tfactor\":\"%08lx\",\"own\":\"%08lx\"}\n",
            Frames, self, half, colour0, tl0[0], tl0[1], st[0], st[1], st[2], st[3], st[4], st[5], st[6], st[7], own);
        ReleaseSRWLockExclusive(&LogLock);
    }
    // The strip: XYZ | DIFFUSE | SPECULAR | TEX1.
    struct Out { float x, y, z; DWORD diffuse, specular; float u, v; };
    static thread_local std::vector<Out> out;
    static thread_local std::vector<WORD> tris;
    // A ribbon wider than strand_hair_spacing carried several hairs in the 2001 art (its texture had nine lines across):
    // it is drawn as that many fine hairs spread over the ribbon's width, the spread narrowing to half toward the tip.
    const float sc = s > 0.f ? s : 1.f;
    const int hairs = (std::max)(1, (std::min)(hairsMax, int(std::lround(2.f * half / hairSpacing))));
    const float hairHalf = (std::min)(half * widthScale, hairs > 1 ? hairHalfMax : 1e30f) * sc;
    out.resize(size_t(hairs) * 2 * n);
    float side[32][3]; float ulen[32];
    for (DWORD i = 0; i < n; ++i) {
        const DWORD a = i ? i - 1 : 0, b = i + 1 < n ? i + 1 : n - 1;
        const float tg[3] = {P[b][0] - P[a][0], P[b][1] - P[a][1], P[b][2] - P[a][2]};
        const float vw[3] = {P[i][0] - eye[0], P[i][1] - eye[1], P[i][2] - eye[2]};
        float* sd = side[i];
        sd[0] = vw[1] * tg[2] - vw[2] * tg[1]; sd[1] = vw[2] * tg[0] - vw[0] * tg[2]; sd[2] = vw[0] * tg[1] - vw[1] * tg[0];
        float len = std::sqrt(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
        const float game[3] = {wv[2 * i][0] - wv[2 * i + 1][0], wv[2 * i][1] - wv[2 * i + 1][1], wv[2 * i][2] - wv[2 * i + 1][2]};
        if (!(len > 1e-8f) || !std::isfinite(len)) { memcpy(sd, game, sizeof(game)); len = std::sqrt(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]); }
        if (!(len > 1e-8f) || !std::isfinite(len)) { logLine("degenerate"); return Refuse("degenerate"); }
        if (sd[0] * game[0] + sd[1] * game[1] + sd[2] * game[2] < 0.f) len = -len;   // same side as the game's first vertex
        for (int j = 0; j < 3; ++j) sd[j] /= len;
        ulen[i] = uv[2 * i][0];
    }
    for (int h = 0; h < hairs; ++h) {
        // Per hair, fixed for the strand: a little off the even spacing and 70-100% of the strand's length, so a tuft
        // is not a comb.
        std::uint32_t r = (self * 2654435761u) ^ (std::uint32_t(h + 1) * 2246822519u);
        r ^= r >> 15; r *= 2654435769u; r ^= r >> 13;
        const float j0 = float(r & 0xffffu) / 65535.f, j1 = float((r >> 16) & 0xffffu) / 65535.f;
        const float across = hairs > 1 ? ((float(h) + .2f + .6f * j0) / float(hairs) - .5f) * 2.f * half * sc : 0.f;
        const float reach = hairs > 1 ? .7f + .3f * j1 : 1.f;
        float Q[32][3];
        for (DWORD i = 0; i < n; ++i) {
            const float q = float(i) * reach, f = q - std::floor(q);
            const DWORD i0 = (std::min)(DWORD(q), n - 1), i1 = (std::min)(i0 + 1, n - 1);
            for (int j = 0; j < 3; ++j) Q[i][j] = P[i0][j] + (P[i1][j] - P[i0][j]) * f;
        }
        for (DWORD i = 0; i < n; ++i) {
            const float t = float(i) / float(n - 1);
            const float w = hairHalf * (1.f - (1.f - tipScale) * t);
            const float centre = across * (1.f - .65f * t);
            const float u = ulen[i];
            float v0 = uv[2 * i][1], v1 = uv[2 * i + 1][1];
            if (uvSpan > 0.f) {
                const float tt = (std::min)(1.f, (std::max)(0.f, u / .97f));
                const float c = .5f + .03f * tt * tt, hw = .20f + (.016f - .20f) * std::pow(tt, .8f);
                v0 = .25f * (c - uvSpan * hw); v1 = .25f * (c + uvSpan * hw);
            }
            for (int k = 0; k < 2; ++k) {
                const float off = centre + (k ? -w : w);
                Out& o = out[size_t(h) * 2 * n + 2 * i + k];
                o.x = Q[i][0] + side[i][0] * off; o.y = Q[i][1] + side[i][1] * off; o.z = Q[i][2] + side[i][2] * off;
                o.diffuse = colour[2 * i + k]; o.specular = specular[2 * i + k]; o.u = uv[2 * i + k][0]; o.v = k ? v1 : v0;
            }
        }
    }
    tris.clear();
    for (int h = 0; h < hairs; ++h)
        for (DWORD i = 0; i + 1 < n; ++i) {
            const WORD a = WORD(size_t(h) * 2 * n + 2 * i);
            tris.insert(tris.end(), {a, WORD(a + 1), WORD(a + 2), WORD(a + 1), WORD(a + 3), WORD(a + 2)});
        }
    const DWORD tn = DWORD(tris.size());
    logLine("drawn");
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0, savedCull = 0;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) || FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) || FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_CULLMODE, &savedCull))) return Refuse("device-query");
    DWORD savedArg1 = 0, savedArg2 = 0, savedFactor = 0;
    const bool ownSet = own && SUCCEEDED(device->GetTextureStageState(0, D3DTSS_COLORARG1, &savedArg1)) &&
        SUCCEEDED(device->GetTextureStageState(0, D3DTSS_COLORARG2, &savedArg2)) && SUCCEEDED(device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &savedFactor));
    if (ownSet) {
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
        device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, own);
    }
    D3DMATRIX identity = {}; identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    D3DMATRIX view = cpu.View(), projection = cpu.Projection();
    if (SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity)) &&
        SUCCEEDED(device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view)) &&
        SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection)) &&
        SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE)) &&
        SUCCEEDED(device->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE))) {
        device_state_cache::NoteTransform(device, D3DTRANSFORMSTATE_PROJECTION, projection);
        result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1,
            out.data(), DWORD(out.size()), tris.data(), tn, flags);
    } else result = E_FAIL;
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    if (SUCCEEDED(reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &savedProjection)))
        device_state_cache::NoteTransform(device, D3DTRANSFORMSTATE_PROJECTION, savedProjection);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    device->SetRenderState(D3DRENDERSTATE_CULLMODE, savedCull);
    if (ownSet) {
        device->SetTextureStageState(0, D3DTSS_COLORARG1, savedArg1);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, savedArg2);
        device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, savedFactor);
    }
    (void)type;
    if (FAILED(result)) { result = S_OK; lastRefusal = "device-draw"; InterlockedIncrement(&refused); return true; }   // not repeated in screen space
    InterlockedIncrement(&drawn);
    InterlockedIncrement(&AdaptedCalls);
    return true;
}
}  // namespace strand_fix
