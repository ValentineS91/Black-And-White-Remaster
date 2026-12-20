// Included after the frozen native ancestry and role1 helpers. No native patch.
#include "NativeTerrainPolicy.h"
#include "NativeTerrainBodyPins.h"
#include "NativeTerrainComponentPins.h"
#include "TerrainTransportPolicy.h"

namespace native_terrain_owned_v1 {
namespace nl = native_landscape_trace_v1;
namespace policy = bw_native_terrain_v1;
using QueryFn = HRESULT (WINAPI*)(IDirect3DDevice7*, IDirectDrawSurface7*, IDirect3DTexture9**);
static bool enabled = false, ready = false, landscapeBodyValid = false;
static QueryFn query = nullptr;
static ShadowRoleBeginFn begin = nullptr;
static ShadowRoleEndFn end = nullptr;
static HMODULE heldWrapper = nullptr, heldClient = nullptr;
static thread_local unsigned depth = 0;
static volatile LONG logged[4] = {};

static bool LoadedBodyMatches() {
    unsigned char bytes[NativeTerrainBodyBytes], digest[32];
    if (!nl::SafeRead(bytes, reinterpret_cast<const void*>(NativeTerrainBodyAddress), sizeof(bytes))) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    if (ok) ok = BCryptHashData(hash, bytes, sizeof(bytes), 0) >= 0;
    if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return false;
    char actual[65];
    for (unsigned i = 0; i < sizeof(digest); ++i) sprintf_s(actual + 2 * i, 3, "%02x", digest[i]);
    actual[64] = 0;
    return strcmp(actual, NativeTerrainBodySHA256) == 0;
}
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"diagnostics", L"terrain_owned_normal", 0, configuration) == 1;
}
static void Initialize() {
    if (!enabled) return;
    ShadowOwnerGuard guard;
    const uintptr_t image = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    nl::Configure(true, image);
    landscapeBodyValid = image == 0x00400000 && LoadedBodyMatches();
    HMODULE wrapper = nullptr, client = nullptr;
    bool ok = nl::bodyValid && landscapeBodyValid
        && GetModuleHandleExW(0, L"dxwrapper.dll", &wrapper) != 0;
    if (ok) ok = GetModuleHandleExW(0, L"d3d9.dll", &client) != 0;
    if (ok) ok = ShadowRoleModuleMatches(wrapper, NativeTerrainWrapperSHA256)
        && ShadowRoleModuleMatches(client, NativeTerrainClientSHA256);
    ShadowRoleAbiFn abi = nullptr;
    if (ok) {
        query = reinterpret_cast<QueryFn>(GetProcAddress(wrapper, "BWGetOwnedTerrainSurface7Texture9V1"));
        abi = reinterpret_cast<ShadowRoleAbiFn>(GetProcAddress(client, "RemixBridgeOwnedDrawAbiV1"));
        begin = reinterpret_cast<ShadowRoleBeginFn>(GetProcAddress(client, "RemixBridgeBeginOwnedDrawV1"));
        end = reinterpret_cast<ShadowRoleEndFn>(GetProcAddress(client, "RemixBridgeEndOwnedDrawV1"));
        ok = query && abi && begin && end && abi() == bw_terrain_transport_v1::Abi;
    }
    if (ok) { heldWrapper = wrapper; heldClient = client; ready = true; }
    else {
        query = nullptr; begin = nullptr; end = nullptr;
        if (client) FreeLibrary(client);
        if (wrapper) FreeLibrary(wrapper);
    }
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"terrain-owned-components\",\"ready\":%s,\"landscape_body\":%s,\"role\":4,\"wrapper_sha256\":\"%s\",\"client_sha256\":\"%s\"}\n",
            ready ? "true" : "false", landscapeBodyValid ? "true" : "false", NativeTerrainWrapperSHA256, NativeTerrainClientSHA256);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
