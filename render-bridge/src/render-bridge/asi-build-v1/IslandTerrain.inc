// Whole-island terrain prototype (terrain approach A).
//
// render-bridge.ini:
//   [island]
//   mesh=terrain\Land1.island     ; relative to the game folder; empty = off
//   suppress=15                   ; bit mask of native landscape passes to skip
//                                 ; (1=0x875574, 2=0x875627 base, 4=0x875810, 8=0x875b9d)
//
// When enabled, native landscape draws (identified by native_landscape_trace_v1)
// selected by `suppress` are not drawn. The first suppressed draw of each scene
// draws the island mesh instead, in world space with the device's current view
// and projection, untextured, coloured per vertex. Mesh file: tools/terrain/build_island_mesh.py.
namespace island_terrain {

struct Vertex { float x, y, z, nx, ny, nz; DWORD diffuse; float u, v; };
static_assert(sizeof(Vertex) == 36, "FVF 0x152 layout");
constexpr DWORD Fvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_TEX1;

// The island's own texture: 8x8 white with one marker texel, so Remix sees a
// stable texture hash (no null-sampler fallback, and a handle for a replacement
// material). Created once through the game's DirectDraw object.
static IDirectDrawSurface7* WhiteTexture = nullptr;
static bool TextureTried = false;
static IDirectDrawSurface7* EnsureTexture(IDirect3DDevice7* device) {
    if (TextureTried) return WhiteTexture;
    TextureTried = true;
    const char* step = "render-target";
    IDirectDrawSurface7* target = nullptr;
    IUnknown* unknown = nullptr;
    IDirectDraw7* draw = nullptr;
    HRESULT hr = device->GetRenderTarget(&target);
    if (SUCCEEDED(hr) && target) {
        step = "dd-interface";
        hr = target->GetDDInterface(reinterpret_cast<void**>(&unknown));
        target->Release();
    }
    if (SUCCEEDED(hr) && unknown) {
        step = "query-dd7";
        hr = unknown->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&draw));
        unknown->Release();
    }
    if (SUCCEEDED(hr) && draw) {
        step = "create-surface";
        DDSURFACEDESC2 desc = {};
        desc.dwSize = sizeof(desc);
        desc.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        desc.dwWidth = desc.dwHeight = 8;
        desc.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        desc.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        desc.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        desc.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_ALPHAPIXELS;
        desc.ddpfPixelFormat.dwRGBBitCount = 32;
        desc.ddpfPixelFormat.dwRBitMask = 0x00FF0000;
        desc.ddpfPixelFormat.dwGBitMask = 0x0000FF00;
        desc.ddpfPixelFormat.dwBBitMask = 0x000000FF;
        desc.ddpfPixelFormat.dwRGBAlphaBitMask = 0xFF000000;
        hr = draw->CreateSurface(&desc, &WhiteTexture, nullptr);
        draw->Release();
    }
    if (SUCCEEDED(hr) && WhiteTexture) {
        step = "lock";
        DDSURFACEDESC2 locked = {};
        locked.dwSize = sizeof(locked);
        hr = WhiteTexture->Lock(nullptr, &locked, DDLOCK_WAIT | DDLOCK_WRITEONLY, nullptr);
        if (SUCCEEDED(hr)) {
            for (DWORD y = 0; y < 8; ++y) {
                DWORD* row = reinterpret_cast<DWORD*>(static_cast<unsigned char*>(locked.lpSurface) + y * locked.lPitch);
                for (DWORD x = 0; x < 8; ++x) row[x] = 0xFFFFFFFFu;
            }
            *static_cast<DWORD*>(locked.lpSurface) = 0xFFFEFDFCu;   // marker texel: unique hash
            WhiteTexture->Unlock(nullptr);
        }
    }
    if (FAILED(hr) || !WhiteTexture) {
        if (WhiteTexture) { WhiteTexture->Release(); WhiteTexture = nullptr; }
    } else {
        step = "ready";
    }
    fprintf(LogFile, "{\"event\":\"island-terrain-texture\",\"step\":\"%s\",\"hr\":\"0x%08lx\"}\n", step, static_cast<unsigned long>(hr));
    fflush(LogFile);
    return WhiteTexture;
}

