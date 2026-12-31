// [objects] skinned_replace_dir (23 Nov 2026): replacement meshes for skinned models.
// Included inside namespace objects_whole (ObjectsWhole.inc), just before Draw.
//
// Animated models (the Hand, villagers, animals, the creature) are skinned by the bridge
// every frame and submitted whole, so Remix's own mesh replacement cannot key them. Here
// the bridge reads replacement files (.bwsk, docs/SKINNED_REPLACEMENT_FORMAT.md) at
// startup and, when the game draws a primitive of the original model, skins the
// replacement with the game's own bone matrices of that draw and submits it instead.
//
// Identity of an original: a topology key of the primitive as the game holds it in
// memory and as the model file stores it (vertex count, triangle count, the triangle
// index list and the vertex-group table {count, bone}); positions are left out so
// the creature's run-time body morphs (fat/thin/strong/weak) and its good/evil files
// (same topology) all match. Every skinned primitive of the named model (and, for a
// pack mesh named STEM_n, of its other detail levels STEM_1..STEM_9 with the same bone
// count) maps to the one replacement, which is drawn once per object per frame: at
// the first of the object's primitives drawn in that frame; the others are skipped.
//
// Bones: [0xE9FE48] + 48 b is bone b's 4x3 matrix (bone space -> the game's scaled
// view space; the Hand's renderer 0x84C3C0 keeps them in world space and multiplies by
// the camera 0xEA9E40); the object draw 0x80DB30 fills the array for the whole object
// before its primitives are drawn. Per bone S_b = inverse_bind_b x bone_b x
// view-to-world; a vertex is the weighted sum of up to four S_b.
//
// Submission: positions relative to the root translation (WORLD = that translation), so a
// model that only moves keeps the same vertex data (Remix then updates the instance
// without rebuilding its acceleration structure); topology, texture and draw count stay
// fixed, so Remix's draw-call cache pairs the instance across frames (bucket by topology,
// then material and nearest position) and gives it motion vectors. Pose cache: when no
// bone moved relative to the root since the object's last draw the previous vertices are
// sent again unskinned. Large meshes are skinned on worker threads. Beyond
// skinned_replace_distance from the camera the original is drawn instead.
namespace skinned_replace {
// [objects] strand_fix (Strands.inc, 18 Dec 2026): where each giant creature's replacement was drawn this frame and the
// last, so the game's hair strands (whiskers, manes, tails) can be moved with it: the instance key of its posed vertices
// (root-relative, world scale), the game's root, the ground lift and the final world matrix (translation and, after the
// depth-reset quad, the foreground scale toward the eye). Written at every giant draw (creatures: kind 3); read by strand_fix only.
struct StrandOwner {
    LONG frame = -100;
    DWORD object = 0;
    std::uint64_t key = 0;   // instances[key].verts
    float root[3] = {}, lift = 0.f, scale = 1.f, eye[3] = {};
    float lo[3] = {}, hi[3] = {};   // root-relative box of the posed vertices
    int kind = 0;
};
static StrandOwner strandOwners[32];
static int strandOwnerNext = 0;
static volatile LONG strandOwnerNotes = 0;
static void NoteStrandOwner(DWORD object, std::uint64_t key, const float root[3], float lift, float scale, const float eye[3],
        const unsigned char* verts, size_t count, int kind) {
    InterlockedIncrement(&strandOwnerNotes);
    StrandOwner& o = strandOwners[strandOwnerNext];
    strandOwnerNext = (strandOwnerNext + 1) & 31;
    o.frame = Frames; o.object = object; o.key = key; o.lift = lift; o.scale = scale; o.kind = kind;
    memcpy(o.root, root, sizeof(o.root)); memcpy(o.eye, eye, sizeof(o.eye));
    for (int j = 0; j < 3; ++j) { o.lo[j] = 1e30f; o.hi[j] = -1e30f; }
    for (size_t i = 0; i < count; i += 5) {
        const float* q = reinterpret_cast<const float*>(verts + i * 40);
        for (int j = 0; j < 3; ++j) { o.lo[j] = (std::min)(o.lo[j], q[j]); o.hi[j] = (std::max)(o.hi[j], q[j]); }
    }
}
static std::wstring dir;                  // [objects] skinned_replace_dir (absolute, or relative to the game folder)
static float maxDistance = 0.f;           // [objects] skinned_replace_distance (world units; 0 = no limit)
static bool drawnBoxValid = false;        // [interior] figure_lights: the last TryDraw's world box (lo xyz, hi xyz), indoors only
static float drawnBox[6] = {};
// [objects] skinned_fade_offset=E (27 Nov 2026, diagnostic): with FLAG_ALPHA_FADE the blended second draw's vertices
// are moved E units out along their normals (in game, launch h2, the fading shell beyond the wrist never showed:
// the same geometry drawn twice in a frame may be taken as one by Remix). 0 = the same vertices (old).
static float fadeOffset = 0.f;
// [objects] skinned_fade_pass=0 (27 Nov 2026, engine "ring + gate"): no blended second draw for FLAG_ALPHA_FADE replacements
// (the first, alpha-tested opaque draw stays). Only the Norse gate carries the flag now (the Hand fades by hand_wrist_fade);
// since skinned_fade_offset its blended shell showed over the whole gate as bright yellow (it inherits the game's blend
// factors) and see-through with opacity micromaps. skinned_fade_off=A-B,... (camera frames, diagnostic): the same in those
// frames only. 1 = the blended second draw (old).
static bool fadePass = true;
// [objects] skinned_fade_blend=1 (27 Nov 2026, engine "sex key + gate", launch sg-g1): the blended second draw sets its own blend
// factors (source alpha / inverse source alpha) and puts the caller's back afterwards. Before, it took whatever factors the game's
// previous draw had left; with an additive pair the whole Land 1 gate's shell was added over the planks: a bright yellow, washed,
// see-through slab without visible ladders, for as long as the game's draw order left that pair (sg-g1: the whole 200 s run at one
// pose; other runs flipped back after a camera or clock change). 0 = inherited factors (old).
static bool fadeBlend = false;
// [objects] skinned_replace_states=1 (27 Nov 2026, engine "ring + gate", launch rg-g1): a replacement sets its own texture
// stage states (stage 0 colour = texture x diffuse, alpha = texture; stage 1 off) and puts the caller's back afterwards.
// Before, it inherited whatever the game's previous draw had left in stage 0/1, which depends on what else is on screen:
// close to the Land 1 gate its planks came out bright saturated yellow (rg-g1 gate-close; the same mesh read as brown planks
// from the village). skinned_replace_states_off=A-B,... (camera frames, diagnostic): inherited states there. 0 = inherited (old).
static bool ownStates = false;
static LONG statesOffFrom[16] = {}, statesOffTo[16] = {}; static int statesOffCount = 0;
static LONG fadeOffFrom[16] = {}, fadeOffTo[16] = {}; static int fadeOffCount = 0;
static int textureSize = 1024;           // [objects] skinned_replace_texture_size: the albedo is uploaded at most this size
static int threads = 4;                   // [objects] skinned_replace_threads: worker threads (0 = skin on the game thread)
static int parallelMin = 3000;            // vertices from which a mesh is skinned on the workers
static bool poseCache = true;             // [objects] skinned_replace_cache
// [skinned] opt-in pose-cache & distance/size update-rate throttling (all default OFF / legacy behaviour):
//   pose_cache=1        : enhanced pose cache (camera-pan-safe 0.002f default eps for non-heroes, skip zero-weight bones; -1 = force off)
//   pose_eps=F          : relaxed root-relative bone delta tolerance for non-hero figures (0 = legacy 1e-4f, or 0.002f when pose_cache=1)
//   pose_eps_size=F     : optional screen-height share cap for pose_eps (0 = all non-hero sizes)
//   mid_rate_dist=D     : world distance beyond which non-hero skinning runs every mid_rate_stride frames (0 = off)
//   mid_rate_stride=N   : stride past mid_rate_dist (1 = every frame, off)
//   far_rate_dist=D     : world distance beyond which non-hero skinning runs every far_rate_stride frames (0 = off)
//   far_rate_stride=N   : stride past far_rate_dist (1 = every frame, off)
//   far_step=N          : screen-size stride for tiny non-hero figures below far_step_size (1 = every frame, off)
//   far_step_size=F     : screen-height share threshold for far_step (default 0.04)
// Also accepted in [objects] with skinned_ prefix (e.g. skinned_pose_eps, skinned_far_step, skinned_far_step_size).
static int poseCacheMode = 0;
static float poseEps = 0.f, poseEpsSize = 0.f;
static float midRateDist = 0.f, farRateDist = 0.f;
static int midRateStride = 1, farRateStride = 1;
static int farStep = 1;
static float farStepSize = .04f;
// [objects] foreground_inside_skinned=1 (23 Nov 2026): inside the temple, [objects] foreground_scale moves
// only skinned draws (the advisors) after the depth-reset quad toward the camera. Indoors the scaling was
// switched off for everything (e22-l3: the room's own models drawn after a reset were misplaced), which
// left the advisor standing inside the room's light shafts (fragmented, e22-l13). 0 = off indoors (old).
static bool foregroundInsideSkinned = false;
static bool phaseOff = false;             // perf phase 34: replacements off
static bool livingIndex = false;          // [objects] living_index=1: skinned draws named by model (flip_log, living_log); Capture.ps1 -Follow sets it
static LONG livingLog[4] = {}; static int livingLogCount = 0;   // [objects] living_log=F1,F2: thing-list correlation at these frames
static LONG offFrom[16] = {}, offTo[16] = {}; static int offCount = 0;   // [objects] skinned_replace_off=A-B,...: camera frames with the originals only
static LONG bothFrom[16] = {}, bothTo[16] = {}; static int bothCount = 0;   // [objects] skinned_replace_both=A-B,...: camera frames with replacement AND original (alignment check)
static LONG flipnFrom[16] = {}, flipnTo[16] = {}; static int flipnCount = 0;   // diagnostic [objects] skinned_replace_flipn=A-B: normals negated
static LONG flipwFrom[16] = {}, flipwTo[16] = {}; static int flipwCount = 0;   // diagnostic [objects] skinned_replace_flipw=A-B: winding reversed
static volatile LONG ready = 0;           // set by the loader thread
static volatile LONG drawnCount = 0, skippedPrims = 0, cachedPoses = 0, throttledPoses = 0, farFallback = 0, refusedCount = 0, lazyLoadedCount = 0;
static volatile LONG64 skinnedVertices = 0;   // running total since start (64-bit: 32 bits wrapped after ~58,000 frames of play)
static volatile LONG skinMicros = 0, mirroredDraws = 0, skinOnlyMicros = 0;   // whole TryDraw / the skinning alone      // skinning time since the last counter line
static const char* lastRefusal = "";

struct Batch { std::vector<DWORD> verts; std::vector<WORD> idx, flipped; };   // flipped: the same triangles wound the other way
// Morph targets (25 Nov 2026, docs/SKINNED_REPLACEMENT_FORMAT.md "Morphs"): per-vertex position and normal deltas in
// the base bind pose's model space with the skeleton change removed, one per named end of a game axis (good/evil,
// fat/thin, strong/weak), each optionally with an albedo the texture cross-fades to.
struct MorphTarget { std::string name; DWORD axis = 0; std::wstring albedo; std::vector<float> dP, dN; std::vector<unsigned char> texels; int texW = 0, texH = 0; };
struct SharedAlbedo {
    std::wstring path;
    std::vector<unsigned char> texels;
    int texW = 0, texH = 0;
    std::uint64_t textureKey = 0;
    IDirectDrawSurface7* texture = nullptr;
    IDirect3DDevice7* device = nullptr;
    bool decoded = false, uploaded = false;
    int morphUsers = 0;
};
static std::vector<SharedAlbedo> sharedAlbedos;
static std::unordered_map<std::wstring, int> sharedAlbedoByPath;
static volatile LONG uniqueTexturesUploaded = 0, sharedReuses = 0;
static volatile LONG64 bytesFreed = 0;

struct Replacement {
    int leopardEvil = -1;
    std::wstring file, albedo;
    std::string original;
    DWORD flags = 0, submesh = 0, primitive = 0;
    DWORD headerVerts = 0, headerIndices = 0;
    int bones = 0;
    bool bodyLoaded = false, bodyFailed = false;
    std::vector<float> invBind;           // bones x 16 (row vectors)
    std::vector<float> pos, nrm, uv, wt;  // V x 3, V x 3, V x 2, V x 4
    std::vector<unsigned char> bid;       // V x 4
    std::vector<unsigned char> fadeAlpha; // V: the original art's alpha at each vertex's UV (hand_wrist_fade), empty = opaque art
    std::vector<unsigned char> fadeZone;  // V: 1 = faded or within 25 model units of a faded vertex (the facing rule's zone)
    std::vector<DWORD> indices;
    std::vector<Batch> batches;           // one when V <= 65535 (verts empty: all vertices)
    std::vector<float> boneUse;           // weight carried by each bone over all vertices (mirror vote)
    std::vector<DWORD> strideVertices[4];
    struct FootWeight { DWORD vertex; float left, right; };
    std::vector<FootWeight> wolfFeet;
    std::vector<DWORD> pawVertices[4];   // [objects] wild_cat_contact, sorted by paw bone 9..12
    int sharedAlbedo = -1;                // index into sharedAlbedos (-1 = none)
    int texW = 0, texH = 0;
    std::uint64_t textureKey = 0;
    IDirectDrawSurface7* texture = nullptr;
    bool textureTried = false;
    int keysRegistered = 0;
    char level = 0;                       // [objects] skinned_level_own: the detail level this file is made for ('1'..'9', 0 = none)
    bool isHero = false;                  // Hand, giant creatures, advisors, intro cutscene family: never throttled / never relaxed eps
    bool isGiant = false;                 // precomputed IsGiantCreatureOriginal(original)
    bool isChild = false;                 // precomputed P_BOY / P_GIRL
    bool isIntroHead = false;             // precomputed intro_eyes::fits match
    LONG statesLoggedAt = -1000;          // last frame skinned-replace-states was logged
    float radius = 0.f;                   // [objects] skinned_lod: bind-pose bounding radius (half the box diagonal, model units)
    int mainBone = 0;                     // the bone carrying the most weight (its scale turns radius into world units)
    volatile LONG drawn = 0;
    std::vector<MorphTarget> morphs;
    struct BlendSurface { IDirectDrawSurface7* surface = nullptr; LONG last = 0; };
    std::unordered_map<std::uint32_t, BlendSurface> levelTextures;   // cross-faded albedo per packed morph level set
    // [objects] creature_scars: clean 2001 256x256 RGB skins (base, good, evil) & live scar/tattoo overlay surface.
    bool cleanSkinTried = false;
    std::vector<unsigned char> cleanSkinBase, cleanSkinGood, cleanSkinEvil;
    IDirectDrawSurface7* scarOverlay = nullptr;
    IDirect3DDevice7* scarDevice = nullptr;
    IDirectDrawSurface7* scarLastSrc = nullptr;
    std::uint64_t scarLastHash = 0;
    LONG scarLastFrame = -1000;
    bool scarHasPixels = false;
};
static std::vector<Replacement> reps;
// Topology key (and the key without the triangle list) -> the replacements registered for it, each with
// the original primitive's texture id (primitive word 2; in memory [[prim+8]+0x18]). A draw takes the
// candidate whose texture matches; failing that, the first creature-file candidate (a creature's skin is
// re-composed at run time), never a pack candidate: the mesh pack has look-alike meshes of one topology
// for several tribes (P_NORS_M_A_2 and P_AZTC_M_A_2), told apart only by the texture.
// [objects] skinned_uv_key=1 (27 Nov 2026, engine "sex key"): a pack (strict) candidate also carries a UV key of its
// file mesh, and matches a draw only when the in-memory mesh's UV key agrees. At detail level 3 each tribe's man and
// woman share topology AND texture (only the UV layout differs; also boys of all four skin tones, and black/tan/
// oriental girls), so before the first one registered took both (Tibetan villagers drawn as the other sex, launch
// lv4). The key is order-independent (sum of per-vertex hashes of the 8 UV bytes, +12 of the 32-byte vertex), so a
// mesh held with its vertices in another order still matches. Computed once per mesh (PrimInfo cache). 0 = texture
// only (old).
static bool uvKeyOn = false;
// [objects] skinned_level_own=1 (29 Nov 2026, engine "levels"): a replacement can be level-specific. Every file is still
// registered for all sibling levels of its original (STEM_1..9), but a draw first takes the candidate MADE FOR the level
// being drawn, with the same texture and UV key checks; only when no such file is listed does it fall back to the first
// listed candidate (old). The level a file is made for: its name ending _mid = level 2, _far = level 3, otherwise the
// level its header's original names (P_NORS_F_A_2 -> 2). So a model's listing can be <model>_fb.bwsk (near, and every
// level without its own file; listed first), <model>_fb_mid.bwsk and <model>_fb_far.bwsk.
// 0 = the first listed candidate at every level (old).
static bool leopardEyeTransition = false;
static bool giantStrideProbe = false, wolfContact = false;
static bool wildCatContact = false;
static bool levelOwn = false;
// [objects] skinned_level_own_off=A-B,... (camera frames, diagnostic/timing): the old choice (first listed) in those frames.
static LONG levelOffFrom[16] = {}, levelOffTo[16] = {}; static int levelOffCount = 0;
struct Candidate { DWORD texture; int rep; bool strict; std::uint64_t uv; bool own; };
static std::unordered_map<std::uint64_t, std::vector<Candidate>> byKey, byLoose;
static const DWORD FlagWholeModel = 2;    // .bwsk flags bit 1: replaces every skinned primitive of the original (else the named one)      // topology key (and the key without the triangle list) -> replacement
// Living-thing index: topology key -> model name ("CreatureMesh/A_Tiger2_Base.l3d", "A_PIG_1").
static std::unordered_map<std::uint64_t, std::string> nameByKey, nameByLoose;
struct PrimInfo { DWORD vc = 0, tc = 0, triAddress = 0, groupAddress = 0, vertexAddress = 0; std::uint64_t key = 0, uv = 0; int rep = -1, repOld = -1; const std::string* name = nullptr;
    int lodRep[2] = {-1, -1}; };   // [objects] skinned_lod: the files made for levels 2 and 3 that this draw may take instead (same checks)
// [objects] skinned_lod=1 (5 Dec 2026, engine "figure cost"): a replaced figure small on screen takes its lighter detail-level
// file (_mid, _far; see skinned_level_own) even where the game draws a finer level. The game keeps some figures at its finest
// level far beyond the size where that matters (the children: 16-22k-vertex sculpts at level 1 across the village, launch
// tour-horizon-4dec: ~440k vertices CPU-skinned and sent to Remix each frame). Size on screen = the file's bind-pose radius x
// the posed scale x the projection's cot(fovY/2) / distance, as a share of the screen height: below skinned_lod_mid (0.15)
// the level-2 file, below skinned_lod_far (0.05) the level-3 file, each with 15 % hysteresis per figure; never finer than the
// level the game draws, and only where that level's own file is listed. skinned_lod_off=A-B,... (camera frames): the old
// choice in those frames (same-run comparisons). 0 = the level the game draws (old).
static bool lodOn = false;
static float lodMid = .15f, lodFar = .05f;
static LONG lodOffFrom[16] = {}, lodOffTo[16] = {}; static int lodOffCount = 0;
struct LodState { char level = 0; LONG frame = 0; };
static std::unordered_map<DWORD, LodState> lodLast;   // object (or primitive) -> the level it was drawn at
static volatile LONG lodMidDraws = 0, lodFarDraws = 0, lodVerticesSaved = 0;
// 5 Dec 2026 (engine "lod pop"): the followed thing's 3D object (Follow below); its detail-level switches are logged
// ("skinned-lod-follow": camera frame, share, distance, game and drawn level) so a dolly's shots can be matched to them.
static DWORD followObjectLod = 0; static int followLodLast = -1;
// Objects drawn with a child's replacement (P_BOY_*, P_GIRL_*): the tour's "follow child".
static SRWLOCK childLock = SRWLOCK_INIT; static std::unordered_set<DWORD> childObjects;
static std::unordered_map<DWORD, PrimInfo> prims;
struct Instance {
    LONG frame = -1;
    LONG skinFrame = -100000;
    int rep = -1;
    std::vector<float> rel;               // bones x 12: the pose the vertices were skinned with
    std::vector<unsigned char> verts;     // V x 40 (xyz, normal, diffuse, specular, uv)
    bool valid = false;
    bool flippedNormals = false;
    bool mirrored = false;
    bool hadWristAlpha = false;
    float morphW[8] = {};                 // the morph weights mpos/mnrm were made with
    bool morphed = false;
    std::vector<float> mpos, mnrm;        // base + sum w_k delta_k (positions, normals)
};
static std::unordered_map<std::uint64_t, Instance> instances;

static std::uint64_t Fnv(std::uint64_t h, const void* data, size_t bytes) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
static std::uint64_t TopologyKey(DWORD vc, DWORD tc, const void* tris, DWORD groupCount, const void* groups) {
    std::uint64_t h = 1469598103934665603ull;
    vc &= 0xffffu;
    h = Fnv(h, &vc, 4); h = Fnv(h, &tc, 4); h = Fnv(h, tris, size_t(tc) * 6);
    h = Fnv(h, &groupCount, 4); h = Fnv(h, groups, size_t(groupCount) * 4);
    return h | 1ull;
}
// The same without the triangle list (the game may hold a model's triangles in another order).
static std::uint64_t LooseKey(DWORD vc, DWORD tc, DWORD groupCount, const void* groups) {
    std::uint64_t h = 0x9e3779b97f4a7c15ull;
    vc &= 0xffffu;
    h = Fnv(h, &vc, 4); h = Fnv(h, &tc, 4); h = Fnv(h, &groupCount, 4); h = Fnv(h, groups, size_t(groupCount) * 4);
    return h | 1ull;
}
// UV key of vc vertices of 32 bytes (uv floats at +12..+19): order-independent sum of per-vertex FNV-1a.
static std::uint64_t UvKey(const unsigned char* vertices, DWORD vc) {
    std::uint64_t sum = 0;
    vc &= 0xffffu;
    for (DWORD i = 0; i < vc; ++i) sum += Fnv(0xcbf29ce484222325ull, vertices + size_t(i) * 32 + 12, 8) * 0x9e3779b97f4a7c15ull;
    return sum | 1ull;
}
static void Log(const char* format, ...) {
    if (!LogFile) return;
    va_list args; va_start(args, format);
    AcquireSRWLockExclusive(&LogLock);
    vfprintf(LogFile, format, args);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
    va_end(args);
}
static std::wstring GameDir() {
    wchar_t exe[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return L"";
    std::wstring d(exe);
    return d.substr(0, d.find_last_of(L"\\/") + 1);
}
static bool ReadAll(const std::wstring& path, std::vector<unsigned char>& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return false; }
    out.resize(size_t(n));
    const size_t got = fread(out.data(), 1, out.size(), f);
    fclose(f);
    return got == out.size();
}
static std::wstring Widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }
static std::string Narrow(const std::wstring& s) { std::string o; for (wchar_t c : s) o.push_back(c < 128 ? char(c) : '?'); return o; }
static bool ContainsCI(const std::string& haystack, const char* needle) {
    const size_t n = strlen(needle);
    if (n == 0 || haystack.size() < n) return false;
    for (size_t i = 0; i + n <= haystack.size(); ++i) {
        size_t j = 0;
        while (j < n && tolower(static_cast<unsigned char>(haystack[i + j])) == tolower(static_cast<unsigned char>(needle[j]))) ++j;
        if (j == n) return true;
    }
    return false;
}
static bool IsHeroModel(const std::string& original, const std::wstring& file, bool hasMorphs) {
    if (hasMorphs) return true;
    if (_strnicmp(original.c_str(), "CreatureMesh/", 13) == 0 || _strnicmp(original.c_str(), "CreatureMesh\\", 13) == 0) return true;
    if (ContainsCI(original, "hand_boned") || ContainsCI(original, "intro") ||
        ContainsCI(original, "markgood") || ContainsCI(original, "markevil") || ContainsCI(original, "advisor")) return true;
    const size_t sep = file.find_last_of(L"\\/");
    const std::string base = Narrow(sep == std::wstring::npos ? file : file.substr(sep + 1));
    if (ContainsCI(base, "intro_") || ContainsCI(base, "hand_boned") ||
        ContainsCI(base, "markgood") || ContainsCI(base, "markevil") || ContainsCI(base, "advisor")) return true;
    return false;
}

// ---------------------------------------------------------------- game files (format: tools/buildings/extract_l3d.py)
// Calls fn(submesh index, primitive index, texture id (primitive word 2), bone count, key, loose key, UV key (0 when the
// vertices lie outside the file; primitive word 4 = count, word 5 = offset of 32-byte vertices)) for every skinned
// primitive of an L3D.
using KeyFn = std::function<void(DWORD, DWORD, DWORD, DWORD, std::uint64_t, std::uint64_t, std::uint64_t)>;
static void L3dSkinnedKeys(const unsigned char* b, size_t size, const KeyFn& fn) {
    auto U = [&](size_t at) -> DWORD { DWORD v = 0xffffffffu; if (at + 4 <= size) memcpy(&v, b + at, 4); return v; };
    if (size < 76 || memcmp(b, "L3D0", 4) != 0) return;
    const DWORD subs = U(12), subTable = U(16);
    if (subs > 64) return;
    for (DWORD s = 0; s < subs; ++s) {
        const DWORD so = U(size_t(subTable) + 4 * s);
        const DWORD flags = U(so), primCount = U(size_t(so) + 4), primTable = U(size_t(so) + 8), boneCount = U(size_t(so) + 12);
        if (!(flags & 1) || primCount > 64) continue;
        for (DWORD p = 0; p < primCount; ++p) {
            const DWORD po = U(size_t(primTable) + 4 * p);
            const DWORD vc = U(size_t(po) + 16), tc = U(size_t(po) + 24), to = U(size_t(po) + 28), gc = U(size_t(po) + 32), go = U(size_t(po) + 36);
            if (vc == 0xffffffffu || tc > 65535 || gc > 4096 || size_t(to) + size_t(tc) * 6 > size || size_t(go) + size_t(gc) * 4 > size) continue;
            const DWORD vo = U(size_t(po) + 20), vn = vc & 0xffffu;
            const std::uint64_t uv = vo != 0xffffffffu && size_t(vo) + size_t(vn) * 32 <= size ? UvKey(b + vo, vn) : 0;
            fn(s, p, U(size_t(po) + 8), boneCount, TopologyKey(vc, tc, b + to, gc, b + go), LooseKey(vc, tc, gc, b + go), uv);
        }
    }
}
struct Pack {
    std::vector<unsigned char> data;
    size_t meshes = 0, meshesSize = 0;
    std::vector<std::pair<std::string, int>> names;   // MSH_ name -> index
    bool Load() {
        if (!data.empty()) return meshes != 0;
        const std::wstring g = GameDir();
        std::vector<unsigned char> header;
        if (!ReadAll(g + L"Data\\AllMeshes.h", header) || !ReadAll(g + L"Data\\AllMeshes.g3d", data) || data.size() < 8 || memcmp(data.data(), "LiOnHeAd", 8) != 0) return false;
        header.push_back(0);
        for (const char* m = strstr(reinterpret_cast<const char*>(header.data()), "MSH_"); m; m = strstr(m + 4, "MSH_")) {
            char name[128] = {}; int value = -1;
            if (sscanf_s(m + 4, "%127[A-Za-z0-9_] = %d", name, unsigned(sizeof(name)), &value) == 2 && value >= 0) names.emplace_back(name, value);
        }
        for (size_t p = 8; p + 36 <= data.size();) {
            DWORD n = 0; memcpy(&n, data.data() + p + 32, 4);
            if (strncmp(reinterpret_cast<const char*>(data.data() + p), "MESHES", 32) == 0) { meshes = p + 36; meshesSize = n; break; }
            p += 36 + size_t(n);
        }
        return meshes != 0;
    }
    bool Mesh(int index, const unsigned char*& b, size_t& size) const {
        if (!meshes || memcmp(data.data() + meshes, "MKJC", 4) != 0) return false;
        DWORD count = 0; memcpy(&count, data.data() + meshes + 4, 4);
        if (index < 0 || DWORD(index) >= count) return false;
        DWORD at = 0; memcpy(&at, data.data() + meshes + 8 + 4 * size_t(index), 4);
        if (size_t(at) + 12 > meshesSize) return false;
        DWORD s = 0; memcpy(&s, data.data() + meshes + at + 8, 4);
        if (size_t(at) + s > meshesSize) return false;
        b = data.data() + meshes + at; size = s;
        return true;
    }
    int Index(const std::string& name) const {
        for (const auto& n : names) if (_stricmp(n.first.c_str(), name.c_str()) == 0) return n.second;
        return -1;
    }
};
static Pack pack;

