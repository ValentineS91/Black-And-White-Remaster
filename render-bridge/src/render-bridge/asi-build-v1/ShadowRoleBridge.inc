// Private opt-in, matched-component integration. Native shadow pixels are never changed.
#include "ShadowRolePins.h"
struct IDirect3DTexture9;
using ShadowRoleQueryFn = HRESULT (WINAPI*)(IDirectDrawSurface7*, IDirect3DTexture9**);
using ShadowRoleAbiFn = uint32_t (WINAPI*)();
using ShadowRoleBeginFn = HRESULT (WINAPI*)(IDirect3DTexture9*, uint32_t, uint64_t*);
using ShadowRoleEndFn = HRESULT (WINAPI*)(uint64_t);
static constexpr uint32_t ShadowRoleAbi = 0x42570101;
static constexpr uint32_t ShadowRoleDecal = 1;
static ShadowRoleQueryFn ShadowRoleQuery = nullptr;
static ShadowRoleBeginFn ShadowRoleBegin = nullptr;
static ShadowRoleEndFn ShadowRoleEnd = nullptr;
static bool ShadowRoleEnabled = false, ShadowRoleReady = false;
static HMODULE ShadowRoleWrapperModule = nullptr, ShadowRoleClientModule = nullptr;
static thread_local unsigned ShadowRoleDepth = 0;
#include "ShadowRoleLogging.inc"

static bool ShadowRoleModuleMatches(HMODULE module, const char* expected) {
    if (!module || !expected || strlen(expected) != 64) return false;
    wchar_t path[MAX_PATH];
    DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    unsigned char buffer[65536], digest[32]; DWORD read = 0;
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    while (ok) {
        if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) { ok = false; break; }
        if (!read) break;
        ok = BCryptHashData(hash, buffer, read, 0) >= 0;
    }
    if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    CloseHandle(file);
    if (!ok) return false;
    char actual[65];
    for (unsigned i = 0; i < 32; ++i) sprintf_s(actual + i * 2, 3, "%02x", digest[i]);
    actual[64] = 0;
    return strcmp(actual, expected) == 0;
}

static void ShadowRoleConfigure(const wchar_t* configuration) {
    ShadowRoleEnabled = GetPrivateProfileIntW(L"diagnostics", L"shadow_role", 0, configuration) != 0;
}

// Called by the existing install worker once a native device exists, before hook publication.
// Successful module references are held for process lifetime; resolution/hashing is never in a draw.
static void ShadowRoleInitialize() {
    if (!ShadowRoleEnabled) return;
    HMODULE wrapper = nullptr, client = nullptr;
    bool ok = GetModuleHandleExW(0, L"dxwrapper.dll", &wrapper) != 0;
    if (ok) ok = GetModuleHandleExW(0, L"d3d9.dll", &client) != 0;
    if (ok) ok = ShadowRoleModuleMatches(wrapper, ShadowRoleWrapperSha256) &&
        ShadowRoleModuleMatches(client, ShadowRoleClientSha256);
    ShadowRoleAbiFn abi = nullptr;
    if (ok) {
        ShadowRoleQuery = reinterpret_cast<ShadowRoleQueryFn>(GetProcAddress(wrapper, "BWGetOwnedSurface7Texture9V1"));
        abi = reinterpret_cast<ShadowRoleAbiFn>(GetProcAddress(client, "RemixBridgeOwnedDrawAbiV1"));
        ShadowRoleBegin = reinterpret_cast<ShadowRoleBeginFn>(GetProcAddress(client, "RemixBridgeBeginOwnedDrawV1"));
        ShadowRoleEnd = reinterpret_cast<ShadowRoleEndFn>(GetProcAddress(client, "RemixBridgeEndOwnedDrawV1"));
        ok = ShadowRoleQuery && abi && ShadowRoleBegin && ShadowRoleEnd && abi() == ShadowRoleAbi;
    }
    if (ok) {
        ShadowRoleWrapperModule = wrapper; ShadowRoleClientModule = client;
        ShadowRoleReady = true;
    } else {
        ShadowRoleQuery = nullptr; ShadowRoleBegin = nullptr; ShadowRoleEnd = nullptr;
        if (client) FreeLibrary(client);
        if (wrapper) FreeLibrary(wrapper);
    }
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"shadow-role-components\",\"ready\":%s,\"abi\":%u,\"role\":1,"
            "\"wrapper_sha256\":\"%s\",\"client_sha256\":\"%s\",\"pixels_changed\":false}\n",
            ok ? "true" : "false", ShadowRoleAbi, ShadowRoleWrapperSha256, ShadowRoleClientSha256);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}