struct Chunk { std::vector<Vertex> vertices; std::vector<WORD> indices; };
static std::vector<Chunk> Chunks;
static bool enabled = false;
static DWORD suppressMask = 15;
static DWORD stateMode = 2;      // 2 = late draw at EndScene (default); 0 = at first landscape draw; 1 = 0 with untextured state
static D3DMATRIX SceneView = {}, SceneProjection = {};
static LONG pendingScene = -1;
static DWORD maxTriangles = 0;   // 0 = whole mesh; otherwise draw only the first N triangles (diagnostic)
static LONG lastScene = -1;
static volatile LONG drawnScenes = 0, suppressedDraws = 0, failedDraws = 0;

static void Configure(const wchar_t* configuration) {
    wchar_t relative[MAX_PATH] = {};
    GetPrivateProfileStringW(L"island", L"mesh", L"", relative, MAX_PATH, configuration);
    suppressMask = GetPrivateProfileIntW(L"island", L"suppress", 15, configuration) & 15u;
    maxTriangles = GetPrivateProfileIntW(L"island", L"max_triangles", 0, configuration);
    stateMode = GetPrivateProfileIntW(L"island", L"state_mode", 2, configuration);
    if (!relative[0]) return;
    wchar_t path[MAX_PATH] = {};
    wcscpy_s(path, configuration);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), relative) != 0) return;
    FILE* file = _wfsopen(path, L"rb", _SH_DENYNO);
    const char* refusal = "unreadable";
    if (file) {
        char magic[4] = {};
        DWORD version = 0, count = 0;
        refusal = "bad-header";
        if (fread(magic, 1, 4, file) == 4 && !memcmp(magic, "BWIS", 4) && fread(&version, 4, 1, file) == 1 &&
            version == 2 && fread(&count, 4, 1, file) == 1 && count > 0 && count < 64) {
            refusal = nullptr;
            for (DWORD c = 0; c < count && !refusal; ++c) {
                DWORD vertices = 0, indices = 0;
                Chunk chunk;
                if (fread(&vertices, 4, 1, file) != 1 || fread(&indices, 4, 1, file) != 1 ||
                    !vertices || vertices > 65535 || !indices || indices % 3) { refusal = "bad-chunk"; break; }
                chunk.vertices.resize(vertices);
                chunk.indices.resize(indices + (indices & 1));
                if (fread(chunk.vertices.data(), sizeof(Vertex), vertices, file) != vertices ||
                    fread(chunk.indices.data(), 2, chunk.indices.size(), file) != chunk.indices.size()) { refusal = "truncated"; break; }
                chunk.indices.resize(indices);
                for (WORD index : chunk.indices) if (index >= vertices) { refusal = "index-range"; break; }
                Chunks.push_back(std::move(chunk));
            }
        }
        fclose(file);
    }
    enabled = !refusal && !Chunks.empty();
    if (!enabled) Chunks.clear();
    fprintf(LogFile, "{\"event\":\"island-terrain\",\"mesh\":\"%ls\",\"enabled\":%s,\"chunks\":%u,\"suppress\":%lu,\"refusal\":\"%s\"}\n",
        path, enabled ? "true" : "false", unsigned(Chunks.size()), suppressMask, refusal ? refusal : "");
    fflush(LogFile);
}