// [objects] hand_wrist_fade (6 Dec 2026): the alpha of an .l3d model's own first texture (header word 14 = count, word
// 15 = offset of a table of offsets, each -> uint32 id then 256 x 256 A4R4G4B4 texels); empty when it is opaque
// everywhere. ArtAlphaAt samples it bilinearly at a UV.
static std::vector<float> ArtAlpha(const std::vector<unsigned char>& file) {
    std::vector<float> a;
    if (file.size() < 76) return a;
    DWORD h[19]; memcpy(h, file.data(), sizeof(h));
    const DWORD n = h[14], table = h[15];
    if (n == 0 || n > 16 || size_t(table) + 4 > file.size()) return a;
    DWORD at = 0; memcpy(&at, file.data() + table, 4);
    const size_t texels = size_t(at) + 4, side = 256;
    if (texels + side * side * 2 > file.size()) return a;
    a.resize(side * side);
    bool any = false;
    for (size_t i = 0; i < side * side; ++i) {
        WORD v = 0; memcpy(&v, file.data() + texels + i * 2, 2);
        a[i] = float(v >> 12) / 15.f;
        any = any || a[i] < 1.f;
    }
    if (!any) a.clear();
    return a;
}
static float ArtAlphaAt(const std::vector<float>& a, float u, float v) {
    if (a.size() != 65536) return 1.f;
    const float x = (std::min)(255.f, (std::max)(0.f, u * 256.f - .5f));
    const float y = (std::min)(255.f, (std::max)(0.f, v * 256.f - .5f));
    const int x0 = int(x), y0 = int(y), x1 = (std::min)(x0 + 1, 255), y1 = (std::min)(y0 + 1, 255);
    const float fx = x - float(x0), fy = y - float(y0);
    const float r = (a[size_t(y0) * 256 + x0] * (1 - fx) + a[size_t(y0) * 256 + x1] * fx) * (1 - fy) +
                    (a[size_t(y1) * 256 + x0] * (1 - fx) + a[size_t(y1) * 256 + x1] * fx) * fy;
    return (std::min)(1.f, (std::max)(0.f, r));
}
// Decode a 2001 .l3d's primitive texture (256x256 A4R4G4B4) to 256x256 RGB8 for scar/tattoo diffing.
static std::vector<unsigned char> ArtRgb256(const std::vector<unsigned char>& file, DWORD primIdx) {
    std::vector<unsigned char> out;
    if (file.size() < 76) return out;
    DWORD h[19]; memcpy(h, file.data(), sizeof(h));
    const DWORD n = h[14], table = h[15];
    if (n == 0 || n > 16) return out;
    const DWORD idx = primIdx < n ? primIdx : 0u;
    if (size_t(table) + size_t(idx + 1) * 4 > file.size()) return out;
    DWORD at = 0; memcpy(&at, file.data() + table + idx * 4, 4);
    const size_t texels = size_t(at) + 4, side = 256;
    if (texels + side * side * 2 > file.size()) return out;
    out.resize(side * side * 3);
    for (size_t i = 0; i < side * side; ++i) {
        WORD v = 0; memcpy(&v, file.data() + texels + i * 2, 2);
        out[i * 3 + 0] = static_cast<unsigned char>(((v >> 8) & 0xf) * 17);
        out[i * 3 + 1] = static_cast<unsigned char>(((v >> 4) & 0xf) * 17);
        out[i * 3 + 2] = static_cast<unsigned char>((v & 0xf) * 17);
    }
    return out;
}
static void EnsureCleanSkins(Replacement& rep) {
    if (rep.cleanSkinTried) return;
    rep.cleanSkinTried = true;
    const std::wstring basePath = GameDir() + L"\\Data\\" + Widen(rep.original);
    std::vector<unsigned char> raw;
    if (ReadAll(basePath, raw)) rep.cleanSkinBase = ArtRgb256(raw, rep.primitive);
    if (rep.cleanSkinBase.size() != 256 * 256 * 3) return;
    auto tryVar = [&](const wchar_t* suf, std::vector<unsigned char>& dst) {
        size_t dot = basePath.rfind(L'.');
        if (dot == std::wstring::npos) return;
        std::wstring stem = basePath.substr(0, dot), ext = basePath.substr(dot);
        std::wstring cand = stem + suf + ext;
        std::vector<unsigned char> vr;
        if (ReadAll(cand, vr)) { dst = ArtRgb256(vr, rep.primitive); return; }
        // Also try replacing _Base / _base with _Good / _Evil
        if (stem.size() > 5) {
            std::wstring tail = stem.substr(stem.size() - 5);
            if (_wcsicmp(tail.c_str(), L"_base") == 0) {
                cand = stem.substr(0, stem.size() - 5) + suf + ext;
                if (ReadAll(cand, vr)) dst = ArtRgb256(vr, rep.primitive);
            }
        }
    };
    tryVar(L"_Good", rep.cleanSkinGood);
    tryVar(L"_Evil", rep.cleanSkinEvil);
}
static IDirectDrawSurface7* UpdateScarOverlay(IDirect3DDevice7* device, Replacement& rep, IDirectDrawSurface7* src, const float* mw, size_t mwCount) {
    if (!src) return nullptr;
    EnsureCleanSkins(rep);
    if (rep.cleanSkinBase.size() != 256 * 256 * 3) return nullptr;
    if (rep.scarDevice != device) {
        if (rep.scarOverlay) { rep.scarOverlay->Release(); rep.scarOverlay = nullptr; }
        rep.scarDevice = device; rep.scarLastSrc = nullptr; rep.scarLastHash = 0; rep.scarHasPixels = false;
    }
    if (src == rep.scarLastSrc && Frames - rep.scarLastFrame < 24) return rep.scarHasPixels ? rep.scarOverlay : nullptr;
    rep.scarLastFrame = Frames;
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    if (FAILED(src->Lock(nullptr, &sd, DDLOCK_READONLY | DDLOCK_WAIT, nullptr))) return rep.scarHasPixels ? rep.scarOverlay : nullptr;
    if (sd.dwWidth != 256 || sd.dwHeight != 256 || !sd.lpSurface || (sd.ddpfPixelFormat.dwRGBBitCount != 16 && sd.ddpfPixelFormat.dwRGBBitCount != 32)) {
        src->Unlock(nullptr); return nullptr;
    }
    const DWORD bpp = sd.ddpfPixelFormat.dwRGBBitCount / 8;
    std::uint64_t h = 14695981039346656037ull;
    for (int y = 0; y < 256; y += 4) h = Fnv(h, static_cast<const unsigned char*>(sd.lpSurface) + size_t(y) * size_t(sd.lPitch), size_t(256) * bpp);
    if (src == rep.scarLastSrc && h == rep.scarLastHash) { src->Unlock(nullptr); return rep.scarHasPixels ? rep.scarOverlay : nullptr; }
    rep.scarLastSrc = src; rep.scarLastHash = h;
    float wGood = 0.f, wEvil = 0.f;
    for (size_t k = 0; k < mwCount && k < rep.morphs.size(); ++k) {
        if (rep.morphs[k].axis == 1) wGood = (std::max)(0.f, (std::min)(1.f, mw[k]));
        else if (rep.morphs[k].axis == 2) wEvil = (std::max)(0.f, (std::min)(1.f, mw[k]));
    }
    const bool useGood = wGood > 0.02f && rep.cleanSkinGood.size() == 256 * 256 * 3;
    const bool useEvil = wEvil > 0.02f && rep.cleanSkinEvil.size() == 256 * 256 * 3;
    static thread_local std::vector<unsigned char> rgba(256 * 256 * 4);
    int diffPixels = 0;
    const DWORD rMask = sd.ddpfPixelFormat.dwRBitMask, gMask = sd.ddpfPixelFormat.dwGBitMask, bMask = sd.ddpfPixelFormat.dwBBitMask;
    auto chShift = [](DWORD m, int& shift, int& bits) { shift = 0; bits = 0; if (!m) return; while ((m & 1u) == 0) { m >>= 1; ++shift; } while (m & 1u) { m >>= 1; ++bits; } };
    int rs, rb, gs, gb, bs, bb; chShift(rMask, rs, rb); chShift(gMask, gs, gb); chShift(bMask, bs, bb);
    for (int y = 0; y < 256; ++y) {
        const unsigned char* row = static_cast<const unsigned char*>(sd.lpSurface) + size_t(y) * size_t(sd.lPitch);
        for (int x = 0; x < 256; ++x) {
            DWORD px = 0; memcpy(&px, row + size_t(x) * bpp, bpp);
            const int r = rb ? int(((px & rMask) >> rs) * 255u / ((1u << rb) - 1u)) : 0;
            const int g = gb ? int(((px & gMask) >> gs) * 255u / ((1u << gb) - 1u)) : 0;
            const int b = bb ? int(((px & bMask) >> bs) * 255u / ((1u << bb) - 1u)) : 0;
            const size_t i3 = (size_t(y) * 256 + size_t(x)) * 3;
            float br = rep.cleanSkinBase[i3], bg = rep.cleanSkinBase[i3 + 1], bb0 = rep.cleanSkinBase[i3 + 2];
            if (useGood) { br += (rep.cleanSkinGood[i3] - br) * wGood; bg += (rep.cleanSkinGood[i3 + 1] - bg) * wGood; bb0 += (rep.cleanSkinGood[i3 + 2] - bb0) * wGood; }
            if (useEvil) { br += (rep.cleanSkinEvil[i3] - br) * wEvil; bg += (rep.cleanSkinEvil[i3 + 1] - bg) * wEvil; bb0 += (rep.cleanSkinEvil[i3 + 2] - bb0) * wEvil; }
            const int dr = std::abs(r - int(br + 0.5f)), dg = std::abs(g - int(bg + 0.5f)), db = std::abs(b - int(bb0 + 0.5f));
            const int mx = (std::max)(dr, (std::max)(dg, db));
            unsigned char a = 0;
            if (mx > 38) { a = static_cast<unsigned char>((std::min)(235, int(float(mx - 38) * 3.5f))); ++diffPixels; }
            const size_t o = (size_t(y) * 256 + size_t(x)) * 4;
            rgba[o + 0] = static_cast<unsigned char>(b); rgba[o + 1] = static_cast<unsigned char>(g);
            rgba[o + 2] = static_cast<unsigned char>(r); rgba[o + 3] = a;
        }
    }
    src->Unlock(nullptr);
    rep.scarHasPixels = diffPixels > 24;
    if (!rep.scarHasPixels) return nullptr;
    if (!rep.scarOverlay) {
        IDirectDraw7* dd = nullptr; IDirectDrawSurface7* rt = nullptr;
        if (SUCCEEDED(device->GetRenderTarget(&rt)) && rt) {
            rt->GetDDInterface(reinterpret_cast<void**>(&dd)); rt->Release();
        }
        if (!dd) return nullptr;
        DDSURFACEDESC2 od = {}; od.dwSize = sizeof(od);
        od.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
        od.dwWidth = 256; od.dwHeight = 256;
        od.ddsCaps.dwCaps = DDSCAPS_TEXTURE; od.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        od.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        od.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        od.ddpfPixelFormat.dwRGBBitCount = 32;
        od.ddpfPixelFormat.dwRBitMask = 0x00ff0000u; od.ddpfPixelFormat.dwGBitMask = 0x0000ff00u;
        od.ddpfPixelFormat.dwBBitMask = 0x000000ffu; od.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000u;
        dd->CreateSurface(&od, &rep.scarOverlay, nullptr);
        dd->Release();
        if (!rep.scarOverlay) return nullptr;
    }
    DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
    if (SUCCEEDED(rep.scarOverlay->Lock(nullptr, &ld, DDLOCK_WRITEONLY | DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 256; ++y) memcpy(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * size_t(ld.lPitch), rgba.data() + size_t(y) * 256 * 4, 256 * 4);
        rep.scarOverlay->Unlock(nullptr);
    }
    return rep.scarOverlay;
}
static std::vector<float> handArtAlpha;   // the 2001 Hand art's alpha (Hand_Boned_*.l3d; the three share it), for the original route
// A replacement's per-vertex alpha = its original model's art alpha at the vertex's UV (the replacement keeps the
// original's UV layout). Left empty when that art is opaque everywhere.
static void FadeAlpha(Replacement& rep, const std::vector<unsigned char>& file) {
    rep.fadeAlpha.clear();
    const std::vector<float> a = ArtAlpha(file);
    if (a.empty()) return;
    const size_t V = rep.uv.size() / 2;
    rep.fadeAlpha.resize(V);
    for (size_t i = 0; i < V; ++i) rep.fadeAlpha[i] = static_cast<unsigned char>(std::lround(ArtAlphaAt(a, rep.uv[i * 2], rep.uv[i * 2 + 1]) * 255.f));
    // The zone the facing rule covers: the faded vertices and every vertex within 25 model units of one (the opaque
    // inside of the forearm just above the fade, seen through its open end; launch hf5).
    std::vector<size_t> faded;
    for (size_t i = 0; i < V; ++i) if (rep.fadeAlpha[i] < 255) faded.push_back(i);
    rep.fadeZone.assign(V, 0);
    for (size_t i = 0; i < V; ++i) {
        const float* p = &rep.pos[i * 3];
        for (size_t k : faded) {
            const float* q = &rep.pos[k * 3];
            const float dx = p[0] - q[0], dy = p[1] - q[1], dz = p[2] - q[2];
            if (dx * dx + dy * dy + dz * dz <= 625.f) { rep.fadeZone[i] = 1; break; }
        }
    }
}
// [objects] hand_wrist_fade: the faded part as the 2001 Hand shows it. The game draws it with back faces culled, so through
// the faint arm end one sees what lies behind, never the inside of the arm; Remix draws every blended surface two-sided
// (rtx_instance_manager: culling off for blending), so the inside of the hollow forearm showed as a dark cuff (launch
// hf3). A vertex of the faded zone (faded, or near the fade: the inside just above it, hf5) whose normal faces away from
// the camera keeps alpha x smoothstep(-0.45, -0.05, facing): edge-on
// (silhouette) vertices stay as they are, the inside seen from the open end goes.
static unsigned char FacingAlpha(unsigned char a, const float* p, const float* n, const float* eye) {
    const float d[3] = {eye[0] - p[0], eye[1] - p[1], eye[2] - p[2]};
    const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(l > 1e-4f)) return a;
    const float f = (n[0] * d[0] + n[1] * d[1] + n[2] * d[2]) / l;
    const float t = (std::min)(1.f, (std::max)(0.f, (f + .45f) / .4f));
    return static_cast<unsigned char>(std::lround(float(a) * t * t * (3.f - 2.f * t)));
}
// The original's skinned primitives (and its pack siblings) -> replacement r.
static void RegisterOriginal(int r) {
    Replacement& rep = reps[size_t(r)];
    bool strict = false, own = true;   // own: the keys being added are the original's own mesh (not a sibling level)
    auto add = [&](DWORD submesh, DWORD primitive, DWORD texture, DWORD bones, std::uint64_t key, std::uint64_t loose, std::uint64_t uv) {
        if (int(bones) != rep.bones) return;
        if (!(rep.flags & FlagWholeModel) && (submesh != rep.submesh || primitive != rep.primitive)) return;
        byLoose[loose].push_back({texture, r, strict, uv, own});
        byKey[key].push_back({texture, r, strict, uv, own});
        ++rep.keysRegistered;
        if (uvKeyOn && strict)
            Log("{\"event\":\"skinned-replace-key\",\"original\":\"%s\",\"texture\":%lu,\"key\":\"%016llx\",\"uv\":\"%016llx\"}\n", rep.original.c_str(),
                static_cast<unsigned long>(texture), static_cast<unsigned long long>(key), static_cast<unsigned long long>(uv));
    };
    std::string name = rep.original;
    for (char& c : name) if (c == '/') c = '\\';
    std::vector<unsigned char> file;
    if (name.find('.') != std::string::npos && ReadAll(GameDir() + L"Data\\" + Widen(name), file)) {
        if (file.size() >= 4 && memcmp(file.data(), "L3D0", 4) != 0) {
            for (size_t i = 1; i + 4 <= file.size(); ++i) {
                if (memcmp(file.data() + i, "L3D0", 4) == 0) {
                    file.erase(file.begin(), file.begin() + static_cast<std::vector<unsigned char>::difference_type>(i));
                    break;
                }
            }
        }
        L3dSkinnedKeys(file.data(), file.size(), add);
        return;
    }
    if (!pack.Load()) return;
    strict = true;   // pack meshes: tribes share topologies; the texture tells them apart
    const size_t us = name.find_last_of('_');
    const bool levelled = us != std::string::npos && us + 2 == name.size() && isdigit(static_cast<unsigned char>(name.back()));
    // [objects] skinned_level_own: the level this file is made for. The file name decides (<model>_..._mid.bwsk = level 2,
    // ..._far.bwsk = level 3; an assets tool may write the near level's name into every copy's header); otherwise the level
    // its header's original names (P_NORS_F_A_2 -> 2).
    char level = levelled ? name.back() : 0;
    {
        std::wstring stem = rep.file.substr(rep.file.find_last_of(L"\\/") + 1);
        stem = stem.substr(0, stem.find_last_of(L'.'));
        for (wchar_t& c : stem) c = wchar_t(towlower(c));
        auto ends = [&](const wchar_t* s) { const size_t n = wcslen(s); return stem.size() >= n && stem.compare(stem.size() - n, n, s) == 0; };
        if (levelled && ends(L"_mid")) level = '2';
        else if (levelled && ends(L"_far")) level = '3';
    }
    rep.level = level;
    own = levelled && name.back() == level;
    const int index = pack.Index(name);
    const unsigned char* b = nullptr; size_t size = 0;
    if (index >= 0 && pack.Mesh(index, b, size)) L3dSkinnedKeys(b, size, add);
    // Other detail levels: STEM_1 .. STEM_9.
    if (levelled) {
        for (char d = '1'; d <= '9'; ++d) {
            const std::string sibling = name.substr(0, us + 1) + d;
            if (sibling == name) continue;
            own = d == level;
            const int si = pack.Index(sibling);
            if (si >= 0 && pack.Mesh(si, b, size)) L3dSkinnedKeys(b, size, add);
        }
    }
}
static void BuildLivingIndex() {
    if (pack.Load()) {
        for (const auto& n : pack.names) {
            const unsigned char* b = nullptr; size_t size = 0;
            if (n.first.size() < 2 || (n.first[0] != 'P' && n.first[0] != 'A') || n.first[1] != '_') continue;
            if (!pack.Mesh(n.second, b, size)) continue;
            L3dSkinnedKeys(b, size, [&](DWORD, DWORD, DWORD, DWORD, std::uint64_t key, std::uint64_t loose, std::uint64_t) { nameByKey.emplace(key, n.first); nameByLoose.emplace(loose, n.first); });
        }
    }
    WIN32_FIND_DATAW found = {};
    const std::wstring folder = GameDir() + L"Data\\CreatureMesh\\";
    HANDLE search = FindFirstFileW((folder + L"*.l3d").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            std::vector<unsigned char> file;
            if (!ReadAll(folder + found.cFileName, file)) continue;
            const std::string name = "CreatureMesh/" + Narrow(found.cFileName);
            L3dSkinnedKeys(file.data(), file.size(), [&](DWORD, DWORD, DWORD, DWORD, std::uint64_t key, std::uint64_t loose, std::uint64_t) { nameByKey.emplace(key, name); nameByLoose.emplace(loose, name); });
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
}

// ---------------------------------------------------------------- textures
// DDS: A8R8G8B8 / X8R8G8B8 / DXT1 / DXT3 / DXT5, the largest mip level not above textureSize.
static void DecodeBlock(const unsigned char* blk, int fourcc, unsigned char out[16][4]) {
    const unsigned char* col = fourcc == 1 ? blk : blk + 8;
    const unsigned c0 = col[0] | col[1] << 8, c1 = col[2] | col[3] << 8;
    const unsigned bits = col[4] | col[5] << 8 | col[6] << 16 | unsigned(col[7]) << 24;
    int pal[4][3];
    auto split = [](unsigned c, int* o) { o[0] = int(((c >> 11) & 31) * 255 / 31); o[1] = int(((c >> 5) & 63) * 255 / 63); o[2] = int((c & 31) * 255 / 31); };
    split(c0, pal[0]); split(c1, pal[1]);
    const bool four = fourcc != 1 || c0 > c1;
    for (int k = 0; k < 3; ++k) {
        pal[2][k] = four ? (2 * pal[0][k] + pal[1][k]) / 3 : (pal[0][k] + pal[1][k]) / 2;
        pal[3][k] = four ? (pal[0][k] + 2 * pal[1][k]) / 3 : 0;
    }
    unsigned char alpha[16];
    if (fourcc == 3) for (int p = 0; p < 16; ++p) alpha[p] = static_cast<unsigned char>(((blk[p / 2] >> (4 * (p & 1))) & 15) * 17);
    else if (fourcc == 5) {
        int a[8]; a[0] = blk[0]; a[1] = blk[1];
        if (a[0] > a[1]) for (int k = 1; k < 7; ++k) a[k + 1] = ((7 - k) * a[0] + k * a[1]) / 7;
        else { for (int k = 1; k < 5; ++k) a[k + 1] = ((5 - k) * a[0] + k * a[1]) / 5; a[6] = 0; a[7] = 255; }
        unsigned long long ab = 0; for (int k = 0; k < 6; ++k) ab |= static_cast<unsigned long long>(blk[2 + k]) << (8 * k);
        for (int p = 0; p < 16; ++p) alpha[p] = static_cast<unsigned char>(a[(ab >> (3 * p)) & 7]);
    } else for (int p = 0; p < 16; ++p) alpha[p] = 255;
    for (int p = 0; p < 16; ++p) {
        const unsigned idx = (bits >> (2 * p)) & 3;
        out[p][0] = static_cast<unsigned char>(pal[idx][2]); out[p][1] = static_cast<unsigned char>(pal[idx][1]); out[p][2] = static_cast<unsigned char>(pal[idx][0]);
        out[p][3] = fourcc == 1 ? (!four && idx == 3 ? 0 : 255) : alpha[p];
    }
}
static bool LoadDds(const std::vector<unsigned char>& f, std::vector<unsigned char>& bgra, int& w, int& h) {
    if (f.size() < 128 || memcmp(f.data(), "DDS ", 4) != 0) return false;
    DWORD hh = 0, ww = 0, mips = 0, pfFlags = 0, fourccRaw = 0, bits = 0, rmask = 0;
    memcpy(&hh, &f[12], 4); memcpy(&ww, &f[16], 4); memcpy(&mips, &f[28], 4);
    memcpy(&pfFlags, &f[80], 4); memcpy(&fourccRaw, &f[84], 4); memcpy(&bits, &f[88], 4); memcpy(&rmask, &f[92], 4);
    if (!mips) mips = 1;
    int fourcc = 0;
    size_t at = 128;
    bool swapRB = false;
    if ((pfFlags & 4) && fourccRaw == MAKEFOURCC('D', 'X', '1', '0')) {
        // DX10 header (the assets side's .rtex.dds): DXGI format at 128, data from 148.
        if (f.size() < 148) return false;
        DWORD dxgi = 0; memcpy(&dxgi, &f[128], 4);
        at = 148;
        if (dxgi == 71 || dxgi == 72) fourcc = 1;
        else if (dxgi == 74 || dxgi == 75) fourcc = 3;
        else if (dxgi == 77 || dxgi == 78) fourcc = 5;
        else if (dxgi == 87 || dxgi == 91) { bits = 32; rmask = 0x00ff0000u; pfFlags = 1; }
        else if (dxgi == 28 || dxgi == 29) { bits = 32; rmask = 0x00ff0000u; pfFlags = 1; swapRB = true; }
        else return false;
    }
    else if (pfFlags & 4) { if (fourccRaw == MAKEFOURCC('D', 'X', 'T', '1')) fourcc = 1; else if (fourccRaw == MAKEFOURCC('D', 'X', 'T', '3')) fourcc = 3; else if (fourccRaw == MAKEFOURCC('D', 'X', 'T', '5')) fourcc = 5; else return false; }
    else if (!(bits == 32 && rmask == 0x00ff0000u)) return false;
    int lw = int(ww), lh = int(hh);
    for (DWORD level = 0; level < mips; ++level) {
        const size_t bytes = fourcc ? size_t((lw + 3) / 4) * size_t((lh + 3) / 4) * (fourcc == 1 ? 8 : 16) : size_t(lw) * size_t(lh) * 4;
        if (at + bytes > f.size()) return false;
        if ((lw <= textureSize && lh <= textureSize) || level + 1 == mips) {
            w = lw; h = lh;
            bgra.assign(size_t(w) * size_t(h) * 4, 0);
            if (!fourcc) {
                memcpy(bgra.data(), f.data() + at, bytes);
                if (!(pfFlags & 1)) for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 255;
                if (swapRB) for (size_t i = 0; i < bgra.size(); i += 4) std::swap(bgra[i], bgra[i + 2]);
            } else {
                const int bw = (w + 3) / 4, bh = (h + 3) / 4, step = fourcc == 1 ? 8 : 16;
                unsigned char px[16][4];
                for (int by = 0; by < bh; ++by) for (int bx = 0; bx < bw; ++bx) {
                    DecodeBlock(f.data() + at + size_t(by * bw + bx) * size_t(step), fourcc, px);
                    for (int p = 0; p < 16; ++p) {
                        const int x = bx * 4 + (p & 3), y = by * 4 + p / 4;
                        if (x < w && y < h) memcpy(&bgra[(size_t(y) * size_t(w) + size_t(x)) * 4], px[p], 4);
                    }
                }
            }
            return true;
        }
        at += bytes; lw = (std::max)(1, lw / 2); lh = (std::max)(1, lh / 2);
    }
    return false;
}
// PNG, BMP, JPEG, TIFF: Windows Imaging Component (COM, loaded at run time).
static bool LoadWic(const std::wstring& path, std::vector<unsigned char>& bgra, int& w, int& h) {
    HMODULE ole = LoadLibraryW(L"ole32.dll");
    if (!ole) return false;
    using InitFn = HRESULT(WINAPI*)(LPVOID, DWORD);
    using CreateFn = HRESULT(WINAPI*)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*);
    auto init = reinterpret_cast<InitFn>(GetProcAddress(ole, "CoInitializeEx"));
    auto create = reinterpret_cast<CreateFn>(GetProcAddress(ole, "CoCreateInstance"));
    if (!init || !create) return false;
    init(nullptr, COINIT_MULTITHREADED);
    static const CLSID factoryClass = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
    static const GUID bgraFormat = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0f}};
    IWICImagingFactory* factory = nullptr; IWICBitmapDecoder* decoder = nullptr; IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr; IWICBitmapScaler* scaler = nullptr;
    bool ok = SUCCEEDED(create(factoryClass, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), reinterpret_cast<void**>(&factory))) && factory &&
        SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
        SUCCEEDED(converter->Initialize(frame, bgraFormat, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom));
    UINT uw = 0, uh = 0;
    if (ok) ok = SUCCEEDED(converter->GetSize(&uw, &uh)) && uw && uh;
    IWICBitmapSource* source = converter;
    if (ok && (int(uw) > textureSize || int(uh) > textureSize)) {
        UINT sw = uw, sh = uh;
        while (int(sw) > textureSize || int(sh) > textureSize) { sw = (std::max)(1u, sw / 2); sh = (std::max)(1u, sh / 2); }
        ok = SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(converter, sw, sh, WICBitmapInterpolationModeFant));
        source = scaler; uw = sw; uh = sh;
    }
    if (ok) {
        w = int(uw); h = int(uh);
        bgra.assign(size_t(w) * size_t(h) * 4, 0);
        ok = SUCCEEDED(source->CopyPixels(nullptr, UINT(w) * 4, UINT(bgra.size()), bgra.data()));
    }
    if (scaler) scaler->Release();
    if (converter) converter->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    return ok;
}
static bool DecodeAlbedo(const std::wstring& path, std::vector<unsigned char>& texels, int& w, int& h) {
    std::vector<unsigned char> f;
    bool ok = false;
    std::wstring ext = path.substr(path.find_last_of(L'.') + 1);
    for (wchar_t& c : ext) c = wchar_t(towlower(c));
    if (ext == L"dds") ok = ReadAll(path, f) && LoadDds(f, texels, w, h);
    else ok = LoadWic(path, texels, w, h);
    if (!ok) { texels.clear(); w = h = 0; Log("{\"event\":\"skinned-replace-texture-failed\",\"file\":\"%s\"}\n", Narrow(path).c_str()); }
    return ok;
}
static std::wstring CanonicalPath(const std::wstring& p) {
    if (p.empty()) return L"";
    std::wstring out;
    const DWORD need = GetFullPathNameW(p.c_str(), 0, nullptr, nullptr);
    if (need > 0) {
        out.resize(size_t(need));
        const DWORD got = GetFullPathNameW(p.c_str(), need, &out[0], nullptr);
        if (got > 0 && got < need) out.resize(size_t(got));
        else out = p;
    } else out = p;
    for (wchar_t& c : out) {
        if (c == L'/') c = L'\\';
        c = wchar_t(towlower(c));
    }
    return out;
}
// Some creature morphs ship separate but byte-identical coat PNGs. Hold the
// base read-only through its first WIC decode and comparison. A cached base
// may predate an edit on disk, so it is never a source for this shortcut.
struct MorphPng {
    HANDLE file = INVALID_HANDLE_VALUE;
    MorphPng() = default;
    MorphPng(const MorphPng&) = delete;
    MorphPng& operator=(const MorphPng&) = delete;
    ~MorphPng() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); }
    void Open(const std::wstring& path) {
        if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".png")) return;
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    bool Matches(const std::wstring& path) const {
        if (file == INVALID_HANDLE_VALUE) return false;
        MorphPng other;
        other.Open(path);
        LARGE_INTEGER a = {}, b = {}, start = {};
        if (other.file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &a) || !GetFileSizeEx(other.file, &b) ||
            a.QuadPart <= 0 || a.QuadPart > 8 * 1024 * 1024 || a.QuadPart != b.QuadPart ||
            !SetFilePointerEx(file, start, nullptr, FILE_BEGIN)) return false;
        unsigned char left[8192], right[8192];
        for (DWORD remaining = DWORD(a.QuadPart); remaining; ) {
            const DWORD count = (std::min)(remaining, DWORD(sizeof(left)));
            DWORD n = 0, m = 0;
            if (!ReadFile(file, left, count, &n, nullptr) || n != count ||
                !ReadFile(other.file, right, count, &m, nullptr) || m != count || memcmp(left, right, count)) return false;
            remaining -= count;
        }
        return true;
    }
};
static void LoadTexels(Replacement& rep, MorphPng& base) {
    if (rep.albedo.empty()) return;
    const std::wstring raw = rep.file.substr(0, rep.file.find_last_of(L"\\/") + 1) + rep.albedo;
    const std::wstring canon = CanonicalPath(raw);
    int idx = -1;
    auto it = sharedAlbedoByPath.find(canon);
    if (it != sharedAlbedoByPath.end()) {
        idx = it->second;
    } else {
        idx = int(sharedAlbedos.size());
        SharedAlbedo s;
        s.path = canon;
        for (const MorphTarget& t : rep.morphs) if (!t.albedo.empty()) { base.Open(canon); break; }
        if (DecodeAlbedo(canon, s.texels, s.texW, s.texH)) {
            // Remix's key: XXH3-64 of the uploaded mip 0 (d3d9_common_texture.cpp), A8R8G8B8 rows.
            s.textureKey = XXH3_64bits(s.texels.data(), s.texels.size());
            s.decoded = true;
        }
        sharedAlbedos.push_back(std::move(s));
        sharedAlbedoByPath.emplace(canon, idx);
    }
    rep.sharedAlbedo = idx;
    SharedAlbedo& shared = sharedAlbedos[size_t(idx)];
    bool hasMorphAlbedo = false;
    for (const MorphTarget& t : rep.morphs) if (!t.albedo.empty()) { hasMorphAlbedo = true; break; }
    if (hasMorphAlbedo) ++shared.morphUsers;
    rep.texW = shared.texW;
    rep.texH = shared.texH;
    rep.textureKey = shared.textureKey;
}
// [objects] skinned_morph_texture_steps=N (25 Nov 2026): a morph's albedo is cross-faded in N steps (level L of N:
// texel = round(base + (target - base) * L / N) per 8-bit channel, applied target after target in file order);
// each level set is uploaded once and keeps its own Remix key (logged as skinned-replace-texture-level).
static int morphSteps = 8;
static int creatureBlendLimit = 0;
static bool creatureStatusFx = false;  // [objects] creature_status_fx=1: Invisible Creature (0xFFFEFAaa) & Freeze Creature (0xFFFEF9ff)
static bool creatureScars = false;     // [objects] creature_scars=1: extract combat scars & god tattoo from 2001 skin onto stage 1 (0xFFFEF8nn)
static volatile LONG statusInvisDraws = 0, statusFreezeDraws = 0, statusScarDraws = 0;
static bool IsGiantCreatureOriginal(const std::string& orig) {
    return orig.compare(0, 15, "CreatureMesh/C_") == 0 ||
           orig == "CreatureMesh/A_Tiger2_Base.l3d" || orig == "CreatureMesh/A_Bear_Boned_base.L3D" ||
           orig == "CreatureMesh/A_horse_boned.l3d" || orig == "CreatureMesh/A_Greek_Boned_base.L3D";
}
static bool addressProbe = false;
static LONG blendEvictions = 0;