struct ShadowRoleContext {
    IDirectDrawSurface7* surface;
    IDirect3DTexture9* texture;
    uint64_t token;
    bool ownsDepth;
    ShadowRoleDiagnostic diagnostic;
};

static __declspec(noinline) void ShadowRolePrepare(ShadowRoleContext& context, IDirect3DDevice7* device,
        D3DPRIMITIVETYPE type, DWORD fvf, const void* vertices, DWORD count, DWORD indexCount, void* caller) {
    // First added helper call saves legacy FP and output-error state, before zeroing/reading identities.
    ShadowOwnerGuard guard;
    memset(&context, 0, sizeof(context));
    context.diagnostic.caller = caller;
    if (!ShadowRoleEnabled || !ShadowRoleReady) return;
    if (ShadowRoleDepth) {
        const HRESULT hr = ShadowRoleBegin(nullptr, 0, &context.token);
        context.diagnostic.beginCalled = true; context.diagnostic.beginResult = hr;
        ShadowRoleRecord("nested-suppression", hr, context.token, &context.diagnostic);
        return;
    }
    if (!device ||
        type != D3DPT_TRIANGLELIST || reinterpret_cast<uintptr_t>(caller) != 0x82f919 ||
        reinterpret_cast<uintptr_t>(vertices) != 0xe437e0 || fvf != 0x1c4 ||
        !count || count > 4096 || !indexCount || indexCount > 65536) return;
    ++ShadowRoleDepth; context.ownsDepth = true;
    ShadowOwnerRead read; shadow_owner::Identity before, after;
    auto reason = shadow_owner::Identify(read, ShadowOwnerRootAddress, ShadowOwnerMaterialAddress, before);
    ShadowRoleNoteIdentity(context.diagnostic, before, false);
    if (reason != shadow_owner::Reason::Accepted) {
        ShadowRoleRecord(shadow_owner::Name(reason), S_FALSE, 0, &context.diagnostic); return;
    }
    IDirectDrawSurface7* surface = nullptr;
    HRESULT hr = device->GetTexture(0, &surface);
    context.diagnostic.getterCalled = true; context.diagnostic.getterResult = hr; context.diagnostic.boundSurface = surface;
    if (SUCCEEDED(hr) && surface) context.surface = surface;
    if (FAILED(hr) || !surface || reinterpret_cast<uintptr_t>(surface) != before.surface) {
        ShadowRoleRecord("surface-mismatch", hr, 0, &context.diagnostic); return;
    }
    DDSURFACEDESC2 descriptor = {}; descriptor.dwSize = sizeof(descriptor);
    hr = surface->GetSurfaceDesc(&descriptor);
    auto& note = context.diagnostic;
    note.descriptorCalled = true; note.descriptorResult = hr;
    note.width = descriptor.dwWidth; note.height = descriptor.dwHeight; note.descriptorFlags = descriptor.dwFlags;
    note.caps = descriptor.ddsCaps.dwCaps; note.caps2 = descriptor.ddsCaps.dwCaps2;
    note.pixelFlags = descriptor.ddpfPixelFormat.dwFlags; note.bits = descriptor.ddpfPixelFormat.dwRGBBitCount;
    note.redMask = descriptor.ddpfPixelFormat.dwRBitMask; note.greenMask = descriptor.ddpfPixelFormat.dwGBitMask;
    note.blueMask = descriptor.ddpfPixelFormat.dwBBitMask; note.alphaMask = descriptor.ddpfPixelFormat.dwRGBAlphaBitMask;
    if (FAILED(hr) || !ShadowOwnerDescriptor(descriptor)) {
        ShadowRoleRecord("descriptor", hr, 0, &context.diagnostic); return;
    }
    reason = shadow_owner::Identify(read, ShadowOwnerRootAddress, ShadowOwnerMaterialAddress, after);
    ShadowRoleNoteIdentity(context.diagnostic, after, true);
    if (reason != shadow_owner::Reason::Accepted || memcmp(&before, &after, sizeof(before))) {
        ShadowRoleRecord("identity-changed", S_FALSE, 0, &context.diagnostic); return;
    }
    IDirect3DTexture9* texture = nullptr;
    hr = ShadowRoleQuery(surface, &texture);
    context.diagnostic.backendCalled = true; context.diagnostic.backendResult = hr; context.diagnostic.backendTexture = texture;
    if (SUCCEEDED(hr) && texture) context.texture = texture;
    if (FAILED(hr) || !texture) { ShadowRoleRecord("backend-refused", hr, 0, &context.diagnostic); return; }
    // The client owns extra refs internally. Our query-held texture and getter-held Surface7 remain alive.
    // Nonzero inert/suppression tokens must be ended even when Begin returns refusal.
    hr = ShadowRoleBegin(texture, ShadowRoleDecal, &context.token);
    context.diagnostic.beginCalled = true; context.diagnostic.beginResult = hr;
    ShadowRoleRecord(hr == S_OK && context.token ? "scope-begun" : "scope-refused", hr, context.token, &context.diagnostic);
}

