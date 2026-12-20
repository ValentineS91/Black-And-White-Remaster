// [objects] temple_replace=1 (16 Dec 2026): Option-A continuous 2D architectural morphing,
// spline-smoothed live terrain fitting, and 9-step organic PBR v2 alignment blending for all
// God Citadels (player, enemy, allied, campaign Lands 1-5, and Skirmish).
//
// Included inside namespace objects_whole (ObjectsWhole.inc), right after SkinnedReplace.inc.
//
// Engine layout (runblack.exe 1.42, verified by disassembly):
//   Current drawn LH3DObject* at [0x00EA1AE8]; LH3DCitadel vtable == 0x009A2BFC.
//   +0x14..+0x40 : float[12] model-to-world 4x3 (row 3 at +0x38/+0x3C/+0x40 = x0,y0,z0)
//   +0x44        : float scale
//   +0x7C        : LH3DMesh* (private morphed mesh)
//   +0x84        : float last_baked_size  [0.0 .. 1.0]
//   +0x90        : float last_baked_align [0.0 .. 0.9999] (0=Evil, 0.5=Neutral, 1=Good)
//   +0x9C        : float built_percent    [0.0 .. 1.0] (< 0.999 -> pass through for construction)
//   +0xA8        : uint32 player_skin     (& 3 -> god style 0..3)
//   +0xAC        : LH3DMesh* worship_mesh (B_WORSHIP.l3d)
//
// Memory discipline (x86 32-bit VA safe):
//   - Resident Pack holds only base_master pose 0 + chunk/index/terrain tables (~2.7 MB).
//   - Tower/arm/pen corner poses are streamed on-demand from temple_option_a.bwto only when
//     a citadel spawns or its (baked_size, baked_align, placement) changes, then freed at once.
//   - Steady-state CPU cost: ~0.0 ms/frame (32 cached indexed draws per active citadel).
namespace temple_exterior {

static constexpr DWORD kCitadelVtable = 0x009A2BFCu;
static constexpr unsigned kNumStyles = 4;
static constexpr unsigned kNumSteps = 9;
static constexpr unsigned kNumMaterials = 9;
static constexpr unsigned kNumComponents = 4;
static constexpr unsigned kNumArms = 5;
static constexpr DWORD kMaxChunkVerts = 60000;
static constexpr DWORD kVertexFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1;
static constexpr size_t kVertexStride = 40;

static bool enabled = false;           // [objects] temple_replace (default 0)
static bool morphOn = true;            // [objects] temple_morph (default 1; 0 snaps to discrete grid)
static bool terrainFitOn = true;       // [objects] temple_terrain_fit (default 1)
static bool worshipSyncOn = true;      // [objects] temple_worship_sync (default 1)
static LONG forceSweepFrom = 0, forceSweepTo = -1; // [objects] temple_force_sweep=A-B (diagnostic: sweep align 0..1)
static float forceSize = -1.f;         // [objects] temple_force_size (diagnostic: >= 0 overrides size01)
static int forceStyle = -1;            // [objects] temple_force_style (diagnostic: 0..3 overrides style)
static std::wstring packRelPath = L"rtx-remix\\mods\\buildings-v1\\assets\\temple_option_a\\temple_option_a.bwto";

static volatile LONG drawnCitadels = 0;
static volatile LONG drawnChunks = 0;
static volatile LONG swallowedDraws = 0;
static volatile LONG rebuildCount = 0;
static volatile LONG refusedDraws = 0;
static volatile LONG proxyUploaded = 0;
static const char* lastError = "";

// Binary pack structures matching tools/buildings/install_temple_option_a.py byte-for-byte.
#pragma pack(push, 1)
struct BwtoHeader {
    char magic[4];
    std::uint32_t version;
    std::uint32_t componentCount;
    std::uint32_t armCount;
    float armAnglesRad[5];
};
struct BwtoComponentDesc {
    std::uint32_t poseCount;
    std::uint32_t chunkCount;
    std::uint32_t totalVerts;
    std::uint32_t totalIndices;
    std::uint64_t chunksOffset;
    std::uint64_t indicesOffset;
    std::uint64_t terrainOffset;
    std::uint64_t posesOffset;
};
struct BwtoChunkDesc {
    std::uint32_t materialIndex;
    std::uint32_t vertOffset;
    std::uint32_t vertCount;
    std::uint32_t indexOffset;
    std::uint32_t indexCount;
};
#pragma pack(pop)
static_assert(sizeof(BwtoHeader) == 36, "BwtoHeader size mismatch");
static_assert(sizeof(BwtoComponentDesc) == 48, "BwtoComponentDesc size mismatch");
static_assert(sizeof(BwtoChunkDesc) == 20, "BwtoChunkDesc size mismatch");

struct ComponentMeta {
    BwtoComponentDesc desc = {};
    std::vector<BwtoChunkDesc> chunks;
    std::vector<WORD> indices;
    std::vector<float> terrainWeight;
};

struct Pack {
    bool tried = false;
    bool loaded = false;
    std::wstring resolvedPath;
    std::uint64_t fileSize = 0;
    BwtoHeader header = {};
    ComponentMeta comp[kNumComponents];
    // Base master (component 0) is invariant across all citadels: build its 40B D3D7 vertices once.
    std::vector<unsigned char> baseVerts;
    DWORD baseVertColour = 0;
};
static Pack pack;

// Per-citadel cached morphed + terrain-fitted 40-byte D3D7 vertex buffers.
struct CitadelCache {
    bool valid = false;
    LONG drawnFrame = -1;
    LONG lastSeenFrame = -1;
    float size01 = -1.f;
    float align01 = -1.f;
    float x0 = 0.f, y0 = 0.f, z0 = 0.f;
    float w11 = 0.f, w13 = 0.f, w22 = 1.f;
    unsigned style = 0;
    unsigned step = 4;
    DWORD worshipMesh = 0;
    DWORD vertColour = 0;
    std::vector<unsigned char> towerVerts;
    std::vector<unsigned char> armVerts[kNumArms];
    std::vector<unsigned char> penVerts;
};
static std::unordered_map<DWORD, CitadelCache> citadels;

// Lazy 16x16 BGRA deterministic proxy surface cache keyed by (style, step, matIdx).
static IDirectDrawSurface7* proxySurfaces[kNumStyles][kNumSteps][kNumMaterials] = {};
static bool proxyFailed[kNumStyles][kNumSteps][kNumMaterials] = {};
static IDirect3DDevice7* proxyDevice = nullptr;

static void Log(const char* format, ...) {
    if (!LogFile) return;
    va_list args;
    va_start(args, format);
    AcquireSRWLockExclusive(&LogLock);
    vfprintf(LogFile, format, args);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
    va_end(args);
}

static float Clamp01(float x) {
    return x < 0.f ? 0.f : (x > 1.f ? 1.f : x);
}

static float Smoothstep(float e0, float e1, float x) {
    const float t = Clamp01((x - e0) / (e1 - e0));
    return t * t * (3.f - 2.f * t);
}

static std::uint64_t SplitMix64(std::uint64_t& x) {
    x += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = x;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static void MakeProxyBgra(unsigned style, unsigned step, unsigned matIdx, unsigned char out[1024]) {
    std::uint64_t state = 0x54454D504C453031ull ^ (std::uint64_t(style) << 16) ^
                          (std::uint64_t(step) << 8) ^ std::uint64_t(matIdx);
    for (int i = 0; i < 256; ++i) {
        const std::uint64_t h = SplitMix64(state);
        out[i * 4 + 0] = static_cast<unsigned char>((h >> 0) & 0xFFu);
        out[i * 4 + 1] = static_cast<unsigned char>((h >> 8) & 0xFFu);
        out[i * 4 + 2] = static_cast<unsigned char>((h >> 16) & 0xFFu);
        out[i * 4 + 3] = 0xFFu;
    }
}

static void CheckProxyDevice(IDirect3DDevice7* device) {
    if (proxyDevice && proxyDevice != device) {
        Log("{\"event\":\"temple-option-a-device-reset\",\"old_device\":\"%p\",\"new_device\":\"%p\"}\n",
            static_cast<void*>(proxyDevice), static_cast<void*>(device));
        memset(proxySurfaces, 0, sizeof(proxySurfaces));
        memset(proxyFailed, 0, sizeof(proxyFailed));
    }
    proxyDevice = device;
}

static IDirectDrawSurface7* GetProxySurface(IDirect3DDevice7* device, unsigned style, unsigned step, unsigned matIdx) {
    if (style >= kNumStyles || step >= kNumSteps || matIdx >= kNumMaterials) return nullptr;
    CheckProxyDevice(device);
    IDirectDrawSurface7*& surf = proxySurfaces[style][step][matIdx];
    if (surf) return surf;
    if (proxyFailed[style][step][matIdx]) return nullptr;
    std::vector<unsigned char> bgra(1024);
    MakeProxyBgra(style, step, matIdx, bgra.data());
    surf = skinned_replace::Upload(device, bgra, 16, 16);
    if (!surf) {
        proxyFailed[style][step][matIdx] = true;
        return nullptr;
    }
    InterlockedIncrement(&proxyUploaded);
    return surf;
}

static DWORD ActiveVertexColour() {
    return neutral ? (0xFF000000u | neutralColour) : 0xFFFFFFFFu;
}

static void PackVertex40(unsigned char* dst, const float pos[3], const float nrm[3], DWORD colour, const float uv[2]) {
    memcpy(dst + 0, pos, 12);
    memcpy(dst + 12, nrm, 12);
    memcpy(dst + 24, &colour, 4);
    const DWORD spec = 0;
    memcpy(dst + 28, &spec, 4);
    memcpy(dst + 32, uv, 8);
}

static bool ReadPoseFromFile(FILE* f, const ComponentMeta& cm, unsigned poseIdx, std::vector<float>& out8f) {
    if (!f || poseIdx >= cm.desc.poseCount || cm.desc.totalVerts == 0) return false;
    const std::uint64_t bytes = std::uint64_t(cm.desc.totalVerts) * 32ull;
    const std::uint64_t off = cm.desc.posesOffset + std::uint64_t(poseIdx) * bytes;
    if (off + bytes > pack.fileSize) return false;
    if (_fseeki64(f, static_cast<long long>(off), SEEK_SET) != 0) return false;
    try {
        out8f.resize(size_t(cm.desc.totalVerts) * 8);
    } catch (...) {
        return false;
    }
    const size_t got = fread(out8f.data(), 1, size_t(bytes), f);
    return got == size_t(bytes);
}

static void RebuildBaseVerts(const std::vector<float>& base8f, DWORD colour) {
    const DWORD V = pack.comp[0].desc.totalVerts;
    pack.baseVerts.resize(size_t(V) * kVertexStride);
    for (DWORD i = 0; i < V; ++i) {
        const float* s = base8f.data() + size_t(i) * 8;
        PackVertex40(pack.baseVerts.data() + size_t(i) * kVertexStride, s + 0, s + 3, colour, s + 6);
    }
    pack.baseVertColour = colour;
}

static bool EnsurePackLoaded() {
    if (pack.loaded) return true;
    if (pack.tried) return false;
    pack.tried = true;

    std::wstring path = packRelPath;
    if (path.size() < 2 || (path[1] != L':' && path[0] != L'\\')) path = skinned_replace::GameDir() + path;
    wchar_t full[MAX_PATH] = {};
    if (GetFullPathNameW(path.c_str(), MAX_PATH, full, nullptr) > 0) path = full;
    pack.resolvedPath = path;

    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) {
        lastError = "pack-open-failed";
        Log("{\"event\":\"temple-option-a-pack-error\",\"why\":\"%s\",\"path\":\"%s\"}\n",
            lastError, skinned_replace::Narrow(path).c_str());
        return false;
    }
    auto fail = [&](const char* why) {
        fclose(f);
        lastError = why;
        Log("{\"event\":\"temple-option-a-pack-error\",\"why\":\"%s\",\"path\":\"%s\"}\n",
            why, skinned_replace::Narrow(path).c_str());
        return false;
    };

    if (_fseeki64(f, 0, SEEK_END) != 0) return fail("pack-seek-end");
    const long long sz = _ftelli64(f);
    if (sz < static_cast<long long>(sizeof(BwtoHeader) + kNumComponents * sizeof(BwtoComponentDesc))) return fail("pack-too-small");
    pack.fileSize = static_cast<std::uint64_t>(sz);
    if (_fseeki64(f, 0, SEEK_SET) != 0) return fail("pack-seek-start");

    if (fread(&pack.header, 1, sizeof(BwtoHeader), f) != sizeof(BwtoHeader)) return fail("pack-read-header");
    if (memcmp(pack.header.magic, "BWTO", 4) != 0 || pack.header.version != 1 ||
        pack.header.componentCount != kNumComponents || pack.header.armCount != kNumArms)
        return fail("pack-bad-header");
    for (unsigned k = 0; k < kNumArms; ++k)
        if (!std::isfinite(pack.header.armAnglesRad[k])) return fail("pack-bad-angle");

    const std::uint32_t expectedPoses[kNumComponents] = {1, 15, 5, 5};
    for (unsigned c = 0; c < kNumComponents; ++c) {
        if (fread(&pack.comp[c].desc, 1, sizeof(BwtoComponentDesc), f) != sizeof(BwtoComponentDesc))
            return fail("pack-read-desc");
        const BwtoComponentDesc& d = pack.comp[c].desc;
        if (d.poseCount != expectedPoses[c] || d.chunkCount == 0 || d.chunkCount > 64 ||
            d.totalVerts == 0 || d.totalIndices == 0 || (d.totalIndices % 3) != 0)
            return fail("pack-bad-desc");
        if (d.chunksOffset + std::uint64_t(d.chunkCount) * sizeof(BwtoChunkDesc) > pack.fileSize ||
            d.indicesOffset + std::uint64_t(d.totalIndices) * 2ull > pack.fileSize ||
            d.terrainOffset + std::uint64_t(d.totalVerts) * 4ull > pack.fileSize ||
            d.posesOffset + std::uint64_t(d.poseCount) * std::uint64_t(d.totalVerts) * 32ull > pack.fileSize)
            return fail("pack-bad-offsets");
    }

    for (unsigned c = 0; c < kNumComponents; ++c) {
        ComponentMeta& cm = pack.comp[c];
        cm.chunks.resize(cm.desc.chunkCount);
        cm.indices.resize(cm.desc.totalIndices);
        cm.terrainWeight.resize(cm.desc.totalVerts);

        if (_fseeki64(f, static_cast<long long>(cm.desc.chunksOffset), SEEK_SET) != 0 ||
            fread(cm.chunks.data(), sizeof(BwtoChunkDesc), cm.chunks.size(), f) != cm.chunks.size())
            return fail("pack-read-chunks");
        if (_fseeki64(f, static_cast<long long>(cm.desc.indicesOffset), SEEK_SET) != 0 ||
            fread(cm.indices.data(), sizeof(WORD), cm.indices.size(), f) != cm.indices.size())
            return fail("pack-read-indices");
        if (_fseeki64(f, static_cast<long long>(cm.desc.terrainOffset), SEEK_SET) != 0 ||
            fread(cm.terrainWeight.data(), sizeof(float), cm.terrainWeight.size(), f) != cm.terrainWeight.size())
            return fail("pack-read-terrain");

        std::uint32_t vSum = 0, iSum = 0;
        for (const BwtoChunkDesc& ch : cm.chunks) {
            if (ch.materialIndex >= kNumMaterials || ch.vertCount == 0 || ch.vertCount > kMaxChunkVerts ||
                ch.indexCount == 0 || (ch.indexCount % 3) != 0 || ch.vertOffset != vSum || ch.indexOffset != iSum)
                return fail("pack-bad-chunk");
            for (std::uint32_t k = 0; k < ch.indexCount; ++k)
                if (cm.indices[size_t(ch.indexOffset) + k] >= ch.vertCount) return fail("pack-index-oob");
            vSum += ch.vertCount;
            iSum += ch.indexCount;
        }
        if (vSum != cm.desc.totalVerts || iSum != cm.desc.totalIndices) return fail("pack-chunk-sum");
    }

    // Load invariant base_master (component 0) once and keep its 40-byte D3D7 vertices resident.
    std::vector<float> base8f;
    if (!ReadPoseFromFile(f, pack.comp[0], 0, base8f)) return fail("pack-read-base");
    fclose(f);

    RebuildBaseVerts(base8f, ActiveVertexColour());
    pack.loaded = true;
    Log("{\"event\":\"temple-option-a-pack-loaded\",\"path\":\"%s\",\"bytes\":%llu,"
        "\"verts\":[%lu,%lu,%lu,%lu],\"chunks\":[%lu,%lu,%lu,%lu]}\n",
        skinned_replace::Narrow(path).c_str(), static_cast<unsigned long long>(pack.fileSize),
        static_cast<unsigned long>(pack.comp[0].desc.totalVerts),
        static_cast<unsigned long>(pack.comp[1].desc.totalVerts),
        static_cast<unsigned long>(pack.comp[2].desc.totalVerts),
        static_cast<unsigned long>(pack.comp[3].desc.totalVerts),
        static_cast<unsigned long>(pack.comp[0].desc.chunkCount),
        static_cast<unsigned long>(pack.comp[1].desc.chunkCount),
        static_cast<unsigned long>(pack.comp[2].desc.chunkCount),
        static_cast<unsigned long>(pack.comp[3].desc.chunkCount));
    return true;
}

// Live ground delta relative to the citadel base plane (world._42), preferring DrawnHeight with GameHeight fallback.
static float SampleGroundDelta(float wx, float wz, float y0) {
    float h = terrain_mesh::DrawnHeight(wx, wz);
    if (!std::isfinite(h)) h = terrain_mesh::GameHeight(wx, wz);
    if (!std::isfinite(h)) return 0.f;
    const float dy = h - y0;
    if (!std::isfinite(dy) || std::abs(dy) > 30.f) return 0.f;
    return dy;
}

static bool RebuildCitadel(CitadelCache& cc, DWORD obj, float size01, float align01, unsigned style,
                           DWORD worshipMesh, const D3DMATRIX& world) {
    LARGE_INTEGER t0 = {}, t1 = {}, freq = {};
    QueryPerformanceCounter(&t0);

    FILE* f = nullptr;
    if (_wfopen_s(&f, pack.resolvedPath.c_str(), L"rb") != 0 || !f) {
        lastError = "stream-open-failed";
        return false;
    }

    const float s = Clamp01(size01) * 2.f;
    const int i0 = (std::min)(2, (std::max)(0, int(s)));
    const int i1 = (std::min)(i0 + 1, 2);
    const float wx = s - float(i0);

    const float a = Clamp01(align01) * 4.f;
    const int j0 = (std::min)(4, (std::max)(0, int(a)));
    const int j1 = (std::min)(j0 + 1, 4);
    const float wy = a - float(j0);

    const DWORD colour = ActiveVertexColour();
    if (pack.baseVertColour != colour) {
        for (DWORD i = 0; i < pack.comp[0].desc.totalVerts; ++i)
            memcpy(pack.baseVerts.data() + size_t(i) * kVertexStride + 24, &colour, 4);
        pack.baseVertColour = colour;
    }

    const float worldScaleY = std::sqrt(world._21 * world._21 + world._22 * world._22 + world._23 * world._23);
    const float invScaleY = worldScaleY > 1e-3f ? (1.f / worldScaleY) : 1.f;

    // 1. Tower (component 1): 2D bilinear morph over up to 4 corner poses, immediately freed after build.
    {
        const ComponentMeta& cm = pack.comp[1];
        const unsigned p00 = unsigned(i0 * 5 + j0);
        const unsigned p10 = unsigned(i1 * 5 + j0);
        const unsigned p01 = unsigned(i0 * 5 + j1);
        const unsigned p11 = unsigned(i1 * 5 + j1);
        const float w00 = (1.f - wx) * (1.f - wy);
        const float w10 = wx * (1.f - wy);
        const float w01 = (1.f - wx) * wy;
        const float w11 = wx * wy;

        std::vector<float> b00, b10, b01, b11;
        if (!ReadPoseFromFile(f, cm, p00, b00)) { fclose(f); lastError = "tower-read-00"; return false; }
        const float* f00 = b00.data();
        const float* f10 = f00;
        const float* f01 = f00;
        const float* f11 = f00;
        if (w10 > 1e-6f && p10 != p00) {
            if (!ReadPoseFromFile(f, cm, p10, b10)) { fclose(f); lastError = "tower-read-10"; return false; }
            f10 = b10.data();
        }
        if (w01 > 1e-6f && p01 != p00) {
            if (!ReadPoseFromFile(f, cm, p01, b01)) { fclose(f); lastError = "tower-read-01"; return false; }
            f01 = b01.data();
        }
        if (w11 > 1e-6f) {
            if (p11 == p00) f11 = f00;
            else if (p11 == p10 && !b10.empty()) f11 = f10;
            else if (p11 == p01 && !b01.empty()) f11 = f01;
            else {
                if (!ReadPoseFromFile(f, cm, p11, b11)) { fclose(f); lastError = "tower-read-11"; return false; }
                f11 = b11.data();
            }
        }

        const DWORD V = cm.desc.totalVerts;
        try { cc.towerVerts.resize(size_t(V) * kVertexStride); } catch (...) { fclose(f); lastError = "tower-oom"; return false; }
        for (DWORD i = 0; i < V; ++i) {
            const size_t o = size_t(i) * 8;
            float pos[3], nrm[3], uv[2];
            for (int k = 0; k < 3; ++k) {
                pos[k] = w00 * f00[o + k] + w10 * f10[o + k] + w01 * f01[o + k] + w11 * f11[o + k];
                nrm[k] = w00 * f00[o + 3 + k] + w10 * f10[o + 3 + k] + w01 * f01[o + 3 + k] + w11 * f11[o + 3 + k];
            }
            const float nlen = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
            if (nlen > 1e-12f) { nrm[0] /= nlen; nrm[1] /= nlen; nrm[2] /= nlen; }
            else { nrm[0] = 0.f; nrm[1] = 1.f; nrm[2] = 0.f; }
            uv[0] = w00 * f00[o + 6] + w10 * f10[o + 6] + w01 * f01[o + 6] + w11 * f11[o + 6];
            uv[1] = w00 * f00[o + 7] + w10 * f10[o + 7] + w01 * f01[o + 7] + w11 * f11[o + 7];
            PackVertex40(cc.towerVerts.data() + size_t(i) * kVertexStride, pos, nrm, colour, uv);
        }
    }

    // 2. Five Radial Arms (component 2): 1D alignment morph + exact arm Y-rotation + 3-pass binomial spline terrain fit.
    {
        const ComponentMeta& cm = pack.comp[2];
        const unsigned p0 = unsigned(j0);
        const unsigned p1 = unsigned(j1);
        const float w0 = 1.f - wy;
        const float w1 = wy;

        std::vector<float> a0, a1;
        if (!ReadPoseFromFile(f, cm, p0, a0)) { fclose(f); lastError = "arm-read-0"; return false; }
        const float* fa0 = a0.data();
        const float* fa1 = fa0;
        if (w1 > 1e-6f && p1 != p0) {
            if (!ReadPoseFromFile(f, cm, p1, a1)) { fclose(f); lastError = "arm-read-1"; return false; }
            fa1 = a1.data();
        }

        const DWORD V = cm.desc.totalVerts;
        std::vector<float> canon(size_t(V) * 8);
        for (DWORD i = 0; i < V; ++i) {
            const size_t o = size_t(i) * 8;
            for (int k = 0; k < 3; ++k) {
                canon[o + k] = w0 * fa0[o + k] + w1 * fa1[o + k];
                canon[o + 3 + k] = w0 * fa0[o + 3 + k] + w1 * fa1[o + 3 + k];
            }
            const float nlen = std::sqrt(canon[o + 3] * canon[o + 3] + canon[o + 4] * canon[o + 4] + canon[o + 5] * canon[o + 5]);
            if (nlen > 1e-12f) { canon[o + 3] /= nlen; canon[o + 4] /= nlen; canon[o + 5] /= nlen; }
            else { canon[o + 3] = 0.f; canon[o + 4] = 1.f; canon[o + 5] = 0.f; }
            canon[o + 6] = w0 * fa0[o + 6] + w1 * fa1[o + 6];
            canon[o + 7] = w0 * fa0[o + 7] + w1 * fa1[o + 7];
        }

        const float evilFrac = Clamp01((0.5f - align01) * 2.f);
        static constexpr int kArmSamples = 33; // r = 10..42 in 1.0u increments

        for (unsigned armIdx = 0; armIdx < kNumArms; ++armIdx) {
            try { cc.armVerts[armIdx].resize(size_t(V) * kVertexStride); } catch (...) { fclose(f); lastError = "arm-oom"; return false; }
            const float ang = pack.header.armAnglesRad[armIdx];
            const float ca = std::cos(ang), sa = std::sin(ang);

            float dySpline[kArmSamples] = {};
            if (terrainFitOn) {
                for (int k = 0; k < kArmSamples; ++k) {
                    const float r = 10.f + float(k);
                    if (r <= 12.f) { dySpline[k] = 0.f; continue; }
                    const float lx = r * ca, lz = r * sa;
                    const float worldX = lx * world._11 + lz * world._31 + world._41;
                    const float worldZ = lx * world._13 + lz * world._33 + world._43;
                    dySpline[k] = SampleGroundDelta(worldX, worldZ, world._42);
                }
                // 3-pass binomial smoothing [0.25, 0.50, 0.25] to eliminate stepped terrain kinks.
                for (int pass = 0; pass < 3; ++pass) {
                    float tmp[kArmSamples];
                    tmp[0] = 0.f;
                    tmp[kArmSamples - 1] = 0.25f * dySpline[kArmSamples - 2] + 0.75f * dySpline[kArmSamples - 1];
                    for (int k = 1; k + 1 < kArmSamples; ++k)
                        tmp[k] = 0.25f * dySpline[k - 1] + 0.50f * dySpline[k] + 0.25f * dySpline[k + 1];
                    memcpy(dySpline, tmp, sizeof(dySpline));
                    dySpline[0] = 0.f;
                    dySpline[1] = 0.f;
                    dySpline[2] = 0.f; // r <= 12.0 locked to base plinth
                }
                for (int k = 0; k < kArmSamples; ++k)
                    dySpline[k] *= Smoothstep(12.f, 16.f, 10.f + float(k));
            }

            unsigned char* dstBase = cc.armVerts[armIdx].data();
            for (DWORD i = 0; i < V; ++i) {
                const float* s8 = canon.data() + size_t(i) * 8;
                const float px = s8[0], py = s8[1], pz = s8[2];
                const float nx = s8[3], ny = s8[4], nz = s8[5];
                float pos[3] = {px * ca - pz * sa, py, px * sa + pz * ca};
                const float nrm[3] = {nx * ca - nz * sa, ny, nx * sa + nz * ca};
                if (terrainFitOn) {
                    const float tw = cm.terrainWeight[i];
                    if (tw > 1e-5f) {
                        const float r = std::sqrt(pos[0] * pos[0] + pos[2] * pos[2]);
                        const float u = (std::min)(float(kArmSamples - 1), (std::max)(0.f, r - 10.f));
                        const int k0 = (std::min)(kArmSamples - 2, int(u));
                        const float f0 = u - float(k0);
                        const float dy = dySpline[k0] * (1.f - f0) + dySpline[k0 + 1] * f0;
                        // Evil scorpion claws stay anchored at the root and curl cleanly skyward.
                        const float curlKeep = 1.f - evilFrac * Smoothstep(14.f, 22.f, r);
                        pos[1] += dy * tw * curlKeep * invScaleY;
                    }
                }
                PackVertex40(dstBase + size_t(i) * kVertexStride, pos, nrm, colour, s8 + 6);
            }
        }
    }

    // 3. Creature Pen (component 3): 1D alignment morph + smooth 2D polar binomial terrain grid.
    {
        const ComponentMeta& cm = pack.comp[3];
        const unsigned p0 = unsigned(j0);
        const unsigned p1 = unsigned(j1);
        const float w0 = 1.f - wy;
        const float w1 = wy;

        std::vector<float> q0, q1;
        if (!ReadPoseFromFile(f, cm, p0, q0)) { fclose(f); lastError = "pen-read-0"; return false; }
        const float* fq0 = q0.data();
        const float* fq1 = fq0;
        if (w1 > 1e-6f && p1 != p0) {
            if (!ReadPoseFromFile(f, cm, p1, q1)) { fclose(f); lastError = "pen-read-1"; return false; }
            fq1 = q1.data();
        }

        static constexpr int kPenAngles = 36;
        static constexpr int kPenRadii = 8; // r = 14..42 step 4u
        float penGrid[kPenAngles][kPenRadii] = {};
        if (terrainFitOn) {
            constexpr float kTwoPi = 6.28318530718f;
            for (int ai = 0; ai < kPenAngles; ++ai) {
                const float th = float(ai) * (kTwoPi / float(kPenAngles));
                const float ct = std::cos(th), st = std::sin(th);
                for (int ri = 0; ri < kPenRadii; ++ri) {
                    const float r = 14.f + float(ri) * 4.f;
                    if (r <= 14.5f) { penGrid[ai][ri] = 0.f; continue; }
                    const float lx = r * ct, lz = r * st;
                    const float worldX = lx * world._11 + lz * world._31 + world._41;
                    const float worldZ = lx * world._13 + lz * world._33 + world._43;
                    penGrid[ai][ri] = SampleGroundDelta(worldX, worldZ, world._42);
                }
            }
            for (int pass = 0; pass < 3; ++pass) {
                float tmp[kPenAngles][kPenRadii];
                for (int ai = 0; ai < kPenAngles; ++ai) {
                    const int am = (ai + kPenAngles - 1) % kPenAngles;
                    const int ap = (ai + 1) % kPenAngles;
                    for (int ri = 0; ri < kPenRadii; ++ri) {
                        const float angSmooth = 0.25f * penGrid[am][ri] + 0.50f * penGrid[ai][ri] + 0.25f * penGrid[ap][ri];
                        tmp[ai][ri] = angSmooth;
                    }
                }
                for (int ai = 0; ai < kPenAngles; ++ai) {
                    penGrid[ai][0] = 0.f;
                    penGrid[ai][kPenRadii - 1] = 0.25f * tmp[ai][kPenRadii - 2] + 0.75f * tmp[ai][kPenRadii - 1];
                    for (int ri = 1; ri + 1 < kPenRadii; ++ri)
                        penGrid[ai][ri] = 0.25f * tmp[ai][ri - 1] + 0.50f * tmp[ai][ri] + 0.25f * tmp[ai][ri + 1];
                }
            }
        }

        const DWORD V = cm.desc.totalVerts;
        try { cc.penVerts.resize(size_t(V) * kVertexStride); } catch (...) { fclose(f); lastError = "pen-oom"; return false; }
        unsigned char* dstBase = cc.penVerts.data();
        constexpr float kTwoPi = 6.28318530718f;
        for (DWORD i = 0; i < V; ++i) {
            const size_t o = size_t(i) * 8;
            float pos[3], nrm[3], uv[2];
            for (int k = 0; k < 3; ++k) {
                pos[k] = w0 * fq0[o + k] + w1 * fq1[o + k];
                nrm[k] = w0 * fq0[o + 3 + k] + w1 * fq1[o + 3 + k];
            }
            const float nlen = std::sqrt(nrm[0] * nrm[0] + nrm[1] * nrm[1] + nrm[2] * nrm[2]);
            if (nlen > 1e-12f) { nrm[0] /= nlen; nrm[1] /= nlen; nrm[2] /= nlen; }
            else { nrm[0] = 0.f; nrm[1] = 1.f; nrm[2] = 0.f; }
            uv[0] = w0 * fq0[o + 6] + w1 * fq1[o + 6];
            uv[1] = w0 * fq0[o + 7] + w1 * fq1[o + 7];
            if (terrainFitOn) {
                const float tw = cm.terrainWeight[i];
                if (tw > 1e-5f) {
                    const float r = std::sqrt(pos[0] * pos[0] + pos[2] * pos[2]);
                    float ang = std::atan2(pos[2], pos[0]);
                    if (ang < 0.f) ang += kTwoPi;
                    const float af = ang * (float(kPenAngles) / kTwoPi);
                    const int a0i = int(af) % kPenAngles;
                    const int a1i = (a0i + 1) % kPenAngles;
                    const float fa = af - std::floor(af);
                    const float rf = (std::min)(float(kPenRadii - 1), (std::max)(0.f, (r - 14.f) * 0.25f));
                    const int r0i = (std::min)(kPenRadii - 2, int(rf));
                    const float fr = rf - float(r0i);
                    const float d0 = penGrid[a0i][r0i] * (1.f - fa) + penGrid[a1i][r0i] * fa;
                    const float d1 = penGrid[a0i][r0i + 1] * (1.f - fa) + penGrid[a1i][r0i + 1] * fa;
                    const float dy = d0 * (1.f - fr) + d1 * fr;
                    pos[1] += dy * tw * invScaleY;
                }
            }
            PackVertex40(dstBase + size_t(i) * kVertexStride, pos, nrm, colour, uv);
        }
    }

    fclose(f);

    cc.valid = true;
    cc.size01 = size01;
    cc.align01 = align01;
    cc.x0 = world._41;
    cc.y0 = world._42;
    cc.z0 = world._43;
    cc.w11 = world._11;
    cc.w13 = world._13;
    cc.w22 = world._22;
    cc.style = style;
    cc.step = static_cast<unsigned>((std::min)(8, (std::max)(0, int(std::lround(align01 * 8.f)))));
    cc.worshipMesh = worshipSyncOn ? worshipMesh : 0;
    cc.vertColour = colour;

    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);
    const double ms = freq.QuadPart > 0 ? double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(freq.QuadPart) : 0.0;
    InterlockedIncrement(&rebuildCount);
    Log("{\"event\":\"temple-option-a-rebuild\",\"frame\":%ld,\"object\":\"%08lx\",\"style\":%u,\"step\":%u,"
        "\"size\":%.4f,\"align\":%.4f,\"at\":[%.2f,%.2f,%.2f],\"worship_mesh\":\"%08lx\",\"ms\":%.2f}\n",
        Frames, obj, cc.style, cc.step, cc.size01, cc.align01, cc.x0, cc.y0, cc.z0, cc.worshipMesh, ms);
    return true;
}