// Diagnostic only. Count free regions in this 32-bit client, including the
// largest span usable after the allocation-granularity alignment requirement.
static void AddressSample() {
    static LONG last = -1;
    if (!addressProbe || !LogFile || Frames == last || Frames % 12) return;
    last = Frames;
    SYSTEM_INFO sys = {}; GetSystemInfo(&sys);
    const uintptr_t end = reinterpret_cast<uintptr_t>(sys.lpMaximumApplicationAddress);
    const uintptr_t mask = sys.dwAllocationGranularity - 1;
    uintptr_t at = reinterpret_cast<uintptr_t>(sys.lpMinimumApplicationAddress);
    SIZE_T total = 0, largest = 0, surfaces = 0, pixels = 0;
    while (at <= end) {
        MEMORY_BASIC_INFORMATION m = {};
        if (VirtualQuery(reinterpret_cast<void*>(at), &m, sizeof(m)) != sizeof(m)) return;
        const uintptr_t next = reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize;
        if (next <= at) return;
        if (m.State == MEM_FREE) {
            total += next-at;
            const uintptr_t aligned = (at+mask) & ~mask;
            if (aligned >= at && aligned < next) largest = (std::max)(largest, SIZE_T(next-aligned));
        }
        at = next;
    }
    for (const auto& r : reps) for (const auto& kv : r.levelTextures) if (kv.second.surface) {
        ++surfaces;
        pixels += size_t(r.texW)*size_t(r.texH)*4;
    }
    // 18 Dec 2026 (4 GB switch): the same walk split at 2 GB. "free"/"largest" above stay as before
    // (SIZE_T sums of unsigned spans, correct above 2 GB too); the split shows where the free space is.
    const auto split = bw_address_space::Measure();
    Log("{\"event\":\"client-address\",\"frame\":%ld,\"camera\":%ld,\"free\":%zu,\"largest\":%zu,"
        "\"free_low\":%llu,\"free_high\":%llu,\"largest_low\":%llu,\"largest_high\":%llu,"
        "\"surfaces\":%zu,\"pixel_bytes\":%zu,\"limit\":%d,\"evictions\":%ld}\n",
        Frames, bw_capture::CameraFrameNow(), total, largest,
        static_cast<unsigned long long>(split.freeLow), static_cast<unsigned long long>(split.freeHigh),
        static_cast<unsigned long long>(split.largestLow), static_cast<unsigned long long>(split.largestHigh),
        surfaces, pixels, creatureBlendLimit, blendEvictions);
}
#include "CreatureIris.inc"
#include "SkinnedBlendTable.h"
static void LoadMorphTexels(Replacement& rep, const MorphPng& base) {
    for (MorphTarget& t : rep.morphs) {
        if (t.albedo.empty()) continue;
        const std::wstring path = rep.file.substr(0, rep.file.find_last_of(L"\\/") + 1) + t.albedo;
        if (rep.sharedAlbedo >= 0 && size_t(rep.sharedAlbedo) < sharedAlbedos.size()) {
            const SharedAlbedo& source = sharedAlbedos[size_t(rep.sharedAlbedo)];
            if (source.decoded && !source.texels.empty() && base.Matches(path)) {
                // Keep the independent target, level bits and blend order. A
                // later target can blend an earlier colour back to the base.
                t.texels = source.texels;
                t.texW = source.texW;
                t.texH = source.texH;
                continue;
            }
        }
        if (!DecodeAlbedo(path, t.texels, t.texW, t.texH)) continue;
        if (t.texW != rep.texW || t.texH != rep.texH) {
            Log("{\"event\":\"skinned-morph-texture-size\",\"file\":\"%s\",\"size\":[%d,%d],\"base\":[%d,%d]}\n", Narrow(path).c_str(), t.texW, t.texH, rep.texW, rep.texH);
            t.texels.clear(); t.texW = t.texH = 0;
        }
    }
}
static IDirectDrawSurface7* Upload(IDirect3DDevice7* device, const std::vector<unsigned char>& texels, int texW, int texH);
static IDirect3DDevice7* lastUploadDevice = nullptr;
static void CheckUploadDevice(IDirect3DDevice7* device) {
    if (lastUploadDevice && lastUploadDevice != device) {
        Log("{\"event\":\"skinned-replace-device-reset\",\"old_device\":\"%p\",\"new_device\":\"%p\",\"shared_albedos\":%zu,\"reps\":%zu}\n",
            static_cast<void*>(lastUploadDevice), static_cast<void*>(device), sharedAlbedos.size(), reps.size());
        for (SharedAlbedo& s : sharedAlbedos) {
            s.texture = nullptr;
            s.uploaded = false;
            s.device = nullptr;
        }
        for (Replacement& r : reps) {
            r.levelTextures.clear();
            r.texture = nullptr;
            r.textureTried = false;
        }
    }
    lastUploadDevice = device;
}
static IDirectDrawSurface7* Texture(IDirect3DDevice7* device, Replacement& rep) {
    CheckUploadDevice(device);
    if (rep.sharedAlbedo < 0 || size_t(rep.sharedAlbedo) >= sharedAlbedos.size()) {
        rep.textureTried = true;
        return nullptr;
    }
    SharedAlbedo& shared = sharedAlbedos[size_t(rep.sharedAlbedo)];
    if (shared.uploaded && shared.device == device) {
        if (!rep.textureTried) {
            rep.textureTried = true;
            rep.texture = shared.texture;
            if (shared.texture) InterlockedIncrement(&sharedReuses);
        }
        return shared.texture;
    }
    if (rep.textureTried && shared.device == device) return rep.texture;
    rep.textureTried = true;
    if (!shared.decoded) return nullptr;
    if (shared.texels.empty()) {
        if (!DecodeAlbedo(shared.path, shared.texels, shared.texW, shared.texH)) return nullptr;
        rep.texW = shared.texW; rep.texH = shared.texH;
    }
    shared.texture = Upload(device, shared.texels, shared.texW, shared.texH);
    shared.device = device;
    shared.uploaded = true;
    rep.texture = shared.texture;
    if (shared.texture) {
        InterlockedIncrement(&uniqueTexturesUploaded);
        if (shared.morphUsers == 0) {
            const LONG64 freed = LONG64(shared.texels.capacity());
            shared.texels.clear();
            shared.texels.shrink_to_fit();
            InterlockedExchangeAdd64(&bytesFreed, freed);
        }
        Log("{\"event\":\"skinned-replace-texture\",\"file\":\"%s\",\"size\":[%d,%d],\"remix_key\":\"%016llX\"}\n", Narrow(rep.albedo).c_str(), shared.texW, shared.texH,
            static_cast<unsigned long long>(shared.textureKey));
    }
    return shared.texture;
}
// The albedo cross-faded toward the morph targets' albedos at these levels (4 bits per target, file order).
static IDirectDrawSurface7* LevelTexture(IDirect3DDevice7* device, Replacement& rep, std::uint32_t levels, IDirectDrawSurface7* saved) {
    CheckUploadDevice(device);
    if (!levels) return Texture(device, rep);
    // Four selectable creatures use older A_ names. The Hand shares this
    // directory and has a separate lifetime, so avoid a directory-wide match.
    const bool bounded = creatureBlendLimit && (rep.original.compare(0, 15, "CreatureMesh/C_") == 0 ||
        rep.original == "CreatureMesh/A_Tiger2_Base.l3d" || rep.original == "CreatureMesh/A_Bear_Boned_base.L3D" ||
        rep.original == "CreatureMesh/A_horse_boned.l3d" || rep.original == "CreatureMesh/A_Greek_Boned_base.L3D");
    auto it = rep.levelTextures.find(levels);
    // A transient failed upload must not permanently suppress this blend.
    if (bounded && it != rep.levelTextures.end() && !it->second.surface && Frames - it->second.last >= 12) {
        rep.levelTextures.erase(it);
        it = rep.levelTextures.end();
    }
    if (it != rep.levelTextures.end()) {
        if (it->second.surface) it->second.last = Frames;
        return it->second.surface;
    }
    LARGE_INTEGER rebuildStart = {};
    if (addressProbe) QueryPerformanceCounter(&rebuildStart);
    // Only manage surfaces created here on the current device. Shared base
    // albedos have separate ownership. Preserve recent draws even over budget.
    if (bounded) {
        while (rep.levelTextures.size() >= size_t(creatureBlendLimit)) {
            auto oldest = rep.levelTextures.end();
            for (auto j = rep.levelTextures.begin(); j != rep.levelTextures.end(); ++j) {
                if (Frames - j->second.last <= 2 || (saved && j->second.surface == saved)) continue;
                if (oldest == rep.levelTextures.end() || j->second.last < oldest->second.last) oldest = j;
            }
            if (oldest == rep.levelTextures.end()) break;
            IDirectDrawSurface7* expired = oldest->second.surface;
            rep.levelTextures.erase(oldest);
            if (expired) { expired->Release(); ++blendEvictions; }
        }
    }
    auto& entry = rep.levelTextures[levels];
    entry.last = Frames;
    IDirectDrawSurface7*& made = entry.surface;
    if (rep.sharedAlbedo < 0 || size_t(rep.sharedAlbedo) >= sharedAlbedos.size()) return nullptr;
    SharedAlbedo& shared = sharedAlbedos[size_t(rep.sharedAlbedo)];
    if (!shared.decoded) return nullptr;
    if (shared.texels.empty()) {
        if (!DecodeAlbedo(shared.path, shared.texels, shared.texW, shared.texH)) return nullptr;
        rep.texW = shared.texW; rep.texH = shared.texH;
    }
    std::vector<unsigned char> mix = shared.texels;
    for (size_t k = 0; k < rep.morphs.size() && k < 8; ++k) {
        const int level = int((levels >> (4 * k)) & 15u);
        const MorphTarget& t = rep.morphs[k];
        if (!level || t.texels.size() != mix.size()) continue;
        const int n = (std::max)(1, morphSteps);
        if (bounded && n == 8 && level <= 8) {
            creature_blend::MixEight(mix.data(), t.texels.data(), mix.size(), level);
            continue;
        }
        for (size_t i = 0; i < mix.size(); ++i) mix[i] = static_cast<unsigned char>((int(mix[i]) * (n - level) + int(t.texels[i]) * level + n / 2) / n);
    }
    LARGE_INTEGER uploadStart = {};
    if (addressProbe) QueryPerformanceCounter(&uploadStart);
    made = Upload(device, mix, shared.texW, shared.texH);
    if (addressProbe) {
        LARGE_INTEGER done, freq;
        QueryPerformanceCounter(&done); QueryPerformanceFrequency(&freq);
        const double us = 1.e6 / double(freq.QuadPart);
        Log("{\"event\":\"blend-timing\",\"frame\":%ld,\"camera\":%ld,\"model\":\"%s\",\"levels\":%lu,"
            "\"prepare_us\":%.2f,\"upload_us\":%.2f}\n", Frames, bw_capture::CameraFrameNow(), rep.original.c_str(),
            static_cast<unsigned long>(levels), double(uploadStart.QuadPart-rebuildStart.QuadPart)*us,
            double(done.QuadPart-uploadStart.QuadPart)*us);
    }
    if (!made && (bounded || addressProbe))
        Log("{\"event\":\"creature-blend-failed\",\"frame\":%ld,\"levels\":\"%08lx\"}\n", Frames, static_cast<unsigned long>(levels));
    Log("{\"event\":\"skinned-replace-texture-level\",\"file\":\"%s\",\"levels\":\"%08lx\",\"steps\":%d,\"remix_key\":\"%016llX\"}\n", Narrow(rep.file).c_str(),
        static_cast<unsigned long>(levels), morphSteps, static_cast<unsigned long long>(XXH3_64bits(mix.data(), mix.size())));
    return made;
}
static IDirectDrawSurface7* Upload(IDirect3DDevice7* device, const std::vector<unsigned char>& texels, int texW, int texH) {
    IDirect3D7* d3d = nullptr; IDirectDraw7* dd = nullptr;
    if (FAILED(device->GetDirect3D(&d3d)) || !d3d) return nullptr;
    const HRESULT q = d3d->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
    d3d->Release();
    if (FAILED(q) || !dd) return nullptr;
    DDSURFACEDESC2 sd = {}; sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    sd.dwWidth = DWORD(texW); sd.dwHeight = DWORD(texH);
    sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE; sd.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
    sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT); sd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
    sd.ddpfPixelFormat.dwRGBBitCount = 32; sd.ddpfPixelFormat.dwRBitMask = 0x00ff0000; sd.ddpfPixelFormat.dwGBitMask = 0x0000ff00;
    sd.ddpfPixelFormat.dwBBitMask = 0x000000ff; sd.ddpfPixelFormat.dwRGBAlphaBitMask = 0xff000000;
    IDirectDrawSurface7* made = nullptr;
    const HRESULT c = dd->CreateSurface(&sd, &made, nullptr);
    dd->Release();
    if (FAILED(c) || !made) { Log("{\"event\":\"skinned-replace-texture-surface-failed\",\"hr\":\"%08lx\"}\n", static_cast<unsigned long>(c)); return nullptr; }
    DDSURFACEDESC2 ld = {}; ld.dwSize = sizeof(ld);
    if (FAILED(made->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr)) || !ld.lpSurface) { made->Release(); return nullptr; }
    for (int y = 0; y < texH; ++y)
        memcpy(static_cast<unsigned char*>(ld.lpSurface) + size_t(y) * size_t(ld.lPitch), texels.data() + size_t(y) * size_t(texW) * 4, size_t(texW) * 4);
    made->Unlock(nullptr);
    return made;
}