struct Context {
    IDirectDrawSurface7* surface;
    IDirect3DTexture9* texture;
    uint64_t token;
    bool ownsDepth;
    DWORD parent, outer;
    bool outerRead;
};
static void Record(const char* reason, const Context& c, HRESULT result) {
    if (!LogFile) return;
    // Early cache refusals cannot consume the accepted or ancestry-control slots.
    const unsigned bin = strcmp(reason, "scope-begun") == 0 ? 2u
        : (strcmp(reason, "outer-refused") == 0 ? 0u
        : (strcmp(reason, "other-landscape-pass") == 0 ? 3u : 1u));
    LONG ordinal = logged[bin];
    for (;;) {
        if (ordinal >= 16) return;
        const LONG observed = InterlockedCompareExchange(&logged[bin], ordinal + 1, ordinal);
        if (observed == ordinal) break;
        ordinal = observed;
    }
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-owned-native\",\"reason\":\"%s\",\"frame\":%ld,\"thread\":%lu,\"parent\":%lu,\"outer\":%lu,\"outer_read\":%s,\"token\":%llu,\"result\":%ld,\"role\":4,\"native_pixels_changed\":false}\n",
        reason, Frames, GetCurrentThreadId(), c.parent, c.outer, c.outerRead ? "true" : "false", c.token, result);
    fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
}
static bool ReadOuter(const void* slot, DWORD& value) {
    const uintptr_t anchor = reinterpret_cast<uintptr_t>(slot);
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    if (!policy::StackContains(anchor, reinterpret_cast<uintptr_t>(tib->StackLimit),
            reinterpret_cast<uintptr_t>(tib->StackBase), policy::OuterOffset)) return false;
    return nl::SafeRead(&value, reinterpret_cast<const void*>(anchor + policy::OuterOffset), sizeof(value));
}
static bool GeometryValid(const void* data, DWORD count, const WORD* indices, DWORD indexCount) {
    if (!data || !indices || count == 0 || count > 4096 || indexCount == 0 || indexCount > 12288) return false;
    const uintptr_t vertexBase = reinterpret_cast<uintptr_t>(data);
    const uintptr_t indexBase = reinterpret_cast<uintptr_t>(indices);
    if (vertexBase > UINTPTR_MAX - size_t(count) * sizeof(TLVertex)
        || indexBase > UINTPTR_MAX - size_t(indexCount) * sizeof(WORD)) return false;
    __try {
        const auto* vertices = static_cast<const TLVertex*>(data);
        for (DWORD i = 0; i < indexCount; ++i) {
            const WORD index = indices[i];
            if (index >= count) return false;
            const TLVertex& v = vertices[index];
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)
                || !std::isfinite(v.rhw) || !std::isfinite(v.u) || !std::isfinite(v.v)
                || v.rhw <= 0.0f) return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool Descriptor(const DDSURFACEDESC2& d) {
    const auto& p = d.ddpfPixelFormat;
    return d.dwSize == sizeof(d) && d.dwWidth == 256 && d.dwHeight == 256
        && p.dwSize == sizeof(p) && p.dwFlags == (DDPF_RGB | DDPF_ALPHAPIXELS)
        && p.dwRGBBitCount == 16 && p.dwRBitMask == 0x0f00 && p.dwGBitMask == 0x00f0
        && p.dwBBitMask == 0x000f && p.dwRGBAlphaBitMask == 0xf000;
}
static __declspec(noinline) void Prepare(Context& c, IDirect3DDevice7* device,
        D3DPRIMITIVETYPE type, DWORD fvf, const void* vertices, DWORD count,
        const WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    ShadowOwnerGuard guard;
    memset(&c, 0, sizeof(c));
    if (!enabled || !ready) return;
    if (depth) { begin(nullptr, 0, &c.token); return; }
    if (!policy::Shape(type, fvf, count, indexCount, flags)) return;
    const auto parent = nl::Observe(device, caller);
    c.parent = parent.address;
    if (!parent.valid || !nl::currentEntry) return;
    if (parent.landscapeSubmission != 4) {
        if (parent.landscapeSubmission) Record("other-landscape-pass", c, S_FALSE);
        return;
    }
    c.outerRead = ReadOuter(nl::currentEntry->returnSlot, c.outer);
    if (!policy::Provenance(nl::bodyValid, landscapeBodyValid, true,
            reinterpret_cast<uintptr_t>(caller), c.parent, c.outerRead, c.outer)) {
        Record("outer-refused", c, S_FALSE); return;
    }
    if (!GeometryValid(vertices, count, indices, indexCount)) { Record("geometry-refused", c, S_FALSE); return; }
    ++depth; c.ownsDepth = true;
    IDirectDrawSurface7* surface = nullptr;
    HRESULT hr = device->GetTexture(0, &surface);
    if (SUCCEEDED(hr) && surface) c.surface = surface;
    if (hr != S_OK || !surface) { Record("stage0-refused", c, hr); return; }
    DDSURFACEDESC2 descriptor = {}; descriptor.dwSize = sizeof(descriptor);
    hr = surface->GetSurfaceDesc(&descriptor);
    if (hr != S_OK || !Descriptor(descriptor)) { Record("descriptor-refused", c, hr); return; }
    // Matched wrapper cache contract only. The server separately checks actual
    // effective higher bindings after SetDrawStates, immediately at the draw.
    IDirectDrawSurface7* higher = nullptr;
    hr = device->GetTexture(1, &higher);
    const bool nativeHigherEmpty = hr == E_FAIL && higher == nullptr;
    if (SUCCEEDED(hr) && higher) higher->Release();
    if (!nativeHigherEmpty) { Record("native-stage1-refused", c, hr); return; }
    IDirect3DTexture9* texture = nullptr;
    hr = query(device, surface, &texture);
    if (SUCCEEDED(hr) && texture) c.texture = texture;
    if (hr != S_OK || !texture) { Record("backend-query-refused", c, hr); return; }
    hr = begin(texture, bw_terrain_transport_v1::TerrainDetail, &c.token);
    Record(hr == S_OK && c.token ? "scope-begun" : "scope-refused", c, hr);
}
static __declspec(noinline) void Cleanup(Context& c) {
    ShadowOwnerGuard guard;
    if (c.token) {
        const HRESULT hr = end(c.token);
        if (FAILED(hr)) Record("scope-end-refused", c, hr);
    }
    if (c.texture) reinterpret_cast<IUnknown*>(c.texture)->Release();
    if (c.surface) c.surface->Release();
    if (c.ownsDepth) --depth;
    memset(&c, 0, sizeof(c));
}
struct Lifetime { Context* c; __declspec(noinline) ~Lifetime() { Cleanup(*c); } };
static __declspec(noinline) void InitializeContext(Context& c) {
    ShadowOwnerGuard guard;
    memset(&c, 0, sizeof(c));
}
static __declspec(noinline) HRESULT Indexed(IDirect3DDevice7* device,
        D3DPRIMITIVETYPE type, DWORD fvf, void* vertices, DWORD count,
        WORD* indices, DWORD indexCount, DWORD flags, void* caller) {
    Context c;
    InitializeContext(c);
    Lifetime lifetime = { &c };
    Prepare(c, device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    if (ShadowRoleEnabled && ShadowRoleReady)
        return ShadowRoleIndexed(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
    return IndexedAtCaller(device, type, fvf, vertices, count, indices, indexCount, flags, caller);
}
struct NestedScope {
    uint64_t token;
    __declspec(noinline) NestedScope() {
        ShadowOwnerGuard guard; token = 0;
        if (depth) begin(nullptr, 0, &token);
    }
    __declspec(noinline) ~NestedScope() {
        if (!token) return;
        ShadowOwnerGuard guard; end(token);
    }
};
} // namespace native_terrain_owned_v1