static __declspec(noinline) void ShadowRoleCleanup(ShadowRoleContext& context) {
    // Capture the original draw's output FP/errors; cleanup must not restore its earlier input state.
    ShadowOwnerGuard guard;
    if (context.token) {
        const HRESULT hr = ShadowRoleEnd(context.token);
        if (FAILED(hr)) ShadowRoleRecord("scope-end-refused", hr, context.token, &context.diagnostic);
    }
    if (context.texture) reinterpret_cast<IUnknown*>(context.texture)->Release();
    if (context.surface) context.surface->Release();
    if (context.ownsDepth) --ShadowRoleDepth;
    memset(&context, 0, sizeof(context));
}

struct ShadowRoleLifetime {
    ShadowRoleContext* context;
    ~ShadowRoleLifetime() { ShadowRoleCleanup(*context); }
};

// Other inherited native draw classes get only an inert nested frame, never admission.
struct ShadowRoleNestedScope {
    uint64_t token;
    __declspec(noinline) ShadowRoleNestedScope() {
        if (!ShadowRoleDepth) { token = 0; return; }
        ShadowOwnerGuard guard;
        token = 0;
        const HRESULT hr = ShadowRoleBegin(nullptr, 0, &token);
        ShadowRoleRecord("nested-other-draw-suppression", hr, token);
    }
    __declspec(noinline) ~ShadowRoleNestedScope() {
        if (!token) return;
        ShadowOwnerGuard guard;
        const HRESULT hr = ShadowRoleEnd(token);
        if (FAILED(hr)) ShadowRoleRecord("nested-other-draw-end-refused", hr, token);
    }
};

static __declspec(noinline) void ShadowRoleInitializeContext(ShadowRoleContext& context) {
    ShadowOwnerGuard guard;
    memset(&context, 0, sizeof(context));
}

static __declspec(noinline) HRESULT ShadowRoleIndexed(IDirect3DDevice7* device, D3DPRIMITIVETYPE type, DWORD fvf,
        void* vertices, DWORD count, WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    ShadowRoleContext context; // Deliberately uninitialized until the guarded prepare function.
    ShadowRoleInitializeContext(context);
    ShadowRoleLifetime lifetime = { &context };
    ShadowRolePrepare(context, device, type, fvf, vertices, count, indexCount, caller);
    perf_sections::Mark(perf_sections::MarkShadowPrepare);
    // Exactly the inherited adaptation/forwarding path once. RAII ends scope on normal/exception exits.
    return IndexedAtCaller(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
}