// ---------------------------------------------------------------- loading
// Morph block / .bwsm sidecar: "BWSM", uint32 version 1, uint32 V, uint32 K, uint32 flags, then K times
// {char[16] name, uint32 axis (1 good, 2 evil, 3 fat, 4 thin, 5 strong, 6 weak), char[64] albedo, float V x 3
// position deltas, float V x 3 normal deltas} (the assets side's proposal in tools/buildings/skinned_format.py).
static bool ParseMorphs(const unsigned char* b, size_t size, DWORD V, Replacement& rep) {
    if (size < 20 || memcmp(b, "BWSM", 4) != 0) return false;
    DWORD version = 0, mv = 0, K = 0; memcpy(&version, b + 4, 4); memcpy(&mv, b + 8, 4); memcpy(&K, b + 12, 4);
    if (version != 1 || mv != V || K > 8) return false;
    const size_t each = 84 + size_t(V) * 24;
    if (size != 20 + size_t(K) * each) return false;
    rep.morphs.clear();
    for (DWORD k = 0; k < K; ++k) {
        const unsigned char* m = b + 20 + size_t(k) * each;
        MorphTarget t;
        t.name.assign(reinterpret_cast<const char*>(m), strnlen(reinterpret_cast<const char*>(m), 16));
        memcpy(&t.axis, m + 16, 4);
        t.albedo = Widen(std::string(reinterpret_cast<const char*>(m + 20), strnlen(reinterpret_cast<const char*>(m + 20), 64)));
        t.dP.resize(size_t(V) * 3); t.dN.resize(size_t(V) * 3);
        memcpy(t.dP.data(), m + 84, size_t(V) * 12); memcpy(t.dN.data(), m + 84 + size_t(V) * 12, size_t(V) * 12);
        for (float& f : t.dP) if (!std::isfinite(f)) f = 0.f;
        for (float& f : t.dN) if (!std::isfinite(f)) f = 0.f;
        if (t.axis < 1 || t.axis > 6) return false;
        rep.morphs.push_back(std::move(t));
    }
    return true;
}
static bool LoadHeader(const std::wstring& path, Replacement& rep) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    fseek(f, 0, SEEK_END);
    const long fileLen = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char b[320] = {};
    const size_t got = fileLen >= 320 ? fread(b, 1, 320, f) : 0;
    fclose(f);
    if (got != 320 || memcmp(b, "BWSK", 4) != 0) return false;
    DWORD version = 0, V = 0, I = 0, NB = 0;
    memcpy(&version, &b[4], 4); memcpy(&V, &b[8], 4); memcpy(&I, &b[12], 4); memcpy(&NB, &b[16], 4); memcpy(&rep.flags, &b[20], 4);
    if ((version != 1 && version != 2) || !V || !I || I % 3 || NB == 0 || NB > 255) return false;
    const size_t need = 320 + size_t(NB) * 64 + size_t(V) * (12 + 12 + 8 + 4 + 16) + size_t(I) * 4;
    if (version == 1 ? size_t(fileLen) != need : size_t(fileLen) < need + 20) return false;
    auto str = [&](size_t at) { std::string s(reinterpret_cast<const char*>(&b[at]), 64); return s.substr(0, s.find('\0')); };
    rep.original = str(24);
    memcpy(&rep.submesh, &b[88], 4); memcpy(&rep.primitive, &b[92], 4);
    rep.albedo = Widen(str(104));
    rep.bones = int(NB);
    rep.headerVerts = V;
    rep.headerIndices = I;
    rep.file = path;
    rep.isHero = IsHeroModel(rep.original, rep.file, false);
    rep.isGiant = IsGiantCreatureOriginal(rep.original);
    rep.isChild = rep.original.compare(0, 5, "P_BOY") == 0 || rep.original.compare(0, 6, "P_GIRL") == 0;
    float box[6] = {};
    memcpy(box, &b[296], 24);
    const float dx = box[3] - box[0], dy = box[4] - box[1], dz = box[5] - box[2];
    if (std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dz) && dx > 0.f)
        rep.radius = .5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    return true;
}
static bool LoadFile(const std::wstring& path, Replacement& rep) {
    std::vector<unsigned char> b;
    if (!ReadAll(path, b) || b.size() < 320 || memcmp(b.data(), "BWSK", 4) != 0) return false;
    DWORD version = 0, V = 0, I = 0, NB = 0;
    memcpy(&version, &b[4], 4); memcpy(&V, &b[8], 4); memcpy(&I, &b[12], 4); memcpy(&NB, &b[16], 4); memcpy(&rep.flags, &b[20], 4);
    if ((version != 1 && version != 2) || !V || !I || I % 3 || NB == 0 || NB > 255) return false;
    auto str = [&](size_t at) { std::string s(reinterpret_cast<const char*>(&b[at]), 64); return s.substr(0, s.find('\0')); };
    rep.original = str(24);
    memcpy(&rep.submesh, &b[88], 4); memcpy(&rep.primitive, &b[92], 4);
    rep.albedo = Widen(str(104));
    const size_t need = 320 + size_t(NB) * 64 + size_t(V) * (12 + 12 + 8 + 4 + 16) + size_t(I) * 4;
    // Version 2: a morph block ("BWSM", the same layout as a .bwsm sidecar) follows the indices.
    if (version == 1 ? b.size() != need : (b.size() < need + 20 || !ParseMorphs(b.data() + need, b.size() - need, V, rep))) return false;
    size_t at = 320;
    auto take = [&](auto& vec, size_t count) { vec.resize(count); memcpy(vec.data(), &b[at], count * sizeof(vec[0])); at += count * sizeof(vec[0]); };
    take(rep.invBind, size_t(NB) * 16); take(rep.pos, size_t(V) * 3); take(rep.nrm, size_t(V) * 3); take(rep.uv, size_t(V) * 2);
    take(rep.bid, size_t(V) * 4); take(rep.wt, size_t(V) * 4); take(rep.indices, I);
    rep.bones = int(NB);
    rep.headerVerts = V;
    rep.headerIndices = I;
    rep.batches.clear();
    for (DWORD i : rep.indices) if (i >= V) return false;
    rep.boneUse.assign(NB, 0.f);
    for (size_t k = 0; k < rep.bid.size(); ++k) if (rep.bid[k] < NB) rep.boneUse[rep.bid[k]] += rep.wt[k];
    {
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t i = 0; i + 2 < rep.pos.size(); i += 3)
            for (int j = 0; j < 3; ++j) if (std::isfinite(rep.pos[i + size_t(j)])) { lo[j] = (std::min)(lo[j], rep.pos[i + size_t(j)]); hi[j] = (std::max)(hi[j], rep.pos[i + size_t(j)]); }
        const float d[3] = {hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]};
        rep.radius = d[0] > 0.f ? .5f * std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) : 0.f;
        for (DWORD k = 1; k < NB; ++k) if (rep.boneUse[k] > rep.boneUse[size_t(rep.mainBone)]) rep.mainBone = int(k);
    }
    for (size_t k = 0; k < rep.bid.size(); ++k) if (rep.bid[k] >= NB && rep.wt[k] > 0.f) return false;
    for (float& f : rep.wt) if (!std::isfinite(f) || f < 0.f) f = 0.f;
    // Only the three wild models share this specific 13-bone layout. Never target
    // giant creatures, wolves or the Hand. Keep each mesh level independent.
    if (wildCatContact && NB == 13 && (rep.original == "A_LION_1" || rep.original == "A_TIGER_1" || rep.original == "A_LEOPARD_1")) {
        for (size_t k = 0; k < rep.bid.size(); ++k)
            if (rep.bid[k] >= 9 && rep.bid[k] <= 12 && rep.wt[k] > .6f)
                rep.pawVertices[rep.bid[k] - 9].push_back(DWORD(k / 4));
    }
    // Read-only comparison for the two selectable creatures. Keep these vertices
    // separate from wild_cat_contact, which is a different rig and adjusts lift.
    if ((giantStrideProbe || wolfContact) && NB == 51 && rep.primitive == 1 &&
        (rep.original == "CreatureMesh/C_wolf_base.l3d" || rep.original == "CreatureMesh/C_leopard_base.l3d")) {
        const int pawBones[] = {42,43,46,47};
        std::vector<bool> used(V, false);
        for (DWORD v : rep.indices) if (v < V) used[v] = true;
        for (DWORD v = 0; v < V; ++v) if (used[v]) {
            const size_t first = size_t(v) * 4;
            if (wolfContact && rep.original == "CreatureMesh/C_wolf_base.l3d") {
                float left = 0, right = 0;
                for (size_t k = first; k < first+4; ++k) {
                    if (rep.bid[k] == 42 || rep.bid[k] == 43) left += rep.wt[k];
                    if (rep.bid[k] == 46 || rep.bid[k] == 47) right += rep.wt[k];
                }
                if (left + right > 0.f) rep.wolfFeet.push_back({v, left, right});
            }
            size_t best = first;
            for (size_t k = first+1; k < first+4; ++k) if (rep.wt[k] > rep.wt[best]) best = k;
            for (int j = 0; j < 4; ++j)
                if (rep.bid[best] == pawBones[j]) rep.strideVertices[j].push_back(v);
        }
    }
    // Draw batches of at most 65535 vertices (16-bit indices).
    if (V <= 65535) {
        Batch one; one.idx.reserve(rep.indices.size()); for (DWORD i : rep.indices) one.idx.push_back(WORD(i));
        rep.batches.push_back(std::move(one));
    } else {
        std::unordered_map<DWORD, WORD> local;
        Batch cur;
        for (size_t t = 0; t + 2 < rep.indices.size(); t += 3) {
            if (cur.verts.size() + 3 > 65535) { rep.batches.push_back(std::move(cur)); cur = Batch(); local.clear(); }
            for (int k = 0; k < 3; ++k) {
                const DWORD v = rep.indices[t + size_t(k)];
                auto it = local.find(v);
                if (it == local.end()) { it = local.emplace(v, WORD(cur.verts.size())).first; cur.verts.push_back(v); }
                cur.idx.push_back(it->second);
            }
        }
        if (!cur.idx.empty()) rep.batches.push_back(std::move(cur));
    }
    for (Batch& batch : rep.batches) {
        batch.flipped = batch.idx;
        for (size_t t = 0; t + 2 < batch.flipped.size(); t += 3) std::swap(batch.flipped[t + 1], batch.flipped[t + 2]);
    }
    rep.indices.clear();
    rep.indices.shrink_to_fit();
    rep.file = path;
    if (version == 1) {
        // A sidecar <same name>.bwsm next to the file.
        std::vector<unsigned char> m;
        const std::wstring side = path.substr(0, path.find_last_of(L'.')) + L".bwsm";
        if (ReadAll(side, m) && !ParseMorphs(m.data(), m.size(), V, rep))
            Log("{\"event\":\"skinned-morph-refused\",\"file\":\"%s\"}\n", Narrow(side).c_str());
        // Only the approved Dec 13 selectable leopard has these isolated eye caps.
        // Fingerprint both inputs before using the vertex interval or target index.
        if (leopardEyeTransition && V == 34805 && rep.original == "CreatureMesh/C_leopard_base.l3d" &&
            rep.morphs.size() == 6 && rep.morphs[1].axis == 2 && rep.morphs[1].name == "evil" &&
            Fnv(0xcbf29ce484222325ull, b.data(), b.size()) == 0x277e46e4ec7a740dull &&
            Fnv(0xcbf29ce484222325ull, m.data(), m.size()) == 0x94a5ae917260e0cbull)
            rep.leopardEvil = 1;
    }
    rep.isHero = IsHeroModel(rep.original, rep.file, !rep.morphs.empty());
    rep.isGiant = IsGiantCreatureOriginal(rep.original);
    rep.isChild = rep.original.compare(0, 5, "P_BOY") == 0 || rep.original.compare(0, 6, "P_GIRL") == 0;
    rep.isIntroHead = false;
    for (const auto& f : intro_eyes::fits) if (rep.file.find(f.key) != std::wstring::npos) { rep.isIntroHead = true; break; }
    return true;
}
// [objects] skinned_replace_dir may name a list file (*.txt) instead of a folder: one .bwsk path per line, absolute
// or relative to the list's folder; '#' or ';' start a comment (25 Nov 2026: only approved replacements load).
static void ListFiles(const std::wstring& list, std::vector<std::wstring>& files) {
    std::vector<unsigned char> text;
    if (!ReadAll(list, text)) { Log("{\"event\":\"skinned-replace-list-missing\",\"file\":\"%s\"}\n", Narrow(list).c_str()); return; }
    text.push_back('\n');
    const std::wstring base = list.substr(0, list.find_last_of(L"\\/") + 1);
    std::string line;
    for (unsigned char c : text) {
        if (c != '\n' && c != '\r') { line.push_back(char(c)); continue; }
        const size_t hash = line.find_first_of("#;");
        if (hash != std::string::npos) line.resize(hash);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t lead = 0; while (lead < line.size() && (line[lead] == ' ' || line[lead] == '\t')) ++lead;
        if (lead < line.size()) {
            std::wstring f = Widen(line.substr(lead));
            if (f.size() < 2 || (f[1] != L':' && f[0] != L'\\')) f = base + f;
            files.push_back(f);
        }
        line.clear();
    }
}
static void Loader() {
    const DWORD start = GetTickCount();
    if (!dir.empty()) {
        std::wstring folder = dir;
        if (folder.size() < 2 || (folder[1] != L':' && folder[0] != L'\\')) folder = GameDir() + folder;
        wchar_t fullFolder[MAX_PATH] = {};
        if (GetFullPathNameW(folder.c_str(), MAX_PATH, fullFolder, nullptr) > 0) folder = fullFolder;
        std::wstring lower = folder; for (wchar_t& c : lower) c = wchar_t(towlower(c));
        const bool isList = lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".txt") == 0;
        std::vector<std::wstring> listed;
        if (isList) ListFiles(folder, listed);
        if (!isList && folder.back() != L'\\' && folder.back() != L'/') folder += L'\\';
        // The folder and its immediate subfolders (one per model, as the assets side keeps them).
        std::vector<std::wstring> folders;
        if (!isList) folders.push_back(folder);
        WIN32_FIND_DATAW found = {};
        HANDLE sub = isList ? INVALID_HANDLE_VALUE : FindFirstFileW((folder + L"*").c_str(), &found);
        if (sub != INVALID_HANDLE_VALUE) {
            do {
                if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != L'.') folders.push_back(folder + found.cFileName + L"\\");
            } while (FindNextFileW(sub, &found));
            FindClose(sub);
        }
        for (const std::wstring& f : folders) {
            HANDLE search = FindFirstFileW((f + L"*.bwsk").c_str(), &found);
            if (search == INVALID_HANDLE_VALUE) continue;
            do {
                Replacement rep;
                if (!LoadHeader(f + found.cFileName, rep)) { Log("{\"event\":\"skinned-replace-refused\",\"file\":\"%s\"}\n", Narrow(found.cFileName).c_str()); continue; }
                reps.push_back(std::move(rep));
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
        for (const std::wstring& f : listed) {
            Replacement rep;
            if (!LoadHeader(f, rep)) { Log("{\"event\":\"skinned-replace-refused\",\"file\":\"%s\"}\n", Narrow(f).c_str()); continue; }
            reps.push_back(std::move(rep));
        }
        for (size_t r = 0; r < reps.size(); ++r) {
            RegisterOriginal(int(r));
        }
    }
    if (livingIndex) BuildLivingIndex();
    pack.data.clear(); pack.data.shrink_to_fit();
    pack.names.clear(); pack.names.shrink_to_fit();
    pack.meshes = 0; pack.meshesSize = 0;
    Log("{\"event\":\"skinned-replace-ready\",\"replacements\":%zu,\"living_models\":%zu,\"ms\":%lu}\n", reps.size(), nameByKey.size(), GetTickCount() - start);
    InterlockedExchange(&ready, 1);
}
static bool EnsureLoaded(Replacement& rep) {
    if (rep.bodyLoaded) return true;
    if (rep.bodyFailed) return false;
    const DWORD t0 = GetTickCount();
    if (!LoadFile(rep.file, rep)) {
        rep.bodyFailed = true;
        Log("{\"event\":\"skinned-replace-refused\",\"file\":\"%s\"}\n", Narrow(rep.file).c_str());
        return false;
    }
    std::string name = rep.original;
    for (char& c : name) if (c == '/') c = '\\';
    if (name.find('.') != std::string::npos) {
        std::vector<unsigned char> file;
        if (ReadAll(GameDir() + L"Data\\" + Widen(name), file)) {
            if (file.size() >= 4 && memcmp(file.data(), "L3D0", 4) != 0) {
                for (size_t i = 1; i + 4 <= file.size(); ++i) {
                    if (memcmp(file.data() + i, "L3D0", 4) == 0) {
                        file.erase(file.begin(), file.begin() + static_cast<std::vector<unsigned char>::difference_type>(i));
                        break;
                    }
                }
            }
            FadeAlpha(rep, file);
        }
    }
    {
        MorphPng base;
        LoadTexels(rep, base);
        LoadMorphTexels(rep, base);
    }
    rep.bodyLoaded = true;
    InterlockedIncrement(&lazyLoadedCount);
    if (!rep.fadeAlpha.empty()) {
        size_t below = 0; int lo = 255;
        for (unsigned char a : rep.fadeAlpha) { below += a < 255 ? 1 : 0; lo = (std::min)(lo, int(a)); }
        Log("{\"event\":\"skinned-replace-fade-alpha\",\"file\":\"%s\",\"vertices_below_1\":%zu,\"lowest\":%d}\n", Narrow(rep.file).c_str(), below, lo);
    }
    Log("{\"event\":\"skinned-replace-loaded\",\"file\":\"%s\",\"original\":\"%s\",\"vertices\":%zu,\"triangles\":%zu,\"bones\":%d,\"batches\":%zu,\"original_primitives\":%d,\"level\":\"%c\",\"flags\":%lu,\"albedo\":\"%s\",\"texture\":[%d,%d],\"remix_key\":\"%016llX\",\"lazy_ms\":%lu}\n",
        Narrow(rep.file).c_str(), rep.original.c_str(), rep.pos.size() / 3, size_t(rep.headerIndices) / 3, rep.bones, rep.batches.size(),
        rep.keysRegistered, rep.level ? rep.level : '-', rep.flags, Narrow(rep.albedo).c_str(), rep.texW, rep.texH, static_cast<unsigned long long>(rep.textureKey), GetTickCount() - t0);
    return true;
}

// ---------------------------------------------------------------- workers
namespace pool {
static std::mutex lock;
static std::condition_variable wake, done;
static int started = 0;
static const std::function<void(int, int)>* job = nullptr;
static int jobCount = 0, jobChunk = 1, busy = 0;
static std::atomic<int> next{0}, finished{0};
static unsigned generation = 0;
static DWORD WINAPI Run(LPVOID) {
    unsigned mine = 0;
    for (;;) {
        int n = 0, c = 1; const std::function<void(int, int)>* f = nullptr;
        {
            std::unique_lock<std::mutex> g(lock);
            wake.wait(g, [&] { return generation != mine; });
            mine = generation; f = job; n = jobCount; c = jobChunk;
            if (!f) continue;
            ++busy;
        }
        for (int k; (k = next.fetch_add(1)) * c < n;) {
            (*f)(k * c, (std::min)(n, (k + 1) * c));
            finished.fetch_add(1);
        }
        std::lock_guard<std::mutex> g(lock);
        --busy;
        done.notify_all();
    }
}
static void For(int n, int chunk, const std::function<void(int, int)>& fn) {
    if (threads <= 0 || n < parallelMin) { fn(0, n); return; }
    if (!started) {
        for (int i = 0; i < threads; ++i) { HANDLE h = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr); if (h) { CloseHandle(h); ++started; } }
        if (!started) { threads = 0; fn(0, n); return; }
    }
    const int chunks = (n + chunk - 1) / chunk;
    {
        std::lock_guard<std::mutex> g(lock);
        job = &fn; jobCount = n; jobChunk = chunk; next = 0; finished = 0; ++generation;
    }
    wake.notify_all();
    for (int k; (k = next.fetch_add(1)) * chunk < n;) {
        fn(k * chunk, (std::min)(n, (k + 1) * chunk));
        finished.fetch_add(1);
    }
    std::unique_lock<std::mutex> g(lock);
    done.wait(g, [&] { return finished.load() >= chunks && busy == 0; });
    job = nullptr;
}
} // namespace pool

// ---------------------------------------------------------------- per draw
static PrimInfo* Info(DWORD address, const unsigned char* header) {
    DWORD vc = 0, tc = 0, ta = 0, gc = 0, ga = 0, va = 0;
    memcpy(&vc, header + 0x10, 4); memcpy(&tc, header + 0x18, 4); memcpy(&ta, header + 0x1c, 4); memcpy(&gc, header + 0x20, 4); memcpy(&ga, header + 0x24, 4);
    memcpy(&va, header + 0x14, 4);   // the 32-byte model vertices (ObjectsWhole: xyz +0, uv +12, normal +20)
    vc &= 0xffffu;
    if (!uvKeyOn) va = 0;
    PrimInfo& info = prims[address];
    if (info.key && info.vc == vc && info.tc == tc && info.triAddress == ta && info.groupAddress == ga && info.vertexAddress == va) return &info;
    info = PrimInfo();
    if (!ta || !ga || tc > 21845 || gc > 4096) return nullptr;
    static thread_local std::vector<unsigned char> tris, groups;
    tris.resize(size_t(tc) * 6); groups.resize(size_t(gc) * 4);
    if (!SafeCopy(tris.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(ta)), tris.size()) ||
        !SafeCopy(groups.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(ga)), groups.size())) return nullptr;
    info.vc = vc; info.tc = tc; info.triAddress = ta; info.groupAddress = ga; info.vertexAddress = va;
    info.key = TopologyKey(vc, tc, tris.data(), gc, groups.data());
    const std::uint64_t loose = LooseKey(vc, tc, gc, groups.data());
    info.rep = -1;
    {
        const std::vector<Candidate>* list = nullptr;
        if (auto r = byKey.find(info.key); r != byKey.end()) list = &r->second;
        else if (auto q = byLoose.find(loose); q != byLoose.end()) list = &q->second;
        if (list) {
            DWORD textureObject = 0, textureId = 0xffffffffu;
            memcpy(&textureObject, header + 8, 4);
            if (textureObject) SafeCopy(&textureId, reinterpret_cast<const void*>(static_cast<uintptr_t>(textureObject) + 0x18), 4);
            // [objects] skinned_uv_key: a pack candidate needs the UV key too (read once per mesh: this result is cached).
            bool anyStrict = false;
            for (const Candidate& c : *list) anyStrict = anyStrict || (c.strict && c.uv);
            if (uvKeyOn && anyStrict && va && vc) {
                static thread_local std::vector<unsigned char> verts;
                verts.resize(size_t(vc) * 32);
                if (SafeCopy(verts.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(va)), verts.size())) info.uv = UvKey(verts.data(), vc);
            }
            // [objects] skinned_level_own: first the file made for this very level, then the first listed (old).
            if (levelOwn)
                for (const Candidate& c : *list)
                    if (c.own && c.texture == textureId && (!uvKeyOn || !c.strict || !c.uv || c.uv == info.uv)) { info.rep = c.rep; break; }
            if (info.rep < 0)
                for (const Candidate& c : *list)
                    if (c.texture == textureId && (!uvKeyOn || !c.strict || !c.uv || c.uv == info.uv)) { info.rep = c.rep; break; }
            if (info.rep < 0) for (const Candidate& c : *list) if (!c.strict) { info.rep = c.rep; break; }
            // The old choice too (skinned_level_own_off windows).
            for (const Candidate& c : *list)
                if (c.texture == textureId && (!uvKeyOn || !c.strict || !c.uv || c.uv == info.uv)) { info.repOld = c.rep; break; }
            if (info.repOld < 0) for (const Candidate& c : *list) if (!c.strict) { info.repOld = c.rep; break; }
            // [objects] skinned_lod: the same model's files made for levels 2 and 3, by the same texture and UV checks.
            // Same model: the originals agree but for a trailing _<level digit> (P_BOY_WHITE_1 / _2 / _3; A_PIG_1 for all three).
            auto stem = [](const std::string& s) {
                const size_t us = s.find_last_of('_');
                return us != std::string::npos && us + 2 == s.size() && isdigit(static_cast<unsigned char>(s.back())) ? s.substr(0, us) : s;
            };
            if (info.rep >= 0 && reps[size_t(info.rep)].level)
                for (int k = 0; k < 2; ++k)
                    for (const Candidate& c : *list)
                        if (reps[size_t(c.rep)].level == char('2' + k) && stem(reps[size_t(c.rep)].original) == stem(reps[size_t(info.rep)].original) &&
                            c.texture == textureId && (!uvKeyOn || !c.strict || !c.uv || c.uv == info.uv)) { info.lodRep[k] = c.rep; break; }
        }
    }
    if (auto n = nameByKey.find(info.key); n != nameByKey.end()) info.name = &n->second;
    else if (auto m = nameByLoose.find(loose); m != nameByLoose.end()) info.name = &m->second;
    {
        WORD t[6] = {}; memcpy(t, tris.data(), (std::min)(size_t(12), tris.size()));
        Log("{\"event\":\"skinned-prim\",\"frame\":%ld,\"prim\":\"%08lx\",\"verts\":%lu,\"tris\":%lu,\"groups\":%lu,\"key\":\"%016llx\",\"loose\":\"%016llx\",\"uv\":\"%016llx\",\"rep\":%d,\"lod\":[%d,%d],\"name\":\"%s\",\"tri0\":[%u,%u,%u,%u,%u,%u]}\n",
            Frames, address, vc, tc, gc, static_cast<unsigned long long>(info.key), static_cast<unsigned long long>(loose), static_cast<unsigned long long>(info.uv), info.rep,
            info.lodRep[0], info.lodRep[1], info.name ? info.name->c_str() : "",
            t[0], t[1], t[2], t[3], t[4], t[5]);
        // Header and the texture object it points at (+8): which field tells tribes' look-alike meshes apart.
        DWORD hdr[10] = {}, tex[8] = {};
        memcpy(hdr, header, 0x28);
        if (hdr[2]) SafeCopy(tex, reinterpret_cast<const void*>(static_cast<uintptr_t>(hdr[2])), sizeof(tex));
        Log("{\"event\":\"skinned-prim-header\",\"prim\":\"%08lx\",\"h\":[\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\"],\"tex\":[\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\",\"%08lx\"]}\n",
            address, hdr[0], hdr[1], hdr[2], hdr[3], hdr[4], hdr[5], hdr[6], hdr[7], hdr[8], hdr[9], tex[0], tex[1], tex[2], tex[3], tex[4], tex[5], tex[6], tex[7]);
    }
    return &info;
}
// 4x3 row-vector affine helpers: rows 0-2 rotation/scale, row 3 translation.
static void Mul43(const float* a, const float* b, float* o) {   // o = a then b
    float r[12];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j] + (i == 3 ? b[9 + j] : 0.f);
    memcpy(o, r, sizeof(r));
}
static bool Invert3(const float* a, float* inv) {
    const float det = a[0] * (a[4] * a[8] - a[5] * a[7]) - a[1] * (a[3] * a[8] - a[5] * a[6]) + a[2] * (a[3] * a[7] - a[4] * a[6]);
    if (!std::isfinite(det) || std::abs(det) < 1e-20f) return false;
    const float d = 1.f / det;
    inv[0] = (a[4] * a[8] - a[5] * a[7]) * d; inv[1] = (a[2] * a[7] - a[1] * a[8]) * d; inv[2] = (a[1] * a[5] - a[2] * a[4]) * d;
    inv[3] = (a[5] * a[6] - a[3] * a[8]) * d; inv[4] = (a[0] * a[8] - a[2] * a[6]) * d; inv[5] = (a[2] * a[3] - a[0] * a[5]) * d;
    inv[6] = (a[3] * a[7] - a[4] * a[6]) * d; inv[7] = (a[1] * a[6] - a[0] * a[7]) * d; inv[8] = (a[0] * a[4] - a[1] * a[3]) * d;
    return true;
}
// Creature models (the tiger: 288 and 126 entries; the Hand, villagers and pigs: none) carry a
// blend table at primitive +0x28 (count) / +0x2C (address): 8 bytes {uint16 vertex, uint16
// partner vertex, float weight}. The creature renderer 0x84C3C0 (route 3, which also draws the
// Hand) applies it in 0x84AC20 after the bone transform and before projection, when [0xC392A8]
// is set: in table order, in place, view[v] += (view[partner] - view[v]) * weight (read with
// Ghidra, 23 Nov 2026). Without it the bridge's posed check failed on every creature
// ("objects-skin-mismatch"), so creatures stayed on the screen-space path.
static volatile LONG blendedDraws = 0;
static bool blendsOn = false;
static bool morphsOn = false;   // [objects] skinned_morphs (see Configure)   // [objects] skinned_blends=1: apply the table on the whole route (0 = creatures stay on the screen-space path, old)
static bool BlendTable(DWORD primitive, DWORD& count, DWORD& address) {
    count = address = 0;
    DWORD gate = 0;
    if (!SafeCopy(&gate, reinterpret_cast<const void*>(0x00c392a8), 4) || !gate) return false;
    DWORD pair[2] = {};
    if (!SafeCopy(pair, reinterpret_cast<const void*>(static_cast<uintptr_t>(primitive) + 0x28), 8)) return false;
    count = pair[0]; address = pair[1];
    return skinned_blend::SoundTable(count, address);   // a failed check leaves count = address = 0
}
static void ApplyBlends(DWORD primitive, float* view, DWORD vertexCount) {
    DWORD count = 0, address = 0;
    if (!blendsOn || !BlendTable(primitive, count, address)) return;
    static thread_local std::vector<unsigned char> table;
    table.resize(size_t(count) * 8);
    if (!SafeCopy(table.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(address)), table.size())) return;
    for (DWORD k = 0; k < count; ++k) {
        WORD a = 0, b = 0; float w = 0;
        memcpy(&a, &table[size_t(k) * 8], 2); memcpy(&b, &table[size_t(k) * 8 + 2], 2); memcpy(&w, &table[size_t(k) * 8 + 4], 4);
        if (a >= vertexCount || b >= vertexCount || !std::isfinite(w)) continue;
        float* va = view + size_t(a) * 3; const float* vb = view + size_t(b) * 3;
        for (int j = 0; j < 3; ++j) va[j] += (vb[j] - va[j]) * w;
    }
    InterlockedIncrement(&blendedDraws);
}
// The Hand among route-3 draws: the creature renderer 0x84C3C0 draws the creature too, so the
// Hand-only rules ([objects] hand_clear, hand_fade) must not use the route alone (before 23 Nov
// 2026 hand_clear lifted each creature part on its own, e.g. the tiger's head while it drank).
// Known by the loose topology keys of Data\CreatureMesh\Hand_Boned_*.l3d, read at startup.
static std::vector<std::uint64_t> handKeys;
static std::unordered_map<DWORD, std::pair<DWORD, bool>> handPrims;   // primitive -> (group table, is the Hand)
static void LoadHandKeys() {
    WIN32_FIND_DATAW found = {};
    const std::wstring folder = GameDir() + L"Data\\CreatureMesh\\";
    HANDLE search = FindFirstFileW((folder + L"Hand_Boned_*.l3d").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        std::vector<unsigned char> file;
        if (ReadAll(folder + found.cFileName, file))
            L3dSkinnedKeys(file.data(), file.size(), [&](DWORD, DWORD, DWORD, DWORD, std::uint64_t, std::uint64_t loose, std::uint64_t) { handKeys.push_back(loose); });
        if (handArtAlpha.empty() && !file.empty()) handArtAlpha = ArtAlpha(file);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}
static bool IsHand(DWORD primitive) {
    DWORD h[10] = {};
    if (!SafeCopy(h, reinterpret_cast<const void*>(static_cast<uintptr_t>(primitive)), sizeof(h))) return false;
    const DWORD vc = h[4] & 0xffffu, tc = h[6], gc = h[8], ga = h[9];
    auto it = handPrims.find(primitive);
    if (it != handPrims.end() && it->second.first == ga) return it->second.second;
    bool isHand = false;
    if (gc && gc <= 4096 && ga) {
        std::vector<unsigned char> groups(size_t(gc) * 4);
        if (SafeCopy(groups.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(ga)), groups.size())) {
            const std::uint64_t loose = LooseKey(vc, tc, gc, groups.data());
            isHand = std::find(handKeys.begin(), handKeys.end(), loose) != handKeys.end();
        }
    }
    handPrims[primitive] = {ga, isHand};
    return isHand;
}
// [objects] flip_log=1 (diagnostic, 23 Nov 2026): one line whenever the skinned_mirror vote's set of
// reversed groups changes for an object (model name when the living index knows it), with the votes.
static bool flipLog = false;
static std::unordered_map<std::uint64_t, std::uint64_t> flipMasks;
static volatile LONG flipLines = 0;
static void FlipLog(DWORD primitive, const unsigned char* flip, size_t groups, const int* votes) {
    if (!flipLog) return;
    DWORD object = 0; SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);
    std::uint64_t mask = 0;
    for (size_t g = 0; g < groups && g < 64; ++g) if (flip[g]) mask |= 1ull << g;
    std::uint64_t& last = flipMasks[(std::uint64_t(object) << 32) | primitive];
    if (last == mask + 1) return;
    last = mask + 1;
    if (InterlockedIncrement(&flipLines) > 2000) return;
    auto it = prims.find(primitive);
    std::string v;
    for (size_t g = 0; g < groups && g < 32; ++g) { char one[16]; snprintf(one, sizeof(one), "%s%d", g ? "," : "", votes[g]); v += one; }
    Log("{\"event\":\"skinned-flip\",\"frame\":%ld,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"model\":\"%s\",\"mask\":\"%llx\",\"votes\":[%s]}\n", Frames, object, primitive,
        it != prims.end() && it->second.name ? it->second.name->c_str() : "", static_cast<unsigned long long>(mask), v.c_str());
}
static const char* refusing = "";
static volatile LONG roundedChecks = 0;   // draws kept because the difference was float rounding (refused before 29 Dec 2026)
static int Refuse(const char* why) {
    lastRefusal = why;
    if (InterlockedIncrement(&refusedCount) <= 40) Log("{\"event\":\"skinned-replace-refused-draw\",\"frame\":%ld,\"why\":\"%s\",\"original\":\"%s\"}\n", Frames, why, refusing);
    return 0;
}
// Living things seen drawn (follow targets): LH3D object -> model name, last frame, position.
struct Seen { DWORD vtable = 0, mesh = 0; LONG frame = 0; float pos[3] = {}; const std::string* name = nullptr; };
static SRWLOCK seenLock = SRWLOCK_INIT;
static std::unordered_map<DWORD, Seen> seen;
static void Observe(DWORD object, const PrimInfo& info) {
    if (!object || !info.name) return;
    Seen s;
    float om[12];
    if (!SafeCopy(&s.vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(object)), 4) ||
        !SafeCopy(&s.mesh, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x7c), 4) ||
        !SafeCopy(om, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(om))) return;
    s.frame = Frames; memcpy(s.pos, om + 9, 12); s.name = info.name;
    AcquireSRWLockExclusive(&seenLock);
    seen[object] = s;
    ReleaseSRWLockExclusive(&seenLock);
}
static void LivingCorrelate(LONG frame);