static void LogMatrices(IDirect3DDevice7* device) {
    D3DMATRIX m[3] = {};
    const D3DTRANSFORMSTATETYPE kinds[3] = {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_VIEW, D3DTRANSFORMSTATE_PROJECTION};
    const char* names[3] = {"world", "view", "projection"};
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"island-terrain-matrices\",\"scene\":%ld", Frames);
    for (int k = 0; k < 3; ++k) {
        const HRESULT hr = device->GetTransform(kinds[k], &m[k]);
        const float* f = &m[k]._11;
        fprintf(LogFile, ",\"%s\":{\"hr\":%ld,\"m\":[", names[k], hr);
        for (int i = 0; i < 16; ++i) fprintf(LogFile, "%s%.5g", i ? "," : "", f[i]);
        fprintf(LogFile, "]}");
    }
    fprintf(LogFile, "}\n");
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}

static void Draw(IDirect3DDevice7* device) {
    if (drawnScenes < 3 || drawnScenes == 600) LogMatrices(device);
    if (stateMode == 2 || stateMode == 3) {
        // Late draw (EndScene for mode 2, first draw after the landscape pass for
        // mode 3) with the main camera recorded during the landscape pass. The
        // landscape draw, so a game draw has already given Remix its main camera.
        // EndScene follows the interface, so every state an opaque surface needs
        // is set explicitly (depth on, no blending, untextured vertex colour).
        D3DMATRIX world = {}, view = {}, projection = {}, identity = {};
        identity._11 = identity._22 = identity._33 = identity._44 = 1;
        const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_CULLMODE,
            D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ZENABLE,
            D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC, D3DRENDERSTATE_FOGENABLE};
        const DWORD wanted[] = {FALSE, D3DCULL_NONE, FALSE, FALSE, TRUE, TRUE, D3DCMP_LESSEQUAL, FALSE};
        constexpr int StateCount = sizeof(states) / sizeof(states[0]);
        DWORD saved[StateCount] = {};
        IDirectDrawSurface7* islandTexture = EnsureTexture(device);
        const D3DTEXTURESTAGESTATETYPE stages[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_TEXCOORDINDEX};
        const DWORD stageTextured[] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0};
        const DWORD stageUntextured[] = {D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_TEXTURE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0};
        const DWORD* stageWanted = islandTexture ? stageTextured : stageUntextured;
        constexpr int StageCount = sizeof(stages) / sizeof(stages[0]);
        DWORD stageSaved[StageCount] = {}, stage1 = D3DTOP_DISABLE;
        IDirectDrawSurface7* texture = nullptr;
        device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        device->GetTransform(D3DTRANSFORMSTATE_VIEW, &view);
        device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection);
        for (int i = 0; i < StateCount; ++i) device->GetRenderState(states[i], &saved[i]);
        for (int i = 0; i < StageCount; ++i) device->GetTextureStageState(0, stages[i], &stageSaved[i]);
        device->GetTextureStageState(1, D3DTSS_COLOROP, &stage1);
        device->GetTexture(0, &texture);

        device->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
        device->SetTransform(D3DTRANSFORMSTATE_VIEW, &SceneView);
        reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &SceneProjection);
        for (int i = 0; i < StateCount; ++i) device->SetRenderState(states[i], wanted[i]);
        for (int i = 0; i < StageCount; ++i) device->SetTextureStageState(0, stages[i], stageWanted[i]);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTexture(0, islandTexture);
        for (auto& chunk : Chunks)
            if (FAILED(reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, Fvf,
                    chunk.vertices.data(), DWORD(chunk.vertices.size()), chunk.indices.data(), DWORD(chunk.indices.size()), 0)))
                InterlockedIncrement(&failedDraws);
        device->SetTexture(0, texture);
        if (texture) texture->Release();
        device->SetTextureStageState(1, D3DTSS_COLOROP, stage1);
        for (int i = 0; i < StageCount; ++i) device->SetTextureStageState(0, stages[i], stageSaved[i]);
        for (int i = 0; i < StateCount; ++i) device->SetRenderState(states[i], saved[i]);
        reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
        device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
        device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        return;
    }
    if (stateMode == 0) {
        D3DMATRIX world = {}, identity = {}, projection = {};
        identity._11 = identity._22 = identity._33 = identity._44 = 1;
        DWORD lighting = 0;
        // Drawn in place of the first landscape draw, set up exactly like a
        // converted draw (ConvertedDraw::Prepare): world identity, lighting off,
        // the game's CPU camera as view and projection, everything else as the
        // native terrain draw left it.
        D3DMATRIX view = {};
        device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        device->GetTransform(D3DTRANSFORMSTATE_VIEW, &view);
        device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &projection);
        device->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
        const CpuCamera cpu = CpuCamera::Read();
        if (!cpu.valid) return;
        D3DMATRIX cpuView = cpu.View(), cpuProjection = cpu.Projection();
        device->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
        device->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
        reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
        device->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        for (auto& chunk : Chunks) {
            DWORD indexCount = DWORD(chunk.indices.size()), vertexCount = DWORD(chunk.vertices.size());
            if (maxTriangles && indexCount > maxTriangles * 3) {
                indexCount = maxTriangles * 3;
                WORD highest = 0;
                for (DWORD i = 0; i < indexCount; ++i) if (chunk.indices[i] > highest) highest = chunk.indices[i];
                vertexCount = DWORD(highest) + 1;
            }
            if (FAILED(reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, Fvf,
                    chunk.vertices.data(), vertexCount, chunk.indices.data(), indexCount, 0)))
                InterlockedIncrement(&failedDraws);
        }
        device->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
        reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
        device->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
        device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
        return;
    }
    D3DMATRIX world = {}, identity = {};
    identity._11 = identity._22 = identity._33 = identity._44 = 1;
    const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_CULLMODE,
        D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_ZENABLE,
        D3DRENDERSTATE_ZWRITEENABLE, D3DRENDERSTATE_ZFUNC};
    const DWORD wanted[] = {FALSE, D3DCULL_NONE, FALSE, FALSE, TRUE, TRUE, D3DCMP_LESSEQUAL};
    DWORD saved[7] = {};
    // Island texture modulated by vertex colour; untextured vertex colour if the
    // texture could not be created.
    IDirectDrawSurface7* islandTexture = EnsureTexture(device);
    const D3DTEXTURESTAGESTATETYPE stages[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_TEXCOORDINDEX};
    const DWORD stageTextured[] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0};
    const DWORD stageUntextured[] = {D3DTOP_SELECTARG1, D3DTA_DIFFUSE, D3DTA_TEXTURE, D3DTOP_SELECTARG1, D3DTA_DIFFUSE, 0};
    const DWORD* stageWanted = islandTexture ? stageTextured : stageUntextured;
    constexpr int StageCount = sizeof(stages) / sizeof(stages[0]);
    DWORD stageSaved[StageCount] = {}, stage1 = D3DTOP_DISABLE;
    IDirectDrawSurface7* texture = nullptr;

    // Mode 1: at the first landscape draw, CPU camera like converted draws, with a
    // full opaque state so the island is solid textured ground.
    D3DMATRIX savedView = {}, savedProjection = {};
    const CpuCamera cpu = CpuCamera::Read();
    if (!cpu.valid) return;
    D3DMATRIX cpuView = cpu.View(), cpuProjection = cpu.Projection();
    device->GetTransform(D3DTRANSFORMSTATE_WORLD, &world);
    device->GetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    for (int i = 0; i < 7; ++i) device->GetRenderState(states[i], &saved[i]);
    for (int i = 0; i < StageCount; ++i) device->GetTextureStageState(0, stages[i], &stageSaved[i]);
    device->GetTextureStageState(1, D3DTSS_COLOROP, &stage1);
    device->GetTexture(0, &texture);

    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &identity);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &cpuView);
    reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &cpuProjection);
    for (int i = 0; i < 7; ++i) device->SetRenderState(states[i], wanted[i]);
    for (int i = 0; i < StageCount; ++i) device->SetTextureStageState(0, stages[i], stageWanted[i]);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTexture(0, islandTexture);

    for (auto& chunk : Chunks) {
        DWORD indexCount = DWORD(chunk.indices.size());
        DWORD vertexCount = DWORD(chunk.vertices.size());
        if (maxTriangles && indexCount > maxTriangles * 3) {
            indexCount = maxTriangles * 3;
            WORD highest = 0;
            for (DWORD i = 0; i < indexCount; ++i) if (chunk.indices[i] > highest) highest = chunk.indices[i];
            vertexCount = DWORD(highest) + 1;   // vertices are row-ordered, so the prefix is compact
        }
        const HRESULT result = reinterpret_cast<IndexedFn>(OriginalTable[26])(device, D3DPT_TRIANGLELIST, Fvf,
            chunk.vertices.data(), vertexCount, chunk.indices.data(), indexCount, 0);
        if (FAILED(result)) InterlockedIncrement(&failedDraws);
    }

    device->SetTexture(0, texture);
    if (texture) texture->Release();
    device->SetTextureStageState(1, D3DTSS_COLOROP, stage1);
    for (int i = 0; i < StageCount; ++i) device->SetTextureStageState(0, stages[i], stageSaved[i]);
    for (int i = 0; i < 7; ++i) device->SetRenderState(states[i], saved[i]);
    reinterpret_cast<TransformFn>(OriginalTable[11])(device, D3DTRANSFORMSTATE_PROJECTION, &savedProjection);
    device->SetTransform(D3DTRANSFORMSTATE_VIEW, &savedView);
    device->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
}