static HRESULT SubmitComponent(IDirect3DDevice7* device, const ComponentMeta& cm,
                               const std::vector<unsigned char>& verts, unsigned style, unsigned step,
                               D3DPRIMITIVETYPE type, DWORD flags) {
    HRESULT res = D3D_OK;
    for (const BwtoChunkDesc& ch : cm.chunks) {
        IDirectDrawSurface7* proxy = GetProxySurface(device, style, step, ch.materialIndex);
        if (!proxy) return E_FAIL;
        device->SetTexture(0, proxy);
        const void* vPtr = verts.data() + size_t(ch.vertOffset) * kVertexStride;
        WORD* iPtr = const_cast<WORD*>(cm.indices.data() + size_t(ch.indexOffset));
        const HRESULT one = reinterpret_cast<IndexedFn>(OriginalTable[26])(
            device, type, kVertexFvf, const_cast<void*>(vPtr), ch.vertCount, iPtr, ch.indexCount, flags);
        if (FAILED(one)) res = one;
        InterlockedIncrement(&drawnChunks);
    }
    return res;
}

static bool TryDrawInternal(IDirect3DDevice7* device, DWORD vertexCount, DWORD triangleCount, const D3DMATRIX& world,
                            const D3DMATRIX* viewOverride, const D3DMATRIX* projOverride,
                            D3DPRIMITIVETYPE type, DWORD flags, HRESULT& result) {
    if (!enabled) return false;

    DWORD obj = 0, vtable = 0;
    if (!SafeCopy(&obj, reinterpret_cast<const void*>(0x00EA1AE8), 4) || !obj) return false;
    if (!SafeCopy(&vtable, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj)), 4) || vtable != kCitadelVtable)
        return false;

    // Never intercept construction scaffold (0,0) or untextured shadow hull (1,0).
    if ((vertexCount == 448 && triangleCount == 224) || (vertexCount == 123 && triangleCount == 68))
        return false;

    // Construction stages (built_percent < 1.0) pass through untouched for 0x85C7F0 + temple_scaffold.usda.
    float builtPercent = 1.f;
    if (!SafeCopy(&builtPercent, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj) + 0x9C), 4) ||
        !std::isfinite(builtPercent) || builtPercent < 0.999f)
        return false;

    float bakedSize = 0.f, bakedAlign = 0.5f;
    DWORD playerSkin = 0, worshipMesh = 0;
    if (!SafeCopy(&bakedSize, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj) + 0x84), 4) ||
        !SafeCopy(&bakedAlign, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj) + 0x90), 4) ||
        !SafeCopy(&playerSkin, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj) + 0xA8), 4) ||
        !SafeCopy(&worshipMesh, reinterpret_cast<const void*>(static_cast<uintptr_t>(obj) + 0xAC), 4)) {
        InterlockedIncrement(&refusedDraws);
        lastError = "citadel-read-failed";
        return false;
    }
    if (!std::isfinite(bakedSize) || !std::isfinite(bakedAlign) ||
        !std::isfinite(world._41) || !std::isfinite(world._42) || !std::isfinite(world._43)) {
        InterlockedIncrement(&refusedDraws);
        lastError = "citadel-nonfinite";
        return false;
    }

    if (!EnsurePackLoaded()) {
        InterlockedIncrement(&refusedDraws);
        return false;
    }

    CitadelCache& cc = citadels[obj];
    cc.lastSeenFrame = Frames;

    // Already submitted this citadel's complete Option-A geometry on its first main primitive this frame:
    // swallow the remaining 14 original submesh primitives cleanly.
    if (cc.drawnFrame == Frames) {
        result = D3D_OK;
        InterlockedIncrement(&swallowedDraws);
        return true;
    }

    float size01 = (std::min)(0.9999f, (std::max)(0.f, bakedSize));
    float align01 = (std::min)(0.9999f, (std::max)(0.f, bakedAlign));
    if (forceSize >= 0.f) size01 = (std::min)(0.9999f, forceSize);
    if (forceSweepTo > forceSweepFrom) {
        const LONG cf = bw_capture::CameraFrameNow();
        if (cf >= forceSweepFrom && cf <= forceSweepTo) {
            const float t = float(cf - forceSweepFrom) / float(forceSweepTo - forceSweepFrom);
            align01 = (std::min)(0.9999f, (std::max)(0.f, t));
        }
    }
    if (!morphOn) {
        size01 = (std::min)(0.9999f, std::round(size01 * 2.f) * 0.5f);
        align01 = (std::min)(0.9999f, std::round(align01 * 4.f) * 0.25f);
    }
    const unsigned style = (forceStyle >= 0 && forceStyle < int(kNumStyles)) ? unsigned(forceStyle) : (playerSkin & 3u);
    const unsigned step = static_cast<unsigned>((std::min)(8, (std::max)(0, int(std::lround(align01 * 8.f)))));
    const DWORD colour = ActiveVertexColour();

    const bool needRebuild = !cc.valid ||
        std::abs(size01 - cc.size01) > 1e-4f ||
        std::abs(align01 - cc.align01) > 1e-4f ||
        std::abs(world._41 - cc.x0) > 0.05f ||
        std::abs(world._42 - cc.y0) > 0.05f ||
        std::abs(world._43 - cc.z0) > 0.05f ||
        std::abs(world._11 - cc.w11) > 1e-3f ||
        std::abs(world._13 - cc.w13) > 1e-3f ||
        std::abs(world._22 - cc.w22) > 1e-3f ||
        cc.vertColour != colour;

    if (needRebuild) {
        if (!RebuildCitadel(cc, obj, size01, align01, style, worshipMesh, world)) {
            InterlockedIncrement(&refusedDraws);
            return false;
        }
    } else {
        cc.style = style;
        cc.step = step;
        cc.worshipMesh = worshipSyncOn ? worshipMesh : 0;
    }

    // Save all D3D7 transforms, render states, and texture stage states before submitting.
    D3DMATRIX savedWorld, savedView, savedProjection;
    DWORD savedLighting = 0, savedColorVertex = 0, savedDiffuseSrc = 0;
    DWORD savedBlend = 0, savedAlphaTest = 0, savedZEnable = 0, savedZWrite = 0, savedCull = 0, savedTfactor = 0;
    IDirectDrawSurface7* savedTex0 = nullptr;
    static const D3DTEXTURESTAGESTATETYPE stageKeys[6] = {
        D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2,
        D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2
    };
    DWORD stageWas[2][6] = {};

    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView)) ||
        FAILED(device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection)) ||
        FAILED(device->GetRenderState(D3DRENDERSTATE_LIGHTING, &savedLighting))) {
        InterlockedIncrement(&refusedDraws);
        lastError = "device-query";
        return false;
    }
    device->GetRenderState(D3DRENDERSTATE_COLORVERTEX, &savedColorVertex);
    device->GetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, &savedDiffuseSrc);
    device->GetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, &savedBlend);
    device->GetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, &savedAlphaTest);
    device->GetRenderState(D3DRENDERSTATE_ZENABLE, &savedZEnable);
    device->GetRenderState(D3DRENDERSTATE_ZWRITEENABLE, &savedZWrite);
    device->GetRenderState(D3DRENDERSTATE_CULLMODE, &savedCull);
    device->GetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, &savedTfactor);
    device->GetTexture(0, &savedTex0);
    for (int st = 0; st < 2; ++st)
        for (int k = 0; k < 6; ++k)
            device->GetTextureStageState(DWORD(st), stageKeys[k], &stageWas[st][k]);

    D3DMATRIX drawWorld = world;
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &drawWorld);
    if (viewOverride) {
        D3DMATRIX view = *viewOverride;
        device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    }
    if (projOverride) {
        D3DMATRIX projection = *projOverride;
        reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
    }
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    device->SetRenderState(D3DRENDERSTATE_COLORVERTEX, TRUE);
    device->SetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DMCS_COLOR1);
    device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
    device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, TRUE);
    device->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, 0xFFFFFFFFu);

    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    HRESULT hr = SubmitComponent(device, pack.comp[0], pack.baseVerts, cc.style, cc.step, type, flags);
    if (SUCCEEDED(hr)) hr = SubmitComponent(device, pack.comp[1], cc.towerVerts, cc.style, cc.step, type, flags);
    for (unsigned armIdx = 0; SUCCEEDED(hr) && armIdx < kNumArms; ++armIdx)
        hr = SubmitComponent(device, pack.comp[2], cc.armVerts[armIdx], cc.style, cc.step, type, flags);
    if (SUCCEEDED(hr)) hr = SubmitComponent(device, pack.comp[3], cc.penVerts, cc.style, cc.step, type, flags);

    // Restore exact device state.
    for (int st = 0; st < 2; ++st)
        for (int k = 0; k < 6; ++k)
            device->SetTextureStageState(DWORD(st), stageKeys[k], stageWas[st][k]);
    device->SetTexture(0, savedTex0);
    if (savedTex0) savedTex0->Release();
    device->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, savedTfactor);
    device->SetRenderState(D3DRENDERSTATE_CULLMODE, savedCull);
    device->SetRenderState(D3DRENDERSTATE_ZWRITEENABLE, savedZWrite);
    device->SetRenderState(D3DRENDERSTATE_ZENABLE, savedZEnable);
    device->SetRenderState(D3DRENDERSTATE_ALPHATESTENABLE, savedAlphaTest);
    device->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, savedBlend);
    device->SetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, savedDiffuseSrc);
    device->SetRenderState(D3DRENDERSTATE_COLORVERTEX, savedColorVertex);
    device->SetRenderState(D3DRENDERSTATE_LIGHTING, savedLighting);
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &savedWorld);
    if (viewOverride) device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    if (projOverride) device->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);

    if (FAILED(hr)) {
        InterlockedIncrement(&refusedDraws);
        lastError = "submit-failed";
        return false;
    }

    cc.drawnFrame = Frames;
    result = D3D_OK;
    InterlockedIncrement(&drawnCitadels);
    InterlockedIncrement(&AdaptedCalls);
    return true;
}