// ---------------------------------------------------------------- the game's morphs (25 Nov 2026, Ghidra)
// Creatures and the Hand are "Morphable" objects (MorphableObject.cpp; vtable 0x8CBEF8, creature subclass
// LH3DCreature 0x8CBECC). The bank (Data\CTR\*.CBN, hh.HBN) names a base model and up to six variants, loaded
// (0x617AE0 -> 0x618360, 0x618720) into mesh slots [M+0xB4+4i]: 0 the working copy that is drawn, 1 the base,
// 2..7 the variants in bank order (tiger: evil, good, thin, fat, weak, strong; the Hand: evil2, good2), names at
// M+0xD4+0x20i. Three weights in [-1,1]: a = [M+0x9C] (alignment: < 0 slot 2, >= 0 slot 3; the creature update
// 0x46C550 sets it every frame from [[thing+0x60]+8]), b = [M+0xA4] (slots 4/5), c = [M+0xAC] (slots 6/7);
// applied copies at +0xA0/+0xA8/+0xB0. 0x618C40 (every frame per Morphable) re-morphs when one moved by 0.03:
// 0x618D10 writes slot 0's bone-space vertices = base + |a|(slot_a - base) + |b|(slot_b - base) + |c|(slot_c -
// base) (normals likewise, renormalised); 0x619100 blends the bone local matrices with a and b; 0x619500
// cross-fades each material texture base -> slot_a by round(255 |a|) (A4R4G4B4). A variant slot that is empty
// leaves its axis at the base. So the game morphs continuously; it never swaps files at thresholds.
//
// The bridge hooks 0x618C40 (first 9 bytes: push esi; mov esi,ecx; fld [esi+0x9C]) to learn each Morphable and the
// primitives of its slot-0 mesh, reads the weights per draw and applies them to a replacement's morph targets;
// [objects] morph_force=A-B:a,b,c;... (diagnostic) writes the weights in those camera frames (x = leave).
namespace morphable {
static bool hooked = false, logOn = false;
static SRWLOCK lock = SRWLOCK_INIT;
struct Info { DWORD mesh = 0; float logged[3] = {9.f, 9.f, 9.f}; bool forced = false; float saved[3] = {}; float own = 0.f; bool coatForced = false; char names[8][32] = {}; };
static std::unordered_map<DWORD, Info> objects;          // Morphable -> what the bridge knows
static std::unordered_map<DWORD, DWORD> byPrim;          // primitive of a slot-0 mesh -> Morphable
struct Force { LONG from = 0, to = 0; float v[3] = {}; bool set[3] = {}; };
static Force forces[32]; static int forceCount = 0;   // 32 windows (27 Nov 2026; was 8)
static volatile LONG updates = 0;
static void Walk(DWORD M, Info& info, DWORD mesh) {
    info.mesh = mesh;
    for (int i = 0; i < 8; ++i) { info.names[i][0] = 0; SafeCopy(info.names[i], reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0xd4 + 0x20 * i), 31); info.names[i][31] = 0; }
    DWORD subs = 0, subArray = 0, primCount = 0;
    if (!SafeCopy(&subs, reinterpret_cast<const void*>(static_cast<uintptr_t>(mesh) + 0xc), 4) || subs > 64 ||
        !SafeCopy(&subArray, reinterpret_cast<const void*>(static_cast<uintptr_t>(mesh) + 0x10), 4)) return;
    for (DWORD k = 0; k < subs; ++k) {
        DWORD sub = 0, count = 0, primArray = 0;
        if (!SafeCopy(&sub, reinterpret_cast<const void*>(static_cast<uintptr_t>(subArray) + 4 * k), 4) || !sub ||
            !SafeCopy(&count, reinterpret_cast<const void*>(static_cast<uintptr_t>(sub) + 4), 4) || count > 64 ||
            !SafeCopy(&primArray, reinterpret_cast<const void*>(static_cast<uintptr_t>(sub) + 8), 4)) continue;
        for (DWORD q = 0; q < count; ++q) {
            DWORD prim = 0;
            if (SafeCopy(&prim, reinterpret_cast<const void*>(static_cast<uintptr_t>(primArray) + 4 * q), 4) && prim) {
                byPrim[prim] = M; ++primCount;
                if (logOn) Log("{\"event\":\"morphable-prim\",\"object\":\"%08lx\",\"submesh\":%lu,\"prim\":\"%08lx\"}\n", M, k, prim);
            }
        }
    }
    DWORD vtable = 0, object = 0; float w[6] = {}, size[2] = {};
    SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(M)), 4);
    SafeCopy(w, reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0x9c), sizeof(w));
    SafeCopy(size, reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0x90), sizeof(size));
    if (vtable == 0x008cbecc) SafeCopy(&object, reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0x482c), 4);
    DWORD slots[8] = {}; SafeCopy(slots, reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0xb4), sizeof(slots));
    Log("{\"event\":\"morphable\",\"frame\":%ld,\"object\":\"%08lx\",\"vtable\":\"%08lx\",\"lh3d\":\"%08lx\",\"mesh\":\"%08lx\",\"prims\":%lu,\"a\":%.3f,\"b\":%.3f,\"c\":%.3f,\"size\":[%.3f,%.3f],"
        "\"slots\":[\"%s\",\"%s\",\"%s\",\"%s\",\"%s\",\"%s\",\"%s\",\"%s\"],\"present\":[%d,%d,%d,%d,%d,%d,%d,%d]}\n",
        Frames, M, vtable, object, mesh, primCount, w[0], w[2], w[4], size[0], size[1], info.names[0], info.names[1], info.names[2], info.names[3], info.names[4], info.names[5], info.names[6], info.names[7],
        slots[0] != 0, slots[1] != 0, slots[2] != 0, slots[3] != 0, slots[4] != 0, slots[5] != 0, slots[6] != 0, slots[7] != 0);
}
extern "C" void __cdecl OnUpdate(DWORD M) {
    InterlockedIncrement(&updates);
    DWORD mesh = 0;
    if (!M || !SafeCopy(&mesh, reinterpret_cast<const void*>(static_cast<uintptr_t>(M) + 0xb4), 4) || !mesh) return;
    AcquireSRWLockExclusive(&lock);
    Info& info = objects[M];
    if (info.mesh != mesh) Walk(M, info, mesh);
    float* w = reinterpret_cast<float*>(static_cast<uintptr_t>(M) + 0x9c);   // a at +0, b at +8, c at +0x10 (stride 2 floats)
    if (forceCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        const Force* f = nullptr;
        for (int k = 0; k < forceCount; ++k) if (camera >= forces[k].from && camera <= forces[k].to) { f = &forces[k]; break; }
        if (f) {
            if (!info.forced) { for (int i = 0; i < 3; ++i) SafeCopy(&info.saved[i], &w[2 * i], 4); info.forced = true; }
            // 29 Dec 2026: the game repaints a hurt creature's skin (0x4864E0) from its own alignment, set again before
            // each of these calls, not from the forced one. The scar overlay would lift that whole coat (white patches
            // on the evil polar bear, runs evilfang-b), so it is left out while the two differ. Diagnostic runs only.
            float now = 0.f;
            if (f->set[0] && SafeCopy(&now, &w[0], 4) && now != f->v[0]) info.own = now;
            info.coatForced = f->set[0] && std::abs(info.own - f->v[0]) > .03f;
            for (int i = 0; i < 3; ++i) if (f->set[i]) { float v = f->v[i]; SIZE_T done = 0; WriteProcessMemory(GetCurrentProcess(), &w[2 * i], &v, 4, &done); }
        } else if (info.forced) {
            for (int i = 0; i < 3; ++i) { SIZE_T done = 0; WriteProcessMemory(GetCurrentProcess(), &w[2 * i], &info.saved[i], 4, &done); }
            info.forced = info.coatForced = false;
        }
    }
    if (logOn) {
        float now[3] = {};
        for (int i = 0; i < 3; ++i) SafeCopy(&now[i], &w[2 * i], 4);
        if (std::abs(now[0] - info.logged[0]) + std::abs(now[1] - info.logged[1]) + std::abs(now[2] - info.logged[2]) > 0.01f) {
            memcpy(info.logged, now, sizeof(now));
            Log("{\"event\":\"morphable-weights\",\"frame\":%ld,\"camera\":%ld,\"object\":\"%08lx\",\"slot2\":\"%s\",\"a\":%.4f,\"b\":%.4f,\"c\":%.4f}\n",
                Frames, bw_capture::CameraFrameNow(), M, info.names[2], now[0], now[1], now[2]);
        }
    }
    ReleaseSRWLockExclusive(&lock);
}
static const DWORD HookAt = 0x00618c40, HookResume = 0x00618c49;
__declspec(naked) static void Hook() {
    __asm {
        pushad
        pushfd
        push ecx
        call OnUpdate
        add esp, 4
        popfd
        popad
        push esi                            // the nine original bytes
        mov esi, ecx
        fld dword ptr [esi + 0x9c]
        push HookResume
        ret
    }
}
static void Install() {
    if (hooked) return;
    static constexpr char expectDigest[] = "c0210dd11c67a855fb32825caf095801924d9cdaee64f70ccf496739524721a9";
    unsigned char have[9] = {};
    if (!SafeCopy(have, reinterpret_cast<const void*>(static_cast<uintptr_t>(HookAt)), 9) || !bw_signature::Matches(have, 9, expectDigest)) {
        Log("{\"event\":\"morphable-hook-refused\",\"bytes\":\"%02x%02x%02x%02x%02x%02x%02x%02x%02x\"}\n", have[0], have[1], have[2], have[3], have[4], have[5], have[6], have[7], have[8]);
        return;
    }
    unsigned char patch[9] = {0xe9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90};
    const DWORD rel = reinterpret_cast<DWORD>(&Hook) - (HookAt + 5);
    memcpy(patch + 1, &rel, 4);
    DWORD old = 0, ignored = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(static_cast<uintptr_t>(HookAt)), 9, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(HookAt)), patch, 9);
    VirtualProtect(reinterpret_cast<void*>(static_cast<uintptr_t>(HookAt)), 9, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(static_cast<uintptr_t>(HookAt)), 9);
    hooked = true;
    Log("{\"event\":\"morphable-hook\",\"at\":\"%08lx\"}\n", HookAt);
}
// The Morphable whose slot-0 mesh holds this primitive, its weights and present variant slots and names.
struct Live { DWORD M = 0; float w[3] = {}; bool coatForced = false; DWORD slots[8] = {}; char names[8][32] = {}; };
static bool Find(DWORD primitive, Live& out) {
    if (!hooked) return false;
    AcquireSRWLockShared(&lock);
    auto it = byPrim.find(primitive);
    bool ok = it != byPrim.end();
    if (ok) {
        out.M = it->second;
        auto o = objects.find(out.M);
        if (o != objects.end()) { memcpy(out.names, o->second.names, sizeof(out.names)); out.coatForced = o->second.coatForced; }
    }
    ReleaseSRWLockShared(&lock);
    if (!ok) return false;
    float raw[5] = {};
    if (!SafeCopy(raw, reinterpret_cast<const void*>(static_cast<uintptr_t>(out.M) + 0x9c), sizeof(raw)) ||
        !SafeCopy(out.slots, reinterpret_cast<const void*>(static_cast<uintptr_t>(out.M) + 0xb4), sizeof(out.slots))) return false;
    out.w[0] = raw[0]; out.w[1] = raw[2]; out.w[2] = raw[4];
    for (float& v : out.w) if (!std::isfinite(v)) v = 0.f; else v = (std::max)(-1.f, (std::min)(1.f, v));
    return true;
}
} // namespace morphable
// Per-target weights for this draw (the game's rule: per axis the slot on the weight's side, if present, at
// |weight|); a target takes the weight when its name is that slot's name suffix ("evil" for "A_tiger2_evil"),
// else by its axis code (good/evil = a, fat/thin = b, strong/weak = c).
static volatile LONG morphDraws = 0, morphRemakes = 0, morphUnmapped = 0;
static double PerfUsPerTick() {
    static double scale = [] {
        LARGE_INTEGER f = {};
        QueryPerformanceFrequency(&f);
        return f.QuadPart > 0 ? 1000000.0 / double(f.QuadPart) : 0.0;
    }();
    return scale;
}
static bool MorphWeights(const Replacement& rep, const morphable::Live& live, float* out) {
    bool any = false;
    for (size_t k = 0; k < rep.morphs.size() && k < 8; ++k) out[k] = 0.f;
    for (int axis = 0; axis < 3; ++axis) {
        const float v = live.w[axis];
        const int slot = 2 + 2 * axis + (v >= 0.f ? 1 : 0);
        if (!live.slots[slot] || std::abs(v) < 1e-5f) continue;
        // Extract lowercase suffix without heap allocations ("A_tiger2_evil" -> "evil").
        const char* raw = live.names[slot];
        const char* us = strrchr(raw, '_');
        const char* start = us ? us + 1 : raw;
        size_t len = strlen(start);
        while (len > 0 && isdigit(static_cast<unsigned char>(start[len - 1]))) --len;
        int pick = -1;
        if (len > 0) {
            for (size_t k = 0; k < rep.morphs.size() && k < 8 && pick < 0; ++k) {
                const std::string& mn = rep.morphs[k].name;
                if (mn.size() == len && _strnicmp(mn.c_str(), start, len) == 0) pick = int(k);
            }
        }
        // Axis codes: 1 good (+a), 2 evil (-a), 3 fat (+b), 4 thin (-b), 5 strong (+c), 6 weak (-c).
        const DWORD code = DWORD(1 + 2 * axis + (v >= 0.f ? 0 : 1));
        for (size_t k = 0; k < rep.morphs.size() && k < 8 && pick < 0; ++k) if (rep.morphs[k].axis == code) pick = int(k);
        if (pick >= 0) { out[pick] = std::abs(v); any = true; }
    }
    return any;
}