// Diagnostic: which render target is bound at a given point (first few scenes).
static void LogTarget(IDirect3DDevice7* device, const char* where) {
    static volatile LONG logged = 0;
    if (Frames < 1500 || InterlockedIncrement(&logged) > 24) return;
    IDirectDrawSurface7* target = nullptr;
    DDSURFACEDESC2 desc = {}; desc.dwSize = sizeof(desc);
    if (FAILED(device->GetRenderTarget(&target)) || !target) return;
    target->GetSurfaceDesc(&desc);
    D3DVIEWPORT7 vp = {}; device->GetViewport(&vp);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"island-target\",\"where\":\"%s\",\"frame\":%ld,\"target\":\"%p\",\"size\":[%lu,%lu],\"caps\":\"%08lx\",\"viewport\":[%lu,%lu,%lu,%lu]}\n",
        where, Frames, static_cast<void*>(target), desc.dwWidth, desc.dwHeight, desc.ddsCaps.dwCaps, vp.dwX, vp.dwY, vp.dwWidth, vp.dwHeight);
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
    target->Release();
}

// The game's main landscape pass, not the sea-reflection pass (same camera,
// negated height scale; see reflection_pass in RenderBridge.cpp).
static volatile LONG mirroredSkips = 0;
static bool IsMainCamera() {
    const bool main = !reflection_pass::Active() && CpuCamera::Read().valid;
    if (!main) InterlockedIncrement(&mirroredSkips);
    return main;
}