static bool TryDraw(IDirect3DDevice7* device, DWORD vertexCount, DWORD triangleCount, const D3DMATRIX& world,
                    const CpuCamera& cpu, D3DPRIMITIVETYPE type, DWORD flags, HRESULT& result) {
    const D3DMATRIX view = cpu.View();
    const D3DMATRIX proj = cpu.Projection();
    return TryDrawInternal(device, vertexCount, triangleCount, world, &view, &proj, type, flags, result);
}

static bool TryDrawVb(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD vertexCount, DWORD indexCount,
                      DWORD flags, HRESULT& result) {
    if (!enabled || type != D3DPT_TRIANGLELIST || (indexCount % 3) != 0) return false;
    D3DMATRIX vbWorld = {};
    if (FAILED(device->GetTransform(D3DTRANSFORMSTATE_WORLD, &vbWorld))) return false;
    return TryDrawInternal(device, vertexCount, indexCount / 3, vbWorld, nullptr, nullptr, type, flags, result);
}

static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"objects", L"temple_replace", 0, configuration) != 0;
    morphOn = GetPrivateProfileIntW(L"objects", L"temple_morph", 1, configuration) != 0;
    terrainFitOn = GetPrivateProfileIntW(L"objects", L"temple_terrain_fit", 1, configuration) != 0;
    worshipSyncOn = GetPrivateProfileIntW(L"objects", L"temple_worship_sync", 1, configuration) != 0;
    forceSweepFrom = 0; forceSweepTo = -1; forceSize = -1.f; forceStyle = -1;
    {
        wchar_t t[64] = {};
        GetPrivateProfileStringW(L"objects", L"temple_force_sweep", L"", t, 64, configuration);
        wchar_t* e = nullptr;
        const long a = wcstol(t, &e, 10);
        if (e != t && *e == L'-') { forceSweepFrom = a; forceSweepTo = wcstol(e + 1, nullptr, 10); }
        GetPrivateProfileStringW(L"objects", L"temple_force_size", L"-1", t, 64, configuration);
        const float fs = float(_wtof(t));
        if (std::isfinite(fs) && fs >= 0.f && fs <= 1.f) forceSize = fs;
        forceStyle = int(GetPrivateProfileIntW(L"objects", L"temple_force_style", -1, configuration));
    }
    wchar_t buf[MAX_PATH] = {};
    GetPrivateProfileStringW(L"objects", L"temple_pack",
        L"rtx-remix\\mods\\buildings-v1\\assets\\temple_option_a\\temple_option_a.bwto",
        buf, MAX_PATH, configuration);
    if (buf[0]) packRelPath = buf;
}

static void LogCounters(LONG frame) {
    for (auto it = citadels.begin(); it != citadels.end();) {
        if (frame - it->second.lastSeenFrame > 600) it = citadels.erase(it);
        else ++it;
    }
    if (!enabled || !LogFile) return;
    Log("{\"event\":\"temple-option-a\",\"frame\":%ld,\"active\":%zu,\"drawn\":%ld,\"chunks\":%ld,"
        "\"swallowed\":%ld,\"rebuilds\":%ld,\"refused\":%ld,\"proxies\":%ld,\"last_error\":\"%s\"}\n",
        frame, citadels.size(), drawnCitadels, drawnChunks, swallowedDraws, rebuildCount, refusedDraws, proxyUploaded, lastError);
}

} // namespace temple_exterior