// Returns 1 when the draw was taken (replacement drawn, or this primitive skipped because the
// object's replacement was already drawn this frame), 0 to leave it to the original path.
// Set by the caller for draws from an [objects] extra_parents renderer: the shark's 0x859526 hands over its bones in
// world space (launch cutscene-L8: bone translation ~(1319, -0.6, 2000), check-mismatch on every draw), like the
// Hand's renderer, so they take the camera as route 3 does.
static bool worldBones = false;
static int TryDraw(int kind, IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD flags, DWORD primitive, const unsigned char* header,
        const unsigned char* model, const void* tlVertices, HRESULT& result, DWORD knownObject = 0, bool hasKnownObject = false) {
    drawnBoxValid = false;
    if (!InterlockedCompareExchange(&ready, 0, 0)) return 0;
    PrimInfo* info = Info(primitive, header);
    if (!info) return 0;
    DWORD object = knownObject;
    if (!hasKnownObject) SafeCopy(&object, reinterpret_cast<const void*>(0x00ea1ae8), 4);   // set by the object draw 0x80DB30 for every route
    if (livingIndex) {
        Observe(object, *info);
        for (int i = 0; i < livingLogCount; ++i) if (livingLog[i] == Frames) { livingLog[i] = -1; LivingCorrelate(Frames); }
    }
    int ri = info->rep;
    if (levelOffCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < levelOffCount; ++k) if (camera >= levelOffFrom[k] && camera <= levelOffTo[k]) { ri = info->repOld; break; }
    }
    if (ri < 0 || phaseOff) return 0;
    if (offCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < offCount; ++k) if (camera >= offFrom[k] && camera <= offTo[k]) return 0;
    }
    Replacement* repP = &reps[size_t(ri)];
    refusing = repP->original.c_str();
    const int gameRi = ri;   // the file for the level the game draws ([objects] skinned_lod may take a lighter one below)
    const std::uint64_t objectKey = std::uint64_t(object ? object : primitive);
    Instance& gameInst = instances[(objectKey << 8) | std::uint64_t(ri)];
    if (gameInst.frame == Frames && gameInst.rep == ri) { InterlockedIncrement(&skippedPrims); result = S_OK; return 1; }
    if (!EnsureLoaded(*repP)) return Refuse("load-failed");
    LARGE_INTEGER t0 = {};
    if (LogFile) QueryPerformanceCounter(&t0);
    const Replacement& rep0 = *repP;   // bone count and groups: the same for every level's file of a model
    // Bones of this draw, in the game's scaled view space.
    DWORD bones = 0;
    if (!SafeCopy(&bones, reinterpret_cast<const void*>(0x00e9fe48), 4) || !bones) return Refuse("bones");
    static thread_local std::vector<float> G;
    G.resize(size_t(rep0.bones) * 12);
    if (!SafeCopy(G.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(bones)), G.size() * 4)) return Refuse("bones-unreadable");
    if (addressProbe) AddressSample();
    float cameraT[3] = {};   // SkinnedCheck.h: zero unless the bones come in world space
    if (kind == 3 || worldBones) {
        float camera[12];
        if (!SafeCopy(camera, reinterpret_cast<const void*>(0x00ea9e40), sizeof(camera))) return Refuse("camera");
        memcpy(cameraT, camera + 9, sizeof(cameraT));
        for (int b = 0; b < rep0.bones; ++b) Mul43(&G[size_t(b) * 12], camera, &G[size_t(b) * 12]);
    }
    for (float v : G) if (!std::isfinite(v)) return Refuse("bones-not-finite");
    const CachedCamera& cam = CachedCpuCamera();
    const CpuCamera& cpu = cam.cpu;
    if (!cpu.valid) return Refuse("cpu-camera");
    // Check: the bones reproduce the game's own projection of some unclipped original vertices.
    {
        DWORD groupCount = 0, groupAddress = 0;
        memcpy(&groupCount, header + 0x20, 4); memcpy(&groupAddress, header + 0x24, 4);
        DWORD v = 0; int checked = 0;
        bool roundedCheck = false;   // a vertex past the fixed limit but within float rounding
        // Vertices the game blends toward a partner (creatures) are not plain bone transforms.
        // Bulk-copy the blend table in one SEH frame and stamp a generation counter (O(1) clear).
        static thread_local std::vector<DWORD> blendedGen;
        static thread_local DWORD blendedCur = 0;
        static thread_local std::vector<unsigned char> blendRaw;
        bool anyBlended = false;
        {
            DWORD count = 0, address = 0;
            if (!BlendTable(primitive, count, address)) count = 0;   // no usable table: the plain bone check below
            if (count && count <= skinned_blend::kMaxEntries) {
                blendRaw.resize(size_t(count) * 8);
                if (SafeCopy(blendRaw.data(), reinterpret_cast<const void*>(static_cast<uintptr_t>(address)), blendRaw.size())) {
                    if (blendedGen.size() != 65536) blendedGen.assign(65536, 0);
                    if (++blendedCur == 0) { blendedGen.assign(65536, 0); blendedCur = 1; }
                    for (DWORD k = 0; k < count; ++k) {
                        WORD a = 0;
                        memcpy(&a, blendRaw.data() + size_t(k) * 8, 2);
                        blendedGen[a] = blendedCur;
                    }
                    anyBlended = true;
                }
            }
        }
        WORD groupBulk[64 * 2] = {};
        const DWORD bulkG = (std::min)(groupCount, DWORD(64));
        const bool haveBulkG = bulkG > 0 && SafeCopy(groupBulk, reinterpret_cast<const void*>(static_cast<uintptr_t>(groupAddress)), size_t(bulkG) * 4);
        for (DWORD g = 0; g < groupCount && g < 4096 && checked < 4; ++g) {
            WORD group[2] = {};
            if (haveBulkG && g < bulkG) { group[0] = groupBulk[g * 2]; group[1] = groupBulk[g * 2 + 1]; }
            else if (!SafeCopy(group, reinterpret_cast<const void*>(static_cast<uintptr_t>(groupAddress) + 4 * g), 4)) return Refuse("groups");
            DWORD pick = v;
            while (anyBlended && pick < v + group[0] && pick < 65536 && blendedGen[pick] == blendedCur) ++pick;
            if (group[0] && group[1] < rep0.bones && pick < v + group[0]) {
                DWORD code = 1; TLVertex seenV; float q[3];
                if (SafeCopy(&code, reinterpret_cast<const void*>(0x00e3b5e0 + 4 * pick), 4) && !code &&
                    SafeCopy(&seenV, static_cast<const unsigned char*>(tlVertices) + size_t(pick) * 32, sizeof(seenV)) && SafeCopy(q, model + size_t(pick) * 32, 12)) {
                    const float* b = &G[size_t(group[1]) * 12];
                    float o[3];
                    for (int j = 0; j < 3; ++j) o[j] = q[0] * b[j] + q[1] * b[3 + j] + q[2] * b[6 + j] + b[9 + j];
                    if (!(o[2] > 0)) return Refuse("check-behind");
                    if (seenV.x <= .5f || seenV.y <= .5f || seenV.x >= 2 * cpu.halfW - 1.5f || seenV.y >= 2 * cpu.halfH - 1.5f) { v += group[0]; continue; }
                    const float sx = (o[0] / o[2] + 1) * cpu.halfW, sy = cpu.halfH - cpu.halfH * o[1] / o[2];
                    const float offX = std::abs(sx - seenV.x), offY = std::abs(sy - seenV.y);
                    const bool overFixed = offX > .1f || offY > .1f;
                    if (overFixed && offX <= skinned_check::Limit(.1f, cameraT, o[2], cpu.halfW) && offY <= skinned_check::Limit(.1f, cameraT, o[2], cpu.halfH)) {
                        roundedCheck = true;
                    } else if (overFixed) {
                        static volatile LONG detailed = 0;
                        if (InterlockedIncrement(&detailed) <= 12) {
                            DWORD bc = 0, ba = 0, gate = 0; BlendTable(primitive, bc, ba);
                            SafeCopy(&gate, reinterpret_cast<const void*>(0x00c392a8), 4);
                            float camM[12] = {}; SafeCopy(camM, reinterpret_cast<const void*>(0x00ea9e40), sizeof(camM));
                            float e10[12] = {}; SafeCopy(e10, reinterpret_cast<const void*>(0x00ea9e10), sizeof(e10));
                            DWORD pv = 0; SafeCopy(&pv, reinterpret_cast<const void*>(0x00ea9ea0), 4);
                            Log("{\"event\":\"skinned-check-detail\",\"frame\":%ld,\"kind\":%d,\"vertex\":%lu,\"group\":%lu,\"bone\":%u,\"q\":[%.3f,%.3f,%.3f],\"o\":[%.3f,%.3f,%.3f],\"s\":[%.2f,%.2f],\"seen\":[%.2f,%.2f,%.4f],\"blends\":%lu,\"blend_at\":\"%08lx\",\"gate\":%lu,\"ea9ea0\":\"%08lx\",\"bone_m\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f],\"cam_t\":[%.2f,%.2f,%.2f],\"e10_t\":[%.2f,%.2f,%.2f]}\n",
                                Frames, kind, pick, g, unsigned(group[1]), q[0], q[1], q[2], o[0], o[1], o[2], sx, sy, seenV.x, seenV.y, seenV.rhw, bc, ba, gate, pv,
                                b[0], b[1], b[2], b[9], b[10], b[11], camM[9], camM[10], camM[11], e10[9], e10[10], e10[11]);
                        }
                        return Refuse("check-mismatch");
                    }
                    ++checked;
                }
            }
            v += group[0];
        }
        if (roundedCheck) InterlockedIncrement(&roundedChecks);
    }
    const float* v2w = cam.v2w;
    const float* eye = cam.eye;
    // S_b = inverse bind x bone x view-to-world; compute only bone 0 (+ mainBone for LOD) first,
    // then build the full skeleton ONCE for the final chosen LOD replacement.
    auto boneMatrix = [&](const Replacement& r, int b, float* dst) {
        float w[12]; Mul43(&G[size_t(b) * 12], v2w, w);
        const float* ib = &r.invBind[size_t(b) * 16];
        const float ib43[12] = {ib[0], ib[1], ib[2], ib[4], ib[5], ib[6], ib[8], ib[9], ib[10], ib[12], ib[13], ib[14]};
        Mul43(ib43, w, dst);
    };
    float rootBone0[12];
    boneMatrix(rep0, 0, rootBone0);
    float root[3] = {rootBone0[9], rootBone0[10], rootBone0[11]};
    float objPos[3] = {};
    const bool haveObjPos = object && SafeCopy(objPos, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x38), sizeof(objPos)) &&
        std::isfinite(objPos[0]) && std::isfinite(objPos[1]) && std::isfinite(objPos[2]);
    if (haveObjPos && std::abs(objPos[0] - root[0]) + std::abs(objPos[1] - root[1]) + std::abs(objPos[2] - root[2]) < 200.f)
        memcpy(root, objPos, 12);
    const float camD[3] = {root[0] - eye[0], root[1] - eye[1], root[2] - eye[2]};
    const float camDist2 = camD[0] * camD[0] + camD[1] * camD[1] + camD[2] * camD[2];
    if (maxDistance > 0.f && camDist2 > maxDistance * maxDistance) { InterlockedIncrement(&farFallback); return 0; }
    float figureDist = -1.f, figureShare = 1.f;
    bool haveShare = false;
    if (object && rep0.isChild) {
        AcquireSRWLockShared(&childLock);
        const bool known = childObjects.count(DWORD(object)) != 0;
        ReleaseSRWLockShared(&childLock);
        if (!known) { AcquireSRWLockExclusive(&childLock); if (childObjects.size() < 4096) childObjects.insert(DWORD(object)); ReleaseSRWLockExclusive(&childLock); }
    }
    // [objects] skinned_lod: a lighter level's file when the figure is small on screen.
    if (lodOn && rep0.level >= '1' && rep0.level <= '3' && (info->lodRep[0] >= 0 || info->lodRep[1] >= 0)) {
        bool off = false;
        if (lodOffCount) {
            const LONG camera = bw_capture::CameraFrameNow();
            for (int k = 0; k < lodOffCount; ++k) if (camera >= lodOffFrom[k] && camera <= lodOffTo[k]) { off = true; break; }
        }
        if (!off) {
            float mainBoneM[12];
            const float* m3 = rep0.mainBone == 0 ? rootBone0 : (boneMatrix(rep0, rep0.mainBone, mainBoneM), mainBoneM);
            const float det = m3[0] * (m3[4] * m3[8] - m3[5] * m3[7]) - m3[1] * (m3[3] * m3[8] - m3[5] * m3[6]) + m3[2] * (m3[3] * m3[7] - m3[4] * m3[6]);
            const float scale = std::cbrt(std::abs(det));
            const float dist = std::sqrt(camDist2);
            const float share = std::isfinite(scale) && dist > 1e-3f ? rep0.radius * scale * cpu.cotY / dist : 1.f;   // of the screen height
            figureDist = dist; figureShare = share; haveShare = true;
            LodState& st = lodLast[DWORD(objectKey)];
            const int last = Frames - st.frame <= 2 ? st.level : 0;
            const float midT = lodMid * (last == 0 ? 1.f : last >= 2 ? 1.15f : .87f);
            const float farT = lodFar * (last == 0 ? 1.f : last >= 3 ? 1.15f : .87f);
            const int screen = share < farT ? 3 : share < midT ? 2 : 1;
            const int game = rep0.level - '0';
            const int target = (std::max)(game, screen);
            int pick = -1;
            if (target == 3) pick = info->lodRep[1] >= 0 ? info->lodRep[1] : info->lodRep[0];
            else if (target == 2) pick = info->lodRep[0];
            int drawnLevel = game;
            if (pick >= 0 && reps[size_t(pick)].level - '0' > game && EnsureLoaded(reps[size_t(pick)])) {
                InterlockedExchangeAdd(&lodVerticesSaved, LONG(rep0.headerVerts) - LONG(reps[size_t(pick)].headerVerts));
                ri = pick; repP = &reps[size_t(pick)];
                drawnLevel = repP->level - '0';
                InterlockedIncrement(drawnLevel >= 3 ? &lodFarDraws : &lodMidDraws);
            }
            st.level = char(drawnLevel); st.frame = Frames;
            if (object && object == followObjectLod && followLodLast != game * 10 + drawnLevel) {
                followLodLast = game * 10 + drawnLevel;
                Log("{\"event\":\"skinned-lod-follow\",\"frame\":%ld,\"camera\":%ld,\"original\":\"%s\",\"share\":%.4f,\"dist\":%.2f,\"game\":%d,\"drawn\":%d}\n",
                    Frames, bw_capture::CameraFrameNow(), rep0.original.c_str(), share, dist, game, drawnLevel);
            }
            if (LogThisFrame(Frames))
                Log("{\"event\":\"skinned-lod\",\"frame\":%ld,\"original\":\"%s\",\"share\":%.4f,\"dist\":%.1f,\"radius\":%.2f,\"game\":%d,\"drawn\":%d}\n",
                    Frames, rep0.original.c_str(), share, dist, rep0.radius * scale, game, drawnLevel);
        }
    }
    Replacement& rep = *repP;
    Instance& inst = ri == gameRi ? gameInst : instances[(objectKey << 8) | std::uint64_t(ri)];
    if (&inst != &gameInst) { gameInst.frame = Frames; gameInst.rep = gameRi; }
    static thread_local std::vector<float> S;
    S.resize(size_t(rep.bones) * 12);
    if (ri == gameRi) {
        memcpy(&S[0], rootBone0, sizeof(rootBone0));
    } else {
        boneMatrix(rep, 0, &S[0]);
        root[0] = S[9]; root[1] = S[10]; root[2] = S[11];
        if (haveObjPos && std::abs(objPos[0] - root[0]) + std::abs(objPos[1] - root[1]) + std::abs(objPos[2] - root[2]) < 200.f)
            memcpy(root, objPos, 12);
    }
    for (int b = 1; b < rep.bones; ++b) boneMatrix(rep, b, &S[size_t(b) * 12]);
    if (rep.bones > 8 && !intro_eyes::fits.empty()) {
        if (rep.isIntroHead) { float w8[12]; Mul43(&G[8 * 12], v2w, w8); intro_eyes::NoteHead(rep.file, w8, Frames); }
        else intro_eyes::headFit = -1;
    }
    if (DumpNow && rep.bones > 8 && wcsstr(rep.file.c_str(), L"INTRO_nors")) {   // 10 Dec 2026 diagnostic: the intro family's head bone (eye fitting)
        float w8[12]; Mul43(&G[8 * 12], v2w, w8); const float* g = &G[8 * 12];
        Log("{\"event\":\"intro-head\",\"frame\":%ld,\"file\":\"%s\",\"g8\":[%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f],\"w8\":[%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f]}\n",
            Frames, Narrow(rep.file).c_str(), g[0], g[1], g[2], g[3], g[4], g[5], g[6], g[7], g[8], g[9], g[10], g[11],
            w8[0], w8[1], w8[2], w8[3], w8[4], w8[5], w8[6], w8[7], w8[8], w8[9], w8[10], w8[11]);
    }
    // Subtract root translation and compute mirrorVote in one pass over bones.
    // A pose that mirrors the bind pose (the Hand: every bind bone has determinant -1, the game's bones
    // do not) turns the triangles inside out: shading normals (inverse transpose) stay outward but the
    // winding faces in, and Remix shaded the Hand nearly black (s10, s13). Vote by bone weight; the
    // other winding is drawn when most of the weight sits on mirroring bones.
    float mirrorVote = 0.f;
    for (int b = 0; b < rep.bones; ++b) {
        float* m3 = &S[size_t(b) * 12];
        m3[9] -= root[0]; m3[10] -= root[1]; m3[11] -= root[2];
        const float bu = rep.boneUse[size_t(b)];
        if (bu > 0.f) {
            const float det = m3[0] * (m3[4] * m3[8] - m3[5] * m3[7]) - m3[1] * (m3[3] * m3[8] - m3[5] * m3[6]) + m3[2] * (m3[3] * m3[7] - m3[4] * m3[6]);
            mirrorVote += det < 0.f ? bu : -bu;
        }
    }
    auto inWindow = [](const LONG* from, const LONG* to, int count) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < count; ++k) if (camera >= from[k] && camera <= to[k]) return true;
        return false;
    };
    const bool flipNormals = inWindow(flipnFrom, flipnTo, flipnCount);
    const bool mirrorPose = (mirrorVote > 0.f) != inWindow(flipwFrom, flipwTo, flipwCount);
    if (mirrorPose) InterlockedIncrement(&mirroredDraws);
    const size_t V = rep.pos.size() / 3;
    // Morphs: the game's live weights for this object (only remade when they change).
    std::uint32_t textureLevels = 0;
    bool morphChanged = false, coatForced = false;
    if (!rep.morphs.empty() && morphsOn) {
        morphable::Live live;
        float w[8] = {};
        if (morphable::Find(primitive, live)) { MorphWeights(rep, live, w); coatForced = live.coatForced; }
        else InterlockedIncrement(&morphUnmapped);
        InterlockedIncrement(&morphDraws);
        bool same = inst.morphed;
        for (size_t k = 0; k < rep.morphs.size() && k < 8 && same; ++k) same = std::abs(w[k] - inst.morphW[k]) <= 1e-4f;
        if (!same) {
            memcpy(inst.morphW, w, sizeof(w));
            inst.morphed = true;
            morphChanged = true;
            InterlockedIncrement(&morphRemakes);
            inst.mpos = rep.pos; inst.mnrm = rep.nrm;
            const Replacement* rp = &rep; Instance* ip = &inst;
            const std::function<void(int, int)> blend = [=](int begin, int end) {
                for (size_t k = 0; k < rp->morphs.size() && k < 8; ++k) {
                    const float wk = ip->morphW[k];
                    if (wk == 0.f) continue;
                    const float* dp = rp->morphs[k].dP.data(); const float* dn = rp->morphs[k].dN.data();
                    for (int i = begin * 3; i < end * 3; ++i) { ip->mpos[size_t(i)] += wk * dp[i]; ip->mnrm[size_t(i)] += wk * dn[i]; }
                }
            };
            pool::For(int(V), 2048, blend);
            if (rep.leopardEvil >= 0) {
                const float evil = w[rep.leopardEvil];
                if (evil > 0.f && evil < .875f) {
                    // Translate each disconnected cap rigidly inward and back before skinning.
                    // Leave the moving eyes, lids and both authored endpoints untouched.
                    const float t = (std::max)(0.f, (std::min)(1.f, (evil - .6875f) / .1875f));
                    const float inset = 3.f * evil * (1.f - evil) * (1.f - t*t*(3.f - 2.f*t));
                    for (size_t i = 23617; i < 24291; ++i) {
                        inst.mpos[i*3] -= std::copysign(inset, rep.pos[i*3]);
                        inst.mpos[i*3+2] += inset;
                    }
                    if (morphable::logOn)
                        Log("{\"event\":\"leopard-eye-inset\",\"frame\":%ld,\"evil\":%.5f,\"inset\":%.5f}\n",
                            Frames, evil, inset);
                }
            }
            if (LogThisFrame(Frames) || morphable::logOn)
                Log("{\"event\":\"skinned-morph\",\"frame\":%ld,\"file\":\"%s\",\"morphable\":\"%08lx\",\"game\":[%.3f,%.3f,%.3f],\"w\":[%.3f,%.3f,%.3f,%.3f,%.3f,%.3f]}\n",
                    Frames, Narrow(rep.file).c_str(), live.M, live.w[0], live.w[1], live.w[2], w[0], w[1], w[2], w[3], w[4], w[5]);
        }
        for (size_t k = 0; k < rep.morphs.size() && k < 8; ++k) {
            if (rep.morphs[k].texels.empty()) continue;
            const int level = (std::min)(15, int(inst.morphW[k] * float(morphSteps) + 0.5f));
            textureLevels |= std::uint32_t(level) << (4 * k);
        }
    } else if (inst.morphed) { inst.morphed = false; morphChanged = true; }
    // Pose cache & opt-in distance/size update-rate throttling (never applied to heroes: Hand, giant creatures, advisors, intro family).
    const bool heroDraw = rep.isHero || rep0.isHero || kind != 1 || worldBones || foreground::active || interior::Inside() ||
        (object && object == followObjectLod);
    const bool enhancedCache = poseCacheMode == 1 || poseEps > 0.f;
    const bool cacheEnabled = poseCacheMode < 0 ? false : (poseCache || enhancedCache);
    const bool throttlingOn = (midRateDist > 0.f && midRateStride > 1) || (farRateDist > 0.f && farRateStride > 1) ||
        (farStep > 1 && farStepSize > 0.f);
    if (!heroDraw && (throttlingOn || (enhancedCache && poseEpsSize > 0.f))) {
        if (figureDist < 0.f) figureDist = std::sqrt(camDist2);
        if (!haveShare && ((farStep > 1 && farStepSize > 0.f) || (enhancedCache && poseEpsSize > 0.f))) {
            const float* m3 = &S[size_t(rep.mainBone) * 12];
            const float det = m3[0] * (m3[4] * m3[8] - m3[5] * m3[7]) - m3[1] * (m3[3] * m3[8] - m3[5] * m3[6]) + m3[2] * (m3[3] * m3[7] - m3[4] * m3[6]);
            const float scale = std::cbrt(std::abs(det));
            figureShare = std::isfinite(scale) && figureDist > 1e-3f ? rep.radius * scale * cpu.cotY / figureDist : 1.f;
            haveShare = true;
        }
    }
    const bool canReuseVerts = inst.valid && !morphChanged && inst.rep == ri && inst.verts.size() == V * 40 &&
        inst.flippedNormals == flipNormals && inst.mirrored == mirrorPose;
    bool cacheHit = false;
    bool throttled = false;
    if (cacheEnabled && canReuseVerts && inst.rel.size() == S.size()) {
        bool useRelaxed = false;
        float eps = 1e-4f;
        if (!heroDraw && enhancedCache && (poseEpsSize <= 0.f || figureShare < poseEpsSize)) {
            useRelaxed = true;
            eps = poseEps > 0.f ? poseEps : 0.002f;
        }
        cacheHit = true;
        if (useRelaxed) {
            for (int b = 0; b < rep.bones && cacheHit; ++b) {
                if (size_t(b) < rep.boneUse.size() && rep.boneUse[size_t(b)] <= 0.f) continue;
                const size_t base = size_t(b) * 12;
                for (size_t j = 0; j < 12; ++j) {
                    const float cur = S[base + j];
                    if (std::abs(cur - inst.rel[base + j]) > eps * (1.f + std::abs(cur))) { cacheHit = false; break; }
                }
            }
        } else {
            for (size_t k = 0; k < S.size() && cacheHit; ++k)
                cacheHit = std::abs(S[k] - inst.rel[k]) <= 1e-4f * (1.f + std::abs(S[k]));
        }
    }
    if (!cacheHit && !heroDraw && canReuseVerts && throttlingOn) {
        int stride = 1;
        if (farRateDist > 0.f && farRateStride > 1 && figureDist >= farRateDist)
            stride = (std::max)(stride, farRateStride);
        else if (midRateDist > 0.f && midRateStride > 1 && figureDist >= midRateDist)
            stride = (std::max)(stride, midRateStride);
        if (farStep > 1 && farStepSize > 0.f && figureShare < farStepSize)
            stride = (std::max)(stride, farStep);
        if (stride > 1) {
            const std::uint32_t phase = static_cast<std::uint32_t>((objectKey * 2654435761ull) >> 16);
            const bool due = ((static_cast<std::uint32_t>(Frames) + phase) % static_cast<std::uint32_t>(stride)) == 0;
            const LONG age = Frames - inst.skinFrame;
            if (!due && age >= 0 && age < LONG(stride)) throttled = true;
        }
    }
    const bool reuse = cacheHit || throttled;
    double drawSkinUs = 0.0;
    if (cacheHit) {
        inst.skinFrame = Frames;
        InterlockedIncrement(&cachedPoses);
    } else if (throttled) {
        InterlockedIncrement(&throttledPoses);
    } else {
        inst.rel = S; inst.rep = ri; inst.valid = true; inst.flippedNormals = flipNormals; inst.mirrored = mirrorPose; inst.skinFrame = Frames;
        const float normalSign = flipNormals ? -1.f : 1.f;
        inst.verts.resize(V * 40);
        // Per-bone normal matrices: inverse transpose of the 3x3.
        static thread_local std::vector<float> Nm;
        Nm.resize(size_t(rep.bones) * 9);
        for (int b = 0; b < rep.bones; ++b) {
            if (rep.boneUse[size_t(b)] <= 0.f) continue;
            float inv[9];
            float* n = &Nm[size_t(b) * 9];
            if (Invert3(&S[size_t(b) * 12], inv)) { for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) n[i * 3 + j] = inv[j * 3 + i]; }
            else { memset(n, 0, 36); n[0] = n[4] = n[8] = 1.f; }
        }
        DWORD colour = 0xffffffffu;
        if (neutral) colour = 0xff000000u | neutralColour;
        const float* Sp = S.data(); const float* Np = Nm.data();
        unsigned char* out = inst.verts.data();
        const Replacement* rp = &rep;
        const float* basePos = inst.morphed ? inst.mpos.data() : rep.pos.data();
        const float* baseNrm = inst.morphed ? inst.mnrm.data() : rep.nrm.data();
        const std::function<void(int, int)> skin = [=](int begin, int end) {
            for (int i = begin; i < end; ++i) {
                float M[12] = {}, N[9] = {};
                for (int k = 0; k < 4; ++k) {
                    const float w = rp->wt[size_t(i) * 4 + size_t(k)];
                    if (w <= 0.f) continue;
                    const unsigned b = rp->bid[size_t(i) * 4 + size_t(k)];
                    const float* s = Sp + size_t(b) * 12; const float* n = Np + size_t(b) * 9;
                    for (int j = 0; j < 12; ++j) M[j] += w * s[j];
                    for (int j = 0; j < 9; ++j) N[j] += w * n[j];
                }
                const float* p = basePos + size_t(i) * 3; const float* q = baseNrm + size_t(i) * 3;
                float o[8];
                for (int j = 0; j < 3; ++j) o[j] = p[0] * M[j] + p[1] * M[3 + j] + p[2] * M[6 + j] + M[9 + j];
                float nn[3];
                for (int j = 0; j < 3; ++j) nn[j] = q[0] * N[j] + q[1] * N[3 + j] + q[2] * N[6 + j];
                const float l = std::sqrt(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
                for (int j = 0; j < 3; ++j) o[3 + j] = (l > 1e-20f ? nn[j] / l : (j == 1 ? 1.f : 0.f)) * normalSign;
                unsigned char* d = out + size_t(i) * 40;
                memcpy(d, o, 24);
                memcpy(d + 24, &colour, 4);
                const DWORD spec = 0; memcpy(d + 28, &spec, 4);
                memcpy(d + 32, &rp->uv[size_t(i) * 2], 8);
            }
        };
        const bool timeSkin = perf_sections::enabled || LogFile != nullptr;
        LARGE_INTEGER s0 = {}, s1 = {};
        if (timeSkin) QueryPerformanceCounter(&s0);
        pool::For(int(V), 1024, skin);
        if (timeSkin) {
            QueryPerformanceCounter(&s1);
            drawSkinUs = double(s1.QuadPart - s0.QuadPart) * PerfUsPerTick();
            InterlockedExchangeAdd(&skinOnlyMicros, LONG(drawSkinUs));
        }
        inst.hadWristAlpha = false;
        InterlockedExchangeAdd64(&skinnedVertices, LONG64(V));
    }
    if (creatureIris && !foreground::active) NoteIrisOwner(rep, object, root, inst.verts.data(), V, textureLevels, rep.leopardEvil>=0 ? inst.morphW[rep.leopardEvil] : 0.f);
    // Ground: the same lift as the original path (bridge mesh height minus the game's ground under the object).
    float lift = 0.f;
    const bool foregroundNoLift = groundLift && foreground::active && foreground::FitNow();   // [objects] foreground_fit
    if (foregroundNoLift) InterlockedIncrement(&foreground::liftSkipped);
    // Not indoors (the land's ground is not under the figure), not the Hand or the advisors (kind 3, foreground).
    if (groundLift && !foregroundNoLift && kind == 1 && !foreground::active && !interior::Inside()) {
        lift = terrain_mesh::FigureLift(root[0], root[2]);
        if (!std::isfinite(lift) || std::abs(lift) > 5.f) lift = 0.f;
        const float w = terrain_mesh::FloatWeight(root[0], root[1], root[2]);   // [objects] ground_lift_float
        static volatile LONG liftLogs = 0;
        if (terrain_mesh::LiftFloatOn() && std::abs(lift) > .25f && LogFile && InterlockedIncrement(&liftLogs) <= 400 && (liftLogs % 4) == 1)
            Log("{\"event\":\"skinned-lift\",\"frame\":%ld,\"camera_frame\":%ld,\"file\":\"%s\",\"root\":[%.2f,%.2f,%.2f],\"game\":%.2f,\"drawn\":%.2f,\"lift\":%.2f,\"weight\":%.2f,\"fg\":%d}\n",
                Frames, bw_capture::CameraFrameNow(), Narrow(rep.file.substr(rep.file.find_last_of(L"\\/") + 1)).c_str(), root[0], root[1], root[2],
                terrain_mesh::GameHeight(root[0], root[2]), terrain_mesh::DrawnHeight(root[0], root[2]), lift, w, foreground::active ? 1 : 0);
        lift *= w;
    }
    // [objects] wild_cat_contact=1. Seat rounded pads when the lowest paw is
    // within .01 world units of the ground or above it. Measure at each foot, including on sloped ground.
    // Leave silhouettes, individual lifted legs, the game pose and hit tests alone.
    if (wildCatContact && kind == 1 && !rep.pawVertices[0].empty() && !foreground::active && !interior::Inside()) {
        const float floorAtRoot = terrain_mesh::DrawnHeight(root[0], root[2]);
        if (std::isfinite(floorAtRoot) && floorAtRoot > sea_surface::level + .25f &&
            std::abs(root[1] + lift - floorAtRoot) < .25f) {
            float gap = 1e30f;
            bool valid = true;
            for (const auto& paw : rep.pawVertices) {
                float foot[3] = {0.f, 1e30f, 0.f};
                for (DWORD i : paw) {
                    float q[3]; memcpy(q, inst.verts.data() + size_t(i) * 40, sizeof(q));
                    if (q[1] < foot[1]) memcpy(foot, q, sizeof(q));
                }
                if (foot[1] == 1e30f || !std::isfinite(foot[0]) || !std::isfinite(foot[2])) { valid = false; break; }
                const float h = terrain_mesh::DrawnHeight(root[0] + foot[0], root[2] + foot[2]);
                if (!std::isfinite(h) || h <= sea_surface::level + .25f) { valid = false; break; }
                gap = (std::min)(gap, root[1] + lift + foot[1] - h);
            }
            if (valid) {
                // Bound the correction and taper it out as the entire pose leaves
                // the ground so airborne running frames keep their original height.
                const float t = (std::max)(0.f, (std::min)(1.f, (gap - .09f) / .11f));
                // With a tangent-only contact, shadow filtering and terrain interpolation
                // still expose a narrow line beneath the pad at close range.
                const float drop = (std::max)(0.f, (std::min)(gap + .01f, .10f)) * (1.f - t*t*(3.f - 2.f*t));
                lift -= drop;
                if (HeightLogNow())
                    Log("{\"event\":\"wild-cat-contact\",\"camera\":%ld,\"object\":\"%08lx\",\"model\":\"%s\",\"gap\":%.5f,\"drop\":%.5f}\n",
                        bw_capture::CameraFrameNow(), object, rep.original.c_str(), gap, drop);
            }
        }
    }
    if (rep0.bones > 8 && intro_eyes::headFit >= 0 && intro_eyes::headFrame == Frames) intro_eyes::headLift = lift;   // the fitted intro eyes move with it
    if (kind == 3 && handClear > 0.f && IsHand(primitive)) {
        float worst = 1e30f;
        for (size_t i = 0; i < V; i += 7) {
            float q[3]; memcpy(q, inst.verts.data() + i * 40, 12);
            const float g = terrain_mesh::DrawnHeight(q[0] + root[0], q[2] + root[2]);
            if (std::isfinite(g)) worst = (std::min)(worst, q[1] + root[1] + lift - g);
        }
        if (worst < handClear && worst > -50.f) lift += handClear - worst;
    }
    D3DMATRIX world = {};
    world._11 = world._22 = world._33 = world._44 = 1.f;
    world._41 = root[0]; world._42 = root[1] + lift; world._43 = root[2];
    // [objects] foreground_buried (RenderBridge.cpp namespace foreground): a kind-3 foreground draw placed under the floor.
    bool buried = false;
    if (kind == 3 && !foreground::hand && foreground::active && foreground::scale > 0.f && foreground::depthMax > 0.f && !interior::Inside()) {
        float low = 1e30f;
        for (size_t i = 0; i < V; i += 7) { float q[3]; memcpy(q, inst.verts.data() + i * 40, 12); low = (std::min)(low, q[1]); }
        float floorY = sea_surface::level;
#ifdef BW_LABEL_TRACE
        const float g = terrain_mesh::DrawnHeight(root[0], root[2]);
        if (std::isfinite(g)) floorY = (std::max)(floorY, g);
#endif
        buried = low + world._42 < floorY;
    }
    if (foreground::active && foreground::scale > 0.f && (!interior::Inside() || foregroundInsideSkinned) && (kind != 3 || foreground::hand || buried)) {
        if (foreground::floorMargin > 0.f)   // [objects] foreground_floor
            for (size_t i = 0; i < V; i += 8) {
                float q[3]; memcpy(q, inst.verts.data() + i * 40, 12);
                foreground::Note(q[0] + world._41, q[1] + world._42, q[2] + world._43, eye);
            }
        float s = foreground::floorMargin > 0.f ? foreground::Scale() : foreground::FitScale(eye, inst.verts.data(), V, 40, &world._11);
        if (buried) s = foreground::DepthCap(s, eye, inst.verts.data(), V, 40, &world._11);
        world._11 = world._22 = world._33 = s;
        world._41 = world._41 * s + (1.f - s) * eye[0]; world._42 = world._42 * s + (1.f - s) * eye[1]; world._43 = world._43 * s + (1.f - s) * eye[2];
    }
    // [interior] figure_lights (18 Dec 2026): the world box of the replacement as drawn, for ObjectsWhole.inc. The
    // figure box there is gathered after this draw returns, so since the advisors' sculpts (9 Dec) no figure was seen
    // indoors and their camera-side light was never placed (interior-real-light "figures":0).
    drawnBoxValid = false;
    if (interior::Inside() && V) {
        for (int j = 0; j < 3; ++j) { drawnBox[j] = 1e30f; drawnBox[3 + j] = -1e30f; }
        const size_t step = V > 512 ? V / 256 : 1;
        const float sc[3] = {world._11, world._22, world._33}, tr[3] = {world._41, world._42, world._43};
        for (size_t i = 0; i < V; i += step) {
            float q[3]; memcpy(q, inst.verts.data() + i * 40, 12);
            for (int j = 0; j < 3; ++j) {
                const float r = q[j] * sc[j] + tr[j];
                drawnBox[j] = (std::min)(drawnBox[j], r); drawnBox[3 + j] = (std::max)(drawnBox[3 + j], r);
            }
        }
        drawnBoxValid = true;
    }
    if (rep.isGiant) NoteStrandOwner(object, (objectKey << 8) | std::uint64_t(ri), root, lift, world._11, eye, inst.verts.data(), (std::min)(V, inst.verts.size() / 40), kind);   // [objects] strand_fix
    // Submit.
    const bool wrist = kind == 3 && !rep.fadeAlpha.empty() && WristFadeNow() && IsHand(primitive);
    const bool fade = !wrist && (rep.flags & 1u) != 0;   // FLAG_ALPHA_FADE: opaque where alpha >= 0.5, blended below
    const bool isGiant = !wrist && rep.isGiant;
    const bool setStages = ownStates && !inWindow(statesOffFrom, statesOffTo, statesOffCount);
    const bool logStages = LogFile != nullptr && (Frames - rep.statesLoggedAt >= 600);
    const bool needStage1Op = setStages || logStages || (isGiant && creatureStatusFx);
    D3DMATRIX savedWorld, savedView, savedProjection; DWORD savedLighting = 0, blendWas = 0, testWas = 0, refWas = 0, funcWas = 0, zwWas = 0;
    IDirectDrawSurface7* textureWas = nullptr;
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) || FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) || FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting)))
        return Refuse("device-query");
    // Opt-in wolf sole trial. Apply each foot's own skin weights to a bounded
    // vertical translation. Save the exact Y values for pose-cache reuse.
    static thread_local std::vector<float> wolfSavedY;
    bool wolfAdjusted = false;
    if (!rep.wolfFeet.empty() && !foreground::active && !interior::Inside()) {
        const float floorY = terrain_mesh::DrawnHeight(world._41, world._43);
        if (std::isfinite(floorY) && floorY > sea_surface::level + .25f && std::abs(world._42-floorY) < .25f) {
            float shift[2] = {}, before[2] = {}, ground[2] = {};
            for (int foot = 0; foot < 2; ++foot) {
                float low[3] = {0,1.e30f,0};
                for (int j = foot*2; j < foot*2+2; ++j) for (DWORD v : rep.strideVertices[j]) {
                    float q[3]; memcpy(q, inst.verts.data()+size_t(v)*40, sizeof(q));
                    if (q[1] < low[1]) memcpy(low, q, sizeof(q));
                }
                before[foot] = low[1]+world._42;
                const float h = terrain_mesh::DrawnHeight(world._41+low[0], world._43+low[2]);
                ground[foot] = std::isfinite(h) ? h : -1.e10f;
                if (!std::isfinite(h) || h <= sea_surface::level+.25f) continue;
                // Slopes alone must never drive a lift. Limit by both the root
                // plane and the local terrain, leaving most of the depth intact.
                const float depth = (std::min)(h-world._42, 0.f)-low[1];
                if (depth > 0.f) shift[foot] = (std::min)(.08f, depth*.4f);
            }
            if (shift[0] > 0.f || shift[1] > 0.f) {
                wolfSavedY.resize(rep.wolfFeet.size());
                for (size_t j = 0; j < rep.wolfFeet.size(); ++j) {
                    const auto& f = rep.wolfFeet[j];
                    unsigned char* p = inst.verts.data()+size_t(f.vertex)*40+4;
                    memcpy(&wolfSavedY[j], p, 4);
                    const float y = wolfSavedY[j]+f.left*shift[0]+f.right*shift[1];
                    memcpy(p, &y, 4);
                }
                wolfAdjusted = true;
            }
            if (giantStrideProbe && LogFile)
                Log("{\"event\":\"wolf-contact\",\"frame\":%ld,\"camera\":%ld,\"kind\":%d,\"shift\":[%.6f,%.6f],"
                    "\"before\":[%.6f,%.6f],\"ground\":[%.6f,%.6f]}\n",
                    Frames, bw_capture::CameraFrameNow(), kind, shift[0], shift[1], before[0], before[1], ground[0], ground[1]);
        }
    }
    device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &blendWas);
    device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &testWas);
    if (fade) { device->GetRenderState(D3DRENDERSTATE_ALPHAREF, &refWas); device->GetRenderState(D3DRENDERSTATE_ALPHAFUNC, &funcWas); }
    device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &zwWas);
    device->GetTexture(0, &textureWas);
    D3DMATRIX view = cam.view, projection = cam.projection;
    const bool worldChanged = memcmp(&savedWorld, &world, sizeof(world)) != 0;
    const bool viewChanged = memcmp(&savedView, &view, sizeof(view)) != 0;
    const bool projChanged = memcmp(&savedProjection, &projection, sizeof(projection)) != 0;
    const bool lightChanged = savedLighting != FALSE;
    if (worldChanged) device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
    if (viewChanged) device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    if (projChanged) reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
    if (lightChanged) device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    perf_sections::slowTag = rep.original.c_str();
    bool texChanged = false;
    {
        // A file's first draw (its albedo uploaded here) is logged with the time it took ([perf] slow_draw_ms > 0).
        const bool first = !rep.textureTried && perf_sections::slowDrawMs > 0;
        LARGE_INTEGER u0 = {};
        if (first) QueryPerformanceCounter(&u0);
        if (IDirectDrawSurface7* t = LevelTexture(device, rep, textureLevels, textureWas)) {
            if (t != textureWas) { device->SetTexture(0, t); texChanged = true; }
        }
        if (first) {
            LARGE_INTEGER u1 = {}; QueryPerformanceCounter(&u1);
            Log("{\"event\":\"skinned-replace-first\",\"frame\":%ld,\"camera\":%ld,\"file\":\"%s\",\"vertices\":%zu,\"texture_ms\":%.1f}\n", Frames, bw_capture::CameraFrameNow(),
                Narrow(rep.file.substr(rep.file.find_last_of(L"\\/") + 1)).c_str(), V, double(u1.QuadPart - u0.QuadPart) * PerfUsPerTick() * 0.001);
        }
    }
    bool blendChanged = false, zwChanged = false, testChanged = false, refChanged = false, funcChanged = false;
    if (blendWas != FALSE) { device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE); blendChanged = true; }
    if (zwWas != TRUE) { device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE); zwChanged = true; }
    // [objects] hand_wrist_fade: one blended pass, opacity = the original art's alpha per vertex (FadeAlpha).
    if (!rep.fadeAlpha.empty() && rep.fadeAlpha.size() == V) {
        if (wrist) {
            const bool haveZone = rep.fadeZone.size() == V;
            for (size_t i = 0; i < V; ++i) {
                unsigned char a = rep.fadeAlpha[i];
                if (haveZone && rep.fadeZone[i]) {
                    const float* q = reinterpret_cast<const float*>(inst.verts.data() + i * 40);
                    const float p[3] = {q[0] * world._11 + world._41, q[1] * world._22 + world._42, q[2] * world._33 + world._43};
                    a = FacingAlpha(a, p, q + 3, eye);
                }
                inst.verts[i * 40 + 27] = a;
            }
            inst.hadWristAlpha = true;
        } else if (inst.hadWristAlpha) {
            for (size_t i = 0; i < V; ++i) inst.verts[i * 40 + 27] = 0xff;
            inst.hadWristAlpha = false;
        }
    }
    // [objects] skinned_replace_states: query only the 8 stage states actually checked (12 only when logging every 600 frames)
    // and only Set/Restore states that actually differ from the target.
    static const D3DTEXTURESTAGESTATETYPE stageKeys[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2};
    DWORD stageWas[2][6] = {};
    if (setStages || logStages) {
        for (int k = 0; k < 6; ++k) device->GetTextureStageState(0, stageKeys[k], &stageWas[0][k]);
        device->GetTextureStageState(1, D3DTSS_COLOROP, &stageWas[1][0]);
        device->GetTextureStageState(1, D3DTSS_ALPHAOP, &stageWas[1][3]);
        if (logStages) {
            device->GetTextureStageState(1, D3DTSS_COLORARG1, &stageWas[1][1]);
            device->GetTextureStageState(1, D3DTSS_COLORARG2, &stageWas[1][2]);
            device->GetTextureStageState(1, D3DTSS_ALPHAARG1, &stageWas[1][4]);
            device->GetTextureStageState(1, D3DTSS_ALPHAARG2, &stageWas[1][5]);
            rep.statesLoggedAt = Frames;
            DWORD factor = 0, src = 0, dst = 0; device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &factor);
            device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &src); device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dst);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"skinned-replace-states\",\"frame\":%ld,\"file\":\"%s\",\"stage0\":[%lu,%lu,%lu,%lu,%lu,%lu],\"stage1\":[%lu,%lu,%lu,%lu,%lu,%lu],\"tfactor\":\"%08lx\",\"blend\":[%lu,%lu]}\n",
                Frames, Narrow(rep.file).c_str(), stageWas[0][0], stageWas[0][1], stageWas[0][2], stageWas[0][3], stageWas[0][4], stageWas[0][5],
                stageWas[1][0], stageWas[1][1], stageWas[1][2], stageWas[1][3], stageWas[1][4], stageWas[1][5], factor, src, dst);
            ReleaseSRWLockExclusive(&LogLock);
        }
    } else if (needStage1Op) {
        device->GetTextureStageState(1, D3DTSS_COLOROP, &stageWas[1][0]);
    }
    DWORD stageChangedMask = 0;
    if (setStages) {
        static const DWORD want0[6] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE};
        for (int k = 0; k < 6; ++k) {
            if (stageWas[0][k] != want0[k]) { device->SetTextureStageState(0, stageKeys[k], want0[k]); stageChangedMask |= (1u << k); }
        }
        if (stageWas[1][0] != D3DTOP_DISABLE) { device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE); stageChangedMask |= (1u << 6); }
        if (stageWas[1][3] != D3DTOP_DISABLE) { device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE); stageChangedMask |= (1u << 7); }
    }
    WristStates wristStates;
    if (wrist) wristStates.Set(device);
    if (wrist) {
    } else if (fade) {
        if (testWas != TRUE) { device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, TRUE); testChanged = true; }
        if (refWas != 0x80u) { device->SetRenderState(D3DRENDERSTATE_ALPHAREF, 0x80u); refChanged = true; }
        if (funcWas != D3DCMP_GREATEREQUAL) { device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_GREATEREQUAL); funcChanged = true; }
    } else if (testWas != FALSE) {
        device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE); testChanged = true;
    }
    const DWORD fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
    static thread_local std::vector<unsigned char> gather;
    auto drawAll = [&]() {
        HRESULT r = S_OK;
        for (Batch& batch : rep.batches) {
            void* data = inst.verts.data(); DWORD n = DWORD(V);
            if (!batch.verts.empty()) {
                gather.resize(batch.verts.size() * 40);
                for (size_t k = 0; k < batch.verts.size(); ++k) memcpy(&gather[k * 40], &inst.verts[size_t(batch.verts[k]) * 40], 40);
                data = gather.data(); n = DWORD(batch.verts.size());
            }
            std::vector<WORD>& idx = mirrorPose ? batch.flipped : batch.idx;
            const HRESULT one = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, type, fvf, data, n, idx.data(), DWORD(idx.size()), flags);
            if (FAILED(one)) r = one;
        }
        return r;
    };
    // [objects] creature_status_fx & creature_scars: Invisible (0xFFFEFAaa), Freeze (0xFFFEF9ff), Scars/Tattoo (0xFFFEF8nn).
    DWORD fxTfWas = 0, fxSrcWas = 0, fxDstWas = 0; bool fxChangedTf = false, fxChangedBlend = false;
    IDirectDrawSurface7* fxTex1Was = nullptr; bool fxBoundTex1 = false; DWORD fxTci1Was = 0;
    if (isGiant && (creatureStatusFx || creatureScars)) {
        device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &fxTfWas);
        device->GetTexture(1, &fxTex1Was);
        bool handledFx = false;
        if (creatureStatusFx && blendWas != 0) {
            DWORD objCol = 0xffffffffu; SafeCopy(&objCol, reinterpret_cast<const void*>(0x00c37d8c), 4);
            const DWORD a = (objCol >> 24) & 0xffu;
            if (a >= 1u && a <= 235u) {
                device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &fxSrcWas); device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &fxDstWas);
                device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE); blendChanged = true;
                device->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA);
                device->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA);
                device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE); zwChanged = true;
                device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEFA00u | a);
                fxChangedBlend = true; fxChangedTf = true; handledFx = true;
                InterlockedIncrement(&statusInvisDraws);
            }
        }
        if (!handledFx && creatureStatusFx && stageWas[1][0] != D3DTOP_DISABLE && fxTex1Was != nullptr) {
            device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEF9E0u);
            fxChangedTf = true; handledFx = true;
            InterlockedIncrement(&statusFreezeDraws);
        }
        if (!handledFx && creatureScars && !coatForced && textureWas != nullptr) {
            if (IDirectDrawSurface7* ov = UpdateScarOverlay(device, rep, textureWas, inst.morphW, rep.morphs.size())) {
                const DWORD figByte = (fxTfWas & 0xFFFFFF00u) == 0xFFFEFB00u ? (fxTfWas & 0xFFu) : 0u;
                if (!logStages) {
                    if (!setStages) {
                        if (!needStage1Op) device->GetTextureStageState(1, D3DTSS_COLOROP, &stageWas[1][0]);
                        device->GetTextureStageState(1, D3DTSS_ALPHAOP, &stageWas[1][3]);
                    }
                    device->GetTextureStageState(1, D3DTSS_COLORARG1, &stageWas[1][1]);
                    device->GetTextureStageState(1, D3DTSS_COLORARG2, &stageWas[1][2]);
                    device->GetTextureStageState(1, D3DTSS_ALPHAARG1, &stageWas[1][4]);
                }
                device->SetTexture(1, ov); fxBoundTex1 = true;
                device->GetTextureStageState(1, D3DTSS_TEXCOORDINDEX, &fxTci1Was);
                device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_MODULATE);
                device->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                device->SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
                device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                device->SetTextureStageState(1, D3DTSS_ALPHAARG1, D3DTA_CURRENT);
                device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
                device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFEF800u | figByte);
                fxChangedTf = true;
                InterlockedIncrement(&statusScarDraws);
            }
        }
    }
    result = drawAll();
    if (fxBoundTex1) {
        device->SetTexture(1, fxTex1Was);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, fxTci1Was);
        device->SetTextureStageState(1, D3DTSS_COLORARG1, stageWas[1][1]);
        device->SetTextureStageState(1, D3DTSS_COLORARG2, stageWas[1][2]);
        device->SetTextureStageState(1, D3DTSS_ALPHAARG1, stageWas[1][4]);
        if (setStages) stageChangedMask |= (1u << 6) | (1u << 7);
        else {
            device->SetTextureStageState(1, D3DTSS_COLOROP, stageWas[1][0]);
            device->SetTextureStageState(1, D3DTSS_ALPHAOP, stageWas[1][3]);
        }
    }
    if (fxTex1Was) fxTex1Was->Release();
    if (fxChangedTf) device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, fxTfWas);
    if (fxChangedBlend) { device->SetRenderState(D3DRENDERSTATE_SRCBLEND, fxSrcWas); device->SetRenderState(D3DRENDERSTATE_DESTBLEND, fxDstWas); }
    DWORD srcWas = 0, dstWas = 0;
    const bool fadeNow = fade && fadePass && !inWindow(fadeOffFrom, fadeOffTo, fadeOffCount);
    if (fadeNow) {
        device->GetRenderState(D3DRENDERSTATE_SRCBLEND, &srcWas); device->GetRenderState(D3DRENDERSTATE_DESTBLEND, &dstWas);
        // The inherited blend factors, logged when they change (at most 200 lines).
        static DWORD lastPair = 0xffffffffu; static LONG pairLines = 0;
        const DWORD pair = (srcWas << 16) | (dstWas & 0xffffu);
        if (pair != lastPair && pairLines < 200 && LogFile) {
            lastPair = pair; ++pairLines;
            Log("{\"event\":\"skinned-fade-blend\",\"frame\":%ld,\"camera\":%ld,\"inherited\":[%lu,%lu],\"own\":%d}\n", Frames, bw_capture::CameraFrameNow(),
                srcWas, dstWas, fadeBlend ? 1 : 0);
        }
        if (fadeBlend) { device->SetRenderState(D3DRENDERSTATE_SRCBLEND, D3DBLEND_SRCALPHA); device->SetRenderState(D3DRENDERSTATE_DESTBLEND, D3DBLEND_INVSRCALPHA); }
    }
    if (fadeNow) {
        device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE); blendChanged = true;
        device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, D3DCMP_LESS); funcChanged = true;
        device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, FALSE); zwChanged = true;
        static thread_local std::vector<unsigned char> keepVerts;
        if (fadeOffset != 0.f) {
            keepVerts = inst.verts;
            for (size_t i = 0; i < V; ++i) {
                float* q = reinterpret_cast<float*>(inst.verts.data() + i * 40);
                for (int j = 0; j < 3; ++j) q[j] += q[3 + j] * fadeOffset;
            }
        }
        drawAll();
        if (fadeOffset != 0.f) inst.verts.swap(keepVerts);
        if (fadeBlend) { device->SetRenderState(D3DRENDERSTATE_SRCBLEND, srcWas); device->SetRenderState(D3DRENDERSTATE_DESTBLEND, dstWas); }
    }
    if (wrist) wristStates.Restore(device);
    if (stageChangedMask) {
        for (int k = 0; k < 6; ++k) if (stageChangedMask & (1u << k)) device->SetTextureStageState(0, stageKeys[k], stageWas[0][k]);
        if (stageChangedMask & (1u << 6)) device->SetTextureStageState(1, D3DTSS_COLOROP, stageWas[1][0]);
        if (stageChangedMask & (1u << 7)) device->SetTextureStageState(1, D3DTSS_ALPHAOP, stageWas[1][3]);
    }
    if (texChanged) device->SetTexture(0, textureWas);
    if (textureWas) textureWas->Release();
    if (blendChanged) device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, blendWas);
    if (testChanged) device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, testWas);
    if (refChanged) device->SetRenderState(D3DRENDERSTATE_ALPHAREF, refWas);
    if (funcChanged) device->SetRenderState(D3DRENDERSTATE_ALPHAFUNC, funcWas);
    if (zwChanged) device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, zwWas);
    if (worldChanged) device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    if (viewChanged) device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    if (projChanged) reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    if (lightChanged) device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    perf_sections::slowTag = nullptr;
    inst.frame = Frames;
    if (giantStrideProbe && LogFile && !rep.strideVertices[0].empty() && !foreground::active &&
        !interior::Inside() && SUCCEEDED(result)) {
        const int pawBones[] = {42,43,46,47};
        for (int j = 0; j < 4; ++j) {
            float low[3] = {0,1.e30f,0};
            for (DWORD v : rep.strideVertices[j]) {
                float q[3];
                memcpy(q, inst.verts.data() + size_t(v)*40, sizeof(q));
                if (q[1] < low[1]) memcpy(low, q, sizeof(q));
            }
            // The leopard replacement has no toe-dominant vertices. The 2001
            // mesh still needs those transforms to recover its whole sole.
            if (low[1] == 1.e30f) {
                float w[12]; Mul43(&G[size_t(pawBones[j])*12], v2w, w);
                Log("{\"event\":\"giant-toe\",\"frame\":%ld,\"camera\":%ld,\"model\":\"%s\",\"object\":\"%08lx\","
                    "\"bone\":%d,\"matrix\":[%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.5f,%.5f,%.5f]}\n",
                    Frames, bw_capture::CameraFrameNow(), rep.original.c_str(), object, pawBones[j],
                    w[0],w[1],w[2],w[3],w[4],w[5],w[6],w[7],w[8],w[9],w[10],w[11]);
                continue;
            }
            const float x = low[0]+world._41, y = low[1]+world._42, z = low[2]+world._43;
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) continue;
            const float ground = terrain_mesh::DrawnHeight(x,z);
            if (!std::isfinite(ground)) continue;
            float w[12]; Mul43(&G[size_t(pawBones[j])*12], v2w, w);
            Log("{\"event\":\"giant-paw\",\"frame\":%ld,\"camera\":%ld,\"model\":\"%s\",\"object\":\"%08lx\","
                "\"kind\":%d,\"weighted\":%u,\"bone\":%d,\"low\":[%.5f,%.5f,%.5f],\"ground\":%.5f,\"lift\":%.5f,\"sea\":%.4f,"
                "\"root\":[%.5f,%.5f,%.5f],\"matrix\":[%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.8f,%.5f,%.5f,%.5f]}\n",
                Frames, bw_capture::CameraFrameNow(), rep.original.c_str(), object, kind, unsigned(rep.wolfFeet.size()), pawBones[j], x,y,z,ground,lift,sea_surface::level,
                root[0],root[1],root[2],w[0],w[1],w[2],w[3],w[4],w[5],w[6],w[7],w[8],w[9],w[10],w[11]);
        }
    }
    if (wolfAdjusted) for (size_t j = 0; j < rep.wolfFeet.size(); ++j)
        memcpy(inst.verts.data()+size_t(rep.wolfFeet[j].vertex)*40+4, &wolfSavedY[j], 4);
    InterlockedIncrement(&rep.drawn); InterlockedIncrement(&drawnCount);
    perf_sections::NoteSkinned(cacheHit, throttled, drawSkinUs);
    if (LogFile) {
        LARGE_INTEGER t1 = {}; QueryPerformanceCounter(&t1);
        InterlockedExchangeAdd(&skinMicros, LONG(double(t1.QuadPart - t0.QuadPart) * PerfUsPerTick()));
    }
    if (bothCount) {
        const LONG camera = bw_capture::CameraFrameNow();
        for (int k = 0; k < bothCount; ++k) if (camera >= bothFrom[k] && camera <= bothTo[k]) { inst.frame = -1; return 0; }
    }
    if (LogThisFrame(Frames)) {
        float lowY = 1e30f, highY = -1e30f;   // the replacement's lowest / highest vertex above its root (world units)
        for (size_t i = 0; i < V; i += 3) { float q[3]; memcpy(q, inst.verts.data() + i * 40, 12); lowY = (std::min)(lowY, q[1]); highY = (std::max)(highY, q[1]); }
        Log("{\"event\":\"skinned-replace-draw\",\"frame\":%ld,\"camera_frame\":%ld,\"kind\":%d,\"object\":\"%08lx\",\"prim\":\"%08lx\",\"original\":\"%s\",\"root\":[%.2f,%.2f,%.2f],\"lift\":%.3f,\"cached\":%d,\"vertices\":%zu,\"low\":%.2f,\"high\":%.2f,\"game_ground\":%.2f,\"drawn_ground\":%.2f,\"fg\":%d}\n",
            Frames, bw_capture::CameraFrameNow(), kind, object, primitive, rep.original.c_str(), root[0], root[1], root[2], lift, reuse ? 1 : 0, V, lowY, highY,
            terrain_mesh::GameHeight(root[0], root[2]), terrain_mesh::DrawnHeight(root[0], root[2]), foreground::active ? 1 : 0);
    }
    if (HeightLogNow()) {   // [objects] height_log (diagnostic)
        float low = 1e30f;
        for (size_t i = 0; i < V; i += 3) { float q[3]; memcpy(q, inst.verts.data() + i * 40, 12); low = (std::min)(low, q[1]); }
        const float drawnY = terrain_mesh::DrawnHeight(root[0], root[2]), diff = terrain_mesh::GroundLift(root[0], root[2]);
        Log("{\"event\":\"figure-height\",\"route\":\"replace\",\"camera\":%ld,\"frame\":%ld,\"kind\":%d,\"object\":\"%08lx\",\"original\":\"%s\",\"root\":[%.2f,%.2f,%.2f],\"low\":%.3f,\"drawn\":%.3f,\"game\":%.3f,\"lift\":%.3f,\"fg\":%d,\"fs\":%.3f,\"eye\":[%.2f,%.2f,%.2f]}\n",
            bw_capture::CameraFrameNow(), Frames, kind, object, rep.original.c_str(), root[0], root[1], root[2], root[1] + low, drawnY, drawnY - diff, lift,
            foreground::active ? 1 : 0, foreground::Scale(), eye[0], eye[1], eye[2]);
    }
    return 1;
}
static void LogCounters(LONG frame) {
    // Instances and LOD states not drawn for 10 s are dropped unconditionally (even without LogFile).
    for (auto it = instances.begin(); it != instances.end();) { if (frame - it->second.frame > 600) it = instances.erase(it); else ++it; }
    for (auto it = lodLast.begin(); it != lodLast.end();) { if (frame - it->second.frame > 600) it = lodLast.erase(it); else ++it; }
    size_t seenCount = 0;
    {
        AcquireSRWLockExclusive(&seenLock);
        if (seen.size() > 512) {
            for (auto it = seen.begin(); it != seen.end();) { if (frame - it->second.frame > 3600) it = seen.erase(it); else ++it; }
        }
        seenCount = seen.size();
        ReleaseSRWLockExclusive(&seenLock);
    }
    if (!LogFile || (reps.empty() && !livingIndex)) return;
    if (lodOn)
        Log("{\"event\":\"skinned-lod-counters\",\"frame\":%ld,\"mid_draws\":%ld,\"far_draws\":%ld,\"vertices_saved\":%ld}\n", frame,
            InterlockedExchange(&lodMidDraws, 0), InterlockedExchange(&lodFarDraws, 0), InterlockedExchange(&lodVerticesSaved, 0));
    Log("{\"event\":\"skinned-replace\",\"frame\":%ld,\"drawn\":%ld,\"skipped_prims\":%ld,\"cached_poses\":%ld,\"throttled_poses\":%ld,\"far_fallback\":%ld,\"refused\":%ld,\"last_refusal\":\"%s\",\"skinned_vertices\":%lld,\"cpu_ms\":%.2f,\"instances\":%zu,\"seen_living\":%zu,\"blended_draws\":%ld,\"mirrored_draws\":%ld,\"skin_only_ms\":%.2f,\"morph_draws\":%ld,\"morph_remakes\":%ld,\"morph_unmapped\":%ld,\"morph_updates\":%ld,\"shared_albedos\":%zu,\"unique_textures\":%ld,\"shared_reuses\":%ld,\"bytes_freed\":%lld,\"lazy_loaded\":%ld,\"status_invis\":%ld,\"status_freeze\":%ld,\"status_scars\":%ld,\"rounded_checks\":%ld}\n",
        frame, drawnCount, skippedPrims, cachedPoses, throttledPoses, farFallback, refusedCount, lastRefusal, static_cast<long long>(skinnedVertices), double(InterlockedExchange(&skinMicros, 0)) / 1000.0, instances.size(), seenCount, blendedDraws, mirroredDraws, double(InterlockedExchange(&skinOnlyMicros, 0)) / 1000.0, morphDraws, morphRemakes, morphUnmapped, morphable::updates, sharedAlbedos.size(), uniqueTexturesUploaded, sharedReuses, static_cast<long long>(bytesFreed), lazyLoadedCount, statusInvisDraws, statusFreezeDraws, statusScarDraws, roundedChecks);
}