// Returns true when the native draw was replaced (result in `result`).
static bool Intercept(IDirect3DDevice7* device, void* caller, HRESULT& result) {
    if (!enabled || caller != reinterpret_cast<void*>(0x0082f919)) return false;
    const auto parent = native_landscape_trace_v1::Observe(device, caller);
    if (!parent.valid || !parent.landscapeSubmission) return false;
    const bool suppress = (suppressMask & (1u << (parent.landscapeSubmission - 1))) != 0;
    const LONG scene = Frames;
    if (stateMode == 2 || stateMode == 3) {
        // Record the main camera only, never the mirrored sea-reflection camera.
        LogTarget(device, IsMainCamera() ? "landscape-main" : "landscape-mirrored");
        if (scene != pendingScene && IsMainCamera()) {
            pendingScene = scene;
            // The camera the game used for this scene's terrain, as converted
            // geometry is drawn with it too (CpuCamera in RenderBridge.cpp).
            const CpuCamera cpu = UseCpuCamera ? CpuCamera::Read() : CpuCamera{};
            if (cpu.valid) {
                SceneView = cpu.View();
                SceneProjection = cpu.Projection();
            } else {
                device->GetTransform(D3DTRANSFORMSTATE_VIEW, &SceneView);
                device->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &SceneProjection);
            }
        }
    } else if (scene != lastScene && IsMainCamera()) {
        // Not during the mirrored sea-reflection pass: Remix reflects the island itself.
        lastScene = scene;
        Draw(device);
        const LONG drawn = InterlockedIncrement(&drawnScenes);
        if (drawn == 1 || drawn % 600 == 0) {
            AcquireSRWLockExclusive(&LogLock);
            const CpuCamera c = CpuCamera::Read();
            fprintf(LogFile, "{\"event\":\"island-terrain-drawn\",\"scenes\":%ld,\"suppressed\":%ld,\"failed\":%ld,\"mirrored_skips\":%ld,\"cot\":[%.4f,%.4f],\"det\":%.4f}\n",
                drawn, suppressedDraws, failedDraws, mirroredSkips, c.cotX, c.cotY, c.determinant);
            fflush(LogFile);
            ReleaseSRWLockExclusive(&LogLock);
        }
    }
    if (!suppress) return false;
    InterlockedIncrement(&suppressedDraws);
    result = S_OK;
    return true;
}