// ---------------------------------------------------------------- living things (follow)
// The game's thing list: [GGame+0x205BBC], next at +0xA4 (0x54D620, read with Ghidra); class by RTTI
// (vtable[-1] -> complete object locator, +0xC -> type descriptor, +8 -> ".?AVName@@").
static const char* ClassName(DWORD thing, char* buffer, size_t size) {
    DWORD vtable = 0, locator = 0, type = 0;
    buffer[0] = 0;
    if (!SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing)), 4) || vtable < 0x400000 || vtable > 0x1000000 ||
        !SafeCopy(&locator, reinterpret_cast<const void*>(static_cast<uintptr_t>(vtable) - 4), 4) ||
        !SafeCopy(&type, reinterpret_cast<const void*>(static_cast<uintptr_t>(locator) + 12), 4)) return buffer;
    char raw[64] = {};
    if (!SafeCopy(raw, reinterpret_cast<const void*>(static_cast<uintptr_t>(type) + 8), sizeof(raw) - 1)) return buffer;
    const char* s = strncmp(raw, ".?AV", 4) == 0 ? raw + 4 : raw;
    size_t n = 0;
    while (s[n] && s[n] != '@' && n + 1 < size) { buffer[n] = s[n]; ++n; }
    buffer[n] = 0;
    return buffer;
}
template <class F> static void ForEachThing(F fn) {
    DWORD game = 0, thing = 0;
    if (!SafeCopy(&game, reinterpret_cast<const void*>(0x00d0195c), 4) || !game ||
        !SafeCopy(&thing, reinterpret_cast<const void*>(static_cast<uintptr_t>(game) + 0x205bbc), 4)) return;
    for (int guard = 0; thing && guard < 200000; ++guard) {
        fn(thing);
        if (!SafeCopy(&thing, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0xa4), 4)) break;
    }
}
// Logs what the thing list holds and where the drawn living things' positions and LH3D
// objects appear inside the things (to read a thing's position and model without a draw).
static void LivingCorrelate(LONG frame) {
    std::unordered_map<std::string, int> classes;
    std::vector<std::pair<DWORD, Seen>> recent;
    AcquireSRWLockShared(&seenLock);
    for (const auto& s : seen) if (frame - s.second.frame < 3) recent.push_back(s);
    ReleaseSRWLockShared(&seenLock);
    int hits = 0;
    ForEachThing([&](DWORD thing) {
        char name[64]; ClassName(thing, name, sizeof(name));
        ++classes[name];
        unsigned char body[0x300];
        if (!SafeCopy(body, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing)), sizeof(body))) return;
        for (const auto& r : recent) {
            for (size_t o = 0; o + 4 <= sizeof(body) && hits < 400; o += 4) {
                DWORD d; memcpy(&d, body + o, 4);
                float f[3] = {}; if (o + 12 <= sizeof(body)) memcpy(f, body + o, 12);
                const bool pointer = d == r.first;
                const bool xyz = o + 12 <= sizeof(body) && std::abs(f[0] - r.second.pos[0]) < .05f && std::abs(f[1] - r.second.pos[1]) < .05f && std::abs(f[2] - r.second.pos[2]) < .05f;
                float g[2] = {}; if (o + 8 <= sizeof(body)) memcpy(g, body + o, 8);
                const bool xz = !xyz && o + 8 <= sizeof(body) && std::abs(g[0] - r.second.pos[0]) < .05f && std::abs(g[1] - r.second.pos[2]) < .05f;
                if (pointer || xyz || xz) {
                    ++hits;
                    Log("{\"event\":\"living-hit\",\"frame\":%ld,\"thing\":\"%08lx\",\"class\":\"%s\",\"offset\":%zu,\"what\":\"%s\",\"object\":\"%08lx\",\"model\":\"%s\",\"pos\":[%.2f,%.2f,%.2f]}\n",
                        frame, thing, name, o, pointer ? "lh3d-object" : xyz ? "xyz" : "xz", r.first, r.second.name ? r.second.name->c_str() : "", r.second.pos[0], r.second.pos[1], r.second.pos[2]);
                }
            }
        }
        if (strstr(name, "Creature") && strcmp(name, "CreatureMesh") != 0) {
            // A creature thing: its first 0x100 bytes as floats, for offline reading.
            std::string text;
            char one[24];
            for (size_t o = 0; o < 0x100; o += 4) { float f; memcpy(&f, body + o, 4); snprintf(one, sizeof(one), "%s%.3g", o ? "," : "", std::isfinite(f) ? f : 0.f); text += one; }
            Log("{\"event\":\"living-creature\",\"frame\":%ld,\"thing\":\"%08lx\",\"class\":\"%s\",\"floats\":[%s]}\n", frame, thing, name, text.c_str());
        }
    });
    std::string text;
    for (const auto& c : classes) { char one[96]; snprintf(one, sizeof(one), "%s\"%s\":%d", text.empty() ? "" : ",", c.first.c_str(), c.second); text += one; }
    Log("{\"event\":\"living-things\",\"frame\":%ld,\"drawn_recent\":%zu,\"classes\":{%s}}\n", frame, recent.size(), text.c_str());
    for (const auto& r : recent)
        Log("{\"event\":\"living-drawn\",\"frame\":%ld,\"object\":\"%08lx\",\"model\":\"%s\",\"pos\":[%.2f,%.2f,%.2f]}\n", frame, r.first, r.second.name ? r.second.name->c_str() : "", r.second.pos[0], r.second.pos[1], r.second.pos[2]);
}
static DWORD followThing = 0;
// The LH3D object of a game thing is at thing+0x40 (found by matching the objects of drawn
// villagers, pigs and tortoises inside their things, launch s1); its matrix at +0x14 holds the
// position (+0x38), which the game keeps current whether or not the object is drawn this frame.
static bool ThingPosition(DWORD thing, float* p) {
    DWORD object = 0; float om[12];
    if (!SafeCopy(&object, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0x40), 4) || object < 0x10000 ||
        !SafeCopy(om, reinterpret_cast<const void*>(static_cast<uintptr_t>(object) + 0x14), sizeof(om))) return false;
    for (int k = 9; k < 12; ++k) if (!std::isfinite(om[k])) return false;
    if (om[9] < -100.f || om[9] > 5300.f || om[11] < -100.f || om[11] > 5300.f) return false;
    memcpy(p, om + 9, 12);
    return true;
}
static bool ThingIs(DWORD thing, int kind) {
    char name[64]; ClassName(thing, name, sizeof(name));
    if (kind == 1) return strcmp(name, "Creature") == 0;
    if (kind == 2) return strcmp(name, "Villager") == 0 || strcmp(name, "SpecialVillager") == 0;
    if (kind == 3) return strcmp(name, "Pig") == 0;
    if (kind == 4) return strcmp(name, "Cow") == 0;
    if (kind == 5) return strcmp(name, "Sheep") == 0;
    if (kind == 6) return strcmp(name, "Horse") == 0;   // 5 Dec 2026 (engine "lod pop")
    if (kind == 8) return strcmp(name, "Tortoise") == 0;   // 5 Dec 2026 (assets "wild animals")
    if (kind == 9) return strcmp(name, "Wolf") == 0;
    if (kind == 7) {   // a child: a villager whose object was drawn with a P_BOY / P_GIRL replacement (5 Dec 2026)
        if (strcmp(name, "Villager") != 0) return false;
        DWORD object = 0;
        if (!SafeCopy(&object, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0x40), 4)) return false;
        AcquireSRWLockShared(&childLock);
        const bool child = childObjects.count(object) != 0;
        ReleaseSRWLockShared(&childLock);
        return child;
    }
    return false;
}
// kind 1 creature, 2 villager, 3 pig: the position now of the chosen living thing, from the game's
// thing list. The first choice is the player's creature (GGame+0xA64+0xA60*player, as 0x5D2C40
// reads it) for kind 1, otherwise the one nearest the camera; it is kept while it stays in the list.
static int Follow(int kind, const float* camera, float* out) {
    if (kind>=10 && kind<=13) {
        DWORD game=0, giant=0;
        if (!SafeCopy(&game,reinterpret_cast<const void*>(0x00d0195c),4) || !game ||
            !SafeCopy(&giant,reinterpret_cast<const void*>(static_cast<uintptr_t>(game)+0xa64+0xa60u*(kind-10)),4) || !giant) return 0;
        bool found=false;
        ForEachThing([&](DWORD t){ if (t==giant) found=true; });
        return found && ThingIs(giant,1) && ThingPosition(giant,out);
    }
    bool listed = false;
    if (followThing) ForEachThing([&](DWORD thing) { if (thing == followThing) listed = true; });
    if (listed && ThingIs(followThing, kind) && ThingPosition(followThing, out)) return 1;
    followThing = 0;
    float best = 1e30f;
    DWORD own = 0;
    if (kind == 1) {
        DWORD game = 0; unsigned char player = 0;
        if (SafeCopy(&game, reinterpret_cast<const void*>(0x00d0195c), 4) && game &&
            SafeCopy(&player, reinterpret_cast<const void*>(static_cast<uintptr_t>(game) + 0x205a59), 1))
            SafeCopy(&own, reinterpret_cast<const void*>(static_cast<uintptr_t>(game) + 0xa64 + 0xa60u * player), 4);
    }
    ForEachThing([&](DWORD thing) {
        float p[3];
        if (!ThingIs(thing, kind) || !ThingPosition(thing, p)) return;
        float d = (p[0] - camera[0]) * (p[0] - camera[0]) + (p[2] - camera[2]) * (p[2] - camera[2]);
        if (thing == own) d = -1.f;
        if (d < best) { best = d; followThing = thing; memcpy(out, p, 12); }
    });
    if (followThing) {
        DWORD object = 0; SafeCopy(&object, reinterpret_cast<const void*>(static_cast<uintptr_t>(followThing) + 0x40), 4);
        followObjectLod = object; followLodLast = -1;
        const char* model = "";
        AcquireSRWLockShared(&seenLock);
        auto it = seen.find(object);
        if (it != seen.end() && it->second.name) model = it->second.name->c_str();
        Log("{\"event\":\"follow-target\",\"frame\":%ld,\"kind\":%d,\"thing\":\"%08lx\",\"own_creature\":\"%08lx\",\"object\":\"%08lx\",\"model\":\"%s\",\"pos\":[%.2f,%.2f,%.2f]}\n",
            Frames, kind, followThing, own, object, model, out[0], out[1], out[2]);
        ReleaseSRWLockShared(&seenLock);
        return 1;
    }
    return 0;
}
// For the capture hook (capture\CaptureHook.cpp, [capture] follow=).
extern "C" int BWFollowTarget(int kind, const float* camera, float* out) { return Follow(kind, camera, out); }
// For the capture tour's openchest key (capture\Tour.inc, 19 Dec 2026): the reward chest (class Reward, vtable
// 0x941894) nearest the camera, its position in out; listed = how many rewards are listed. Rewards are not in the
// thing list (launch ct1): the Reward constructors (0x6E5620, 0x6E5830) link each into their own list, head
// [0xD559A0], next at +0x94. landed:
// only chests that have landed and are closed ([+0x84] == 1, [+0x7C] == 0); each listed reward is logged when log is set.
extern "C" DWORD BWNearestReward(const float* camera, float* out, int* listed, int landed, int log) {
    DWORD best = 0; float bestD = 1e30f; int n = 0;
    auto each = [&](DWORD thing) {
        DWORD vtable = 0;
        if (!SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing)), 4)) return;
        char name[64]; ClassName(thing, name, sizeof(name));
        if (vtable != 0x00941894u) return;
        ++n;
        float p[3];
        if (!ThingPosition(thing, p)) return;
        DWORD state = 0, opened = 0;
        SafeCopy(&state, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0x84), 4);
        SafeCopy(&opened, reinterpret_cast<const void*>(static_cast<uintptr_t>(thing) + 0x7c), 4);
        if (log) Log("{\"event\":\"tour-reward\",\"frame\":%ld,\"thing\":\"%08lx\",\"class\":\"%s\",\"state\":%lu,\"flag\":%lu,\"pos\":[%.2f,%.2f,%.2f]}\n",
            Frames, thing, name, state, opened, p[0], p[1], p[2]);
        if (landed && (state != 1 || opened != 0)) return;
        const float d = (p[0] - camera[0]) * (p[0] - camera[0]) + (p[2] - camera[2]) * (p[2] - camera[2]);
        if (d < bestD) { bestD = d; best = thing; memcpy(out, p, 12); }
    };
    DWORD reward = 0;
    SafeCopy(&reward, reinterpret_cast<const void*>(static_cast<uintptr_t>(0x00d559a0)), 4);
    for (int guard = 0; reward && guard < 4096; ++guard) {
        each(reward);
        if (!SafeCopy(&reward, reinterpret_cast<const void*>(static_cast<uintptr_t>(reward) + 0x94), 4)) break;
    }
    if (listed) *listed = n;
    return best;
}

static void PerfPhase(int phase) {
    static bool saved = false; static int sThreads = 0; static bool sCache = true; static int sPoseMode = 0;
    if (!saved) { sThreads = threads; sCache = poseCache; sPoseMode = poseCacheMode; saved = true; }
    phaseOff = phase == 34;
    threads = phase == 35 ? 0 : sThreads;
    poseCache = phase == 35 ? false : sCache;
    poseCacheMode = phase == 35 ? -1 : sPoseMode;
}
static void Configure(const wchar_t* configuration) {
    wchar_t text[MAX_PATH] = {};
    handKeys.clear(); LoadHandKeys();
    GetPrivateProfileStringW(L"objects", L"skinned_replace_dir", L"", text, MAX_PATH, configuration);
    dir = text;
    GetPrivateProfileStringW(L"objects", L"skinned_replace_distance", L"0", text, MAX_PATH, configuration);
    maxDistance = float(_wtof(text));
    textureSize = int(GetPrivateProfileIntW(L"objects", L"skinned_replace_texture_size", 1024, configuration));
    threads = int(GetPrivateProfileIntW(L"objects", L"skinned_replace_threads", 4, configuration));
    poseCache = GetPrivateProfileIntW(L"objects", L"skinned_replace_cache", 1, configuration) != 0;
    livingIndex = GetPrivateProfileIntW(L"objects", L"living_index", 0, configuration) != 0;
    flipLog = GetPrivateProfileIntW(L"objects", L"flip_log", 0, configuration) != 0;
    blendsOn = GetPrivateProfileIntW(L"objects", L"skinned_blends", 0, configuration) != 0;
    foregroundInsideSkinned = GetPrivateProfileIntW(L"objects", L"foreground_inside_skinned", 0, configuration) != 0;
    // [objects] skinned_morphs=1 (25 Nov 2026): replacements follow the game's body and alignment morphs (morph block
    // or .bwsm sidecar) with the live weights; morph_log=1 logs every Morphable and its weight changes. 0 = base shape (old).
    morphsOn = GetPrivateProfileIntW(L"objects", L"skinned_morphs", 0, configuration) != 0;
    morphable::logOn = GetPrivateProfileIntW(L"objects", L"morph_log", 0, configuration) != 0;
    addressProbe = GetPrivateProfileIntW(L"objects", L"client_address_probe", 0, configuration) != 0;
    creatureBlendLimit = (std::min)(32, (std::max)(0, int(GetPrivateProfileIntW(L"objects", L"creature_blend_limit", 0, configuration))));
    creatureStatusFx = GetPrivateProfileIntW(L"objects", L"creature_status_fx", 0, configuration) != 0;
    creatureScars = GetPrivateProfileIntW(L"objects", L"creature_scars", 0, configuration) != 0;
    morphSteps = (std::max)(1, (std::min)(15, int(GetPrivateProfileIntW(L"objects", L"skinned_morph_texture_steps", 8, configuration))));
    {
        // morph_force=A-B:a,b,c;C-D:a,b,c (camera frames; x leaves a weight to the game)
        static wchar_t force[4096] = {};
        GetPrivateProfileStringW(L"objects", L"morph_force", L"", force, 4096, configuration);
        morphable::forceCount = 0;
        for (wchar_t* q = force; *q && morphable::forceCount < 32;) {
            morphable::Force f;
            wchar_t* end = nullptr;
            f.from = wcstol(q, &end, 10); if (end == q || *end != L'-') break;
            f.to = wcstol(end + 1, &end, 10); if (*end != L':') break;
            q = end + 1;
            for (int i = 0; i < 3; ++i) {
                while (*q == L' ') ++q;
                if (*q == L'x' || *q == L'X') { ++q; }
                else { f.v[i] = float(wcstod(q, &end)); if (end == q) break; f.set[i] = true; q = end; }
                if (*q == L',') ++q;
            }
            morphable::forces[morphable::forceCount++] = f;
            while (*q == L';' || *q == L' ') ++q;
        }
    }
    if (morphsOn || morphable::logOn || morphable::forceCount) morphable::Install();
    GetPrivateProfileStringW(L"objects", L"living_log", L"", text, MAX_PATH, configuration);
    livingLogCount = 0;
    for (wchar_t* p = text; *p && livingLogCount < 4;) {
        wchar_t* end = nullptr; const long v = wcstol(p, &end, 10);
        if (end == p) { ++p; continue; }
        if (v > 0) livingLog[livingLogCount++] = v;
        p = end;
    }
    if (livingLogCount) livingIndex = true;
    auto ranges = [&](const wchar_t* key, LONG* from, LONG* to, int& count) {
        GetPrivateProfileStringW(L"objects", key, L"", text, MAX_PATH, configuration);
        count = 0;
        for (wchar_t* p = text; *p && count < 16;) {
            wchar_t* end = nullptr; const long a = wcstol(p, &end, 10);
            if (end == p || *end != L'-') break;
            const long b = wcstol(end + 1, &end, 10);
            from[count] = a; to[count] = b; ++count;
            p = end; while (*p == L',' || *p == L' ') ++p;
        }
    };
    ranges(L"skinned_replace_off", offFrom, offTo, offCount);
    ranges(L"skinned_level_own_off", levelOffFrom, levelOffTo, levelOffCount);
    ranges(L"skinned_replace_both", bothFrom, bothTo, bothCount);
    ranges(L"skinned_replace_flipn", flipnFrom, flipnTo, flipnCount);
    {
        wchar_t t[32] = {};
        GetPrivateProfileStringW(L"objects", L"skinned_fade_offset", L"0", t, 32, configuration);
        const float e = float(_wtof(t)); fadeOffset = std::isfinite(e) && e >= -5.f && e <= 5.f ? e : 0.f;
    }
    ranges(L"skinned_replace_flipw", flipwFrom, flipwTo, flipwCount);
    fadePass = GetPrivateProfileIntW(L"objects", L"skinned_fade_pass", 1, configuration) != 0;
    ownStates = GetPrivateProfileIntW(L"objects", L"skinned_replace_states", 0, configuration) != 0;
    uvKeyOn = GetPrivateProfileIntW(L"objects", L"skinned_uv_key", 0, configuration) != 0;
    creatureIris = GetPrivateProfileIntW(L"objects", L"creature_iris", 0, configuration) != 0;
    leopardEyeTransition = GetPrivateProfileIntW(L"objects", L"leopard_eye_transition", 0, configuration) != 0;
    wolfContact = GetPrivateProfileIntW(L"objects", L"wolf_contact", 0, configuration) != 0;
    giantStrideProbe = GetPrivateProfileIntW(L"objects", L"giant_stride_probe", 0, configuration) != 0;
    wildCatContact = GetPrivateProfileIntW(L"objects", L"wild_cat_contact", 0, configuration) != 0;
    levelOwn = GetPrivateProfileIntW(L"objects", L"skinned_level_own", 0, configuration) != 0;
    fadeBlend = GetPrivateProfileIntW(L"objects", L"skinned_fade_blend", 0, configuration) != 0;
    ranges(L"skinned_replace_states_off", statesOffFrom, statesOffTo, statesOffCount);
    ranges(L"skinned_fade_off", fadeOffFrom, fadeOffTo, fadeOffCount);
    lodOn = GetPrivateProfileIntW(L"objects", L"skinned_lod", 0, configuration) != 0 && levelOwn;
    {
        wchar_t t[32] = {};
        GetPrivateProfileStringW(L"objects", L"skinned_lod_mid", L"0.15", t, 32, configuration);
        float v = float(_wtof(t)); lodMid = std::isfinite(v) && v >= 0.f && v <= 10.f ? v : .15f;
        GetPrivateProfileStringW(L"objects", L"skinned_lod_far", L"0.05", t, 32, configuration);
        v = float(_wtof(t)); lodFar = std::isfinite(v) && v >= 0.f && v <= 10.f ? v : .05f;
    }
    ranges(L"skinned_lod_off", lodOffFrom, lodOffTo, lodOffCount);
    // [skinned] (and [objects] skinned_* aliases) opt-in pose-cache & distance/size rate throttling (all default OFF).
    {
        auto readFloat = [&](const wchar_t* sec, const wchar_t* key, float& value, float lo, float hi) {
            wchar_t buf[32] = {};
            GetPrivateProfileStringW(sec, key, L"", buf, 32, configuration);
            if (!buf[0]) return;
            const float v = float(_wtof(buf));
            if (std::isfinite(v) && v >= lo && v <= hi) value = v;
        };
        auto readInt = [&](const wchar_t* sec, const wchar_t* key, int& value, int lo, int hi) {
            wchar_t buf[32] = {};
            GetPrivateProfileStringW(sec, key, L"", buf, 32, configuration);
            if (!buf[0]) return;
            const int v = int(wcstol(buf, nullptr, 10));
            value = (std::max)(lo, (std::min)(hi, v));
        };
        poseCacheMode = 0; poseEps = 0.f; poseEpsSize = 0.f;
        midRateDist = 0.f; midRateStride = 1; farRateDist = 0.f; farRateStride = 1;
        farStep = 1; farStepSize = .04f;
        readFloat(L"objects", L"skinned_pose_eps", poseEps, 0.f, .5f);
        readFloat(L"objects", L"skinned_pose_eps_size", poseEpsSize, 0.f, 10.f);
        readFloat(L"objects", L"skinned_mid_rate_dist", midRateDist, 0.f, 10000.f);
        readInt(L"objects", L"skinned_mid_rate_stride", midRateStride, 1, 16);
        readFloat(L"objects", L"skinned_far_rate_dist", farRateDist, 0.f, 10000.f);
        readInt(L"objects", L"skinned_far_rate_stride", farRateStride, 1, 16);
        readInt(L"objects", L"skinned_far_step", farStep, 1, 16);
        readFloat(L"objects", L"skinned_far_step_size", farStepSize, 0.f, 10.f);
        // [skinned] section takes precedence if set.
        readInt(L"skinned", L"pose_cache", poseCacheMode, -1, 1);
        readFloat(L"skinned", L"pose_eps", poseEps, 0.f, .5f);
        readFloat(L"skinned", L"pose_eps_size", poseEpsSize, 0.f, 10.f);
        readFloat(L"skinned", L"mid_rate_dist", midRateDist, 0.f, 10000.f);
        readInt(L"skinned", L"mid_rate_stride", midRateStride, 1, 16);
        readFloat(L"skinned", L"far_rate_dist", farRateDist, 0.f, 10000.f);
        readInt(L"skinned", L"far_rate_stride", farRateStride, 1, 16);
        readInt(L"skinned", L"far_step", farStep, 1, 16);
        readFloat(L"skinned", L"far_step_size", farStepSize, 0.f, 10.f);
        readFloat(L"skinned", L"lod_mid", lodMid, 0.f, 10.f);
        readFloat(L"skinned", L"lod_far", lodFar, 0.f, 10.f);
        if (poseCacheMode != 0 || poseEps > 0.f || midRateStride > 1 || farRateStride > 1 || farStep > 1)
            Log("{\"event\":\"skinned-perf-config\",\"pose_cache\":%d,\"pose_eps\":%.5f,\"pose_eps_size\":%.4f,\"mid_rate_dist\":%.1f,\"mid_rate_stride\":%d,\"far_rate_dist\":%.1f,\"far_rate_stride\":%d,\"far_step\":%d,\"far_step_size\":%.4f,\"lod_mid\":%.3f,\"lod_far\":%.3f}\n",
                poseCacheMode, poseEps, poseEpsSize, midRateDist, midRateStride, farRateDist, farRateStride, farStep, farStepSize, lodMid, lodFar);
    }
    if (dir.empty() && !livingIndex) return;
    HANDLE h = CreateThread(nullptr, 0, [](LPVOID) -> DWORD { Loader(); return 0; }, nullptr, 0, nullptr);
    if (h) CloseHandle(h);
}
} // namespace skinned_replace