// Mode 3: called for every indexed draw that is not a suppressed landscape draw;
// draws the island once, right after the scene's main landscape pass, before
// the interface (where Remix starts its path-tracing pass).
static void AfterLandscape(IDirect3DDevice7* device) {
    if (!enabled || stateMode != 3 || pendingScene != Frames || lastScene == pendingScene) return;
    LogTarget(device, "after-landscape");
    lastScene = pendingScene;
    Draw(device);
    const LONG drawn = InterlockedIncrement(&drawnScenes);
    if (drawn == 1 || drawn % 600 == 0) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"island-terrain-drawn\",\"mode\":\"after-landscape\",\"scenes\":%ld,\"suppressed\":%ld,\"failed\":%ld}\n",
            drawn, suppressedDraws, failedDraws);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}

// Called from EndScene: draws the island once for a scene that had landscape draws.
static void EndScene(IDirect3DDevice7* device) {
    if (enabled) LogTarget(device, "end-scene");
    if (!enabled || stateMode != 2 || pendingScene != Frames || lastScene == pendingScene) return;
    lastScene = pendingScene;
    Draw(device);
    const LONG drawn = InterlockedIncrement(&drawnScenes);
    if (drawn == 1 || drawn % 600 == 0) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"island-terrain-drawn\",\"mode\":\"end-scene\",\"scenes\":%ld,\"suppressed\":%ld,\"failed\":%ld}\n",
            drawn, suppressedDraws, failedDraws);
        fflush(LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}

} // namespace island_terrain

static HRESULT STDMETHODCALLTYPE TraceEndScene(IDirect3DDevice7* device) {
    if (bw_compare::Original()) return reinterpret_cast<BeginFn>(OriginalTable[6])(device);   // [compare] (Compare.inc)
#ifdef BW_WORLD_ADAPTER
    if (forest_trees::distantRange > 0.f && !BWTourGameColour && !interior::Inside())
        forest_trees::FinishOutdoorTrees(device);
#endif
    island_terrain::EndScene(device);
    weather_tools::EndScene(device);   // [weather] (Weather.inc): rain and snow batches, the lightning flash
    ring_glow::Draw(device);   // [effects] ring_glow: the ring's soft glow on the ground (RenderBridge.cpp)
    if (EnableInlandBlock64Fallback) return TraceEndInlandBlock64Scene(device);
    ui_defer::Flush(device);
    return reinterpret_cast<BeginFn>(OriginalTable[6])(device);
}
