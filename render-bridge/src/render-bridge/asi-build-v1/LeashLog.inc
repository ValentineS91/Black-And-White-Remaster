// Leash draw log (18 Dec 2026, diagnostic; included from RenderBridge.cpp before the draw hooks).
//
// [leash] log_frames=A-B (capture camera frames; empty = off, the default): every game draw in those frames whose
// stage-0 texture is the game's leash picture (data\textures\leash.raw, loaded once into the texture object at
// 0x00ef7540 by FUN_008485e0) writes one "leash-draw" line: call, caller, vertex and index counts, the mesh
// primitive's own counts when the draw comes through the mesh path (caller 0x0082f919), the Remix texture key, the
// UV and screen ranges for transformed-vertex draws and the first return addresses on the stack. At most 64 lines per
// frame. The leash rope (a simulated chain of points, FUN_00848600) and the leash ring model (Misc\leash.l3d, the
// leash-choice icons and the temple heart's three rings) both use this picture. Nothing is drawn differently.
namespace leash_log {
static LONG from = 0, to = 0;
static LONG frame = -1;
static int lines = 0;
static bool structLogged = false;
static void Configure(const wchar_t* configuration) {
    wchar_t text[64] = {};
    GetPrivateProfileStringW(L"leash", L"log_frames", L"", text, 64, configuration);
    from = to = 0;
    wchar_t* end = nullptr;
    const long a = wcstol(text, &end, 10);
    if (end != text && a > 0) {
        from = to = a;
        if (*end == L'-') { const long b = wcstol(end + 1, nullptr, 10); if (b >= a) to = b; }
    }
}
static void Draw(IDirect3DDevice7* device, void* caller, const void* returnSlot, const char* call, DWORD fvf,
                 const void* vertices, DWORD count, const WORD* indices, DWORD indexCount) {
    if (!to || !LogFile) return;
    const LONG camera = bw_capture::CameraFrameNow();
    if (camera < from || camera > to) return;
    DWORD game = 0;
    if (!SafeCopy(&game, reinterpret_cast<const void*>(0x00ef7540), 4) || !game) return;
    DWORD words[64] = {};
    if (!SafeCopy(words, reinterpret_cast<const void*>(static_cast<uintptr_t>(game)), sizeof(words))) return;
    if (!structLogged) {   // once: the texture object's first words (to find the surface by hand if nothing matches)
        structLogged = true;
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"leash-texture\",\"object\":\"%08lx\",\"words\":[", game);
        for (int k = 0; k < 64; ++k) fprintf(LogFile, "%s\"%08lx\"", k ? "," : "", words[k]);
        fprintf(LogFile, "]}\n");
        ReleaseSRWLockExclusive(&LogLock);
    }
    IDirectDrawSurface7* texture = nullptr;
    if (FAILED(device->GetTexture(0, &texture)) || !texture) return;
    const DWORD surface = static_cast<DWORD>(reinterpret_cast<uintptr_t>(texture));
    // The surface is not a direct field of the texture object (launch sa-stage2: no match at one level), so look one
    // pointer deeper too; the first match is remembered.
    static DWORD known = 0;
    bool match = known ? surface == known : false;
    if (!known) {
        for (int k = 0; k < 64 && !match; ++k) {
            if (words[k] == surface) { match = true; break; }
            if (words[k] < 0x00010000u || (words[k] & 3u)) continue;
            DWORD inner[32] = {};
            if (!SafeCopy(inner, reinterpret_cast<const void*>(static_cast<uintptr_t>(words[k])), sizeof(inner))) continue;
            for (int j = 0; j < 32 && !match; ++j) match = inner[j] == surface;
            if (match) {
                AcquireSRWLockExclusive(&LogLock);
                fprintf(LogFile, "{\"event\":\"leash-surface\",\"word\":%d,\"inner\":%d,\"surface\":\"%08lx\"}\n", k, 0, surface);
                ReleaseSRWLockExclusive(&LogLock);
            }
        }
        if (match) known = surface;
    }
    if (!match) { texture->Release(); return; }
    if (frame != Frames) { frame = Frames; lines = 0; }
    if (++lines > 64) { texture->Release(); return; }
    DWORD primitive = 0, primCounts[3] = {};
    if (caller == reinterpret_cast<void*>(0x0082f919) && SafeCopy(&primitive, reinterpret_cast<const void*>(0x00f0517c), 4) && primitive)
        SafeCopy(primCounts, reinterpret_cast<const void*>(static_cast<uintptr_t>(primitive) + 0x10), 12);
    const std::uint64_t key = DumpTextureKey(device);
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"leash-draw\",\"frame\":%ld,\"camera\":%ld,\"call\":\"%s\",\"caller\":\"%p\",\"count\":%lu,\"indices\":%lu,"
        "\"prim\":\"%08lx\",\"prim_verts\":%lu,\"prim_tris\":%lu,\"texture\":\"%08lx\",\"tex_key\":\"%016llX\"",
        Frames, camera, call, caller, count, indexCount, primitive, primCounts[0] & 0xffffu, primCounts[2], surface,
        static_cast<unsigned long long>(key));
    const DWORD stride = TlStride(fvf);
    if (stride && vertices && count) {
        float lo[4] = {1e30f, 1e30f, 1e30f, 1e30f}, hi[4] = {-1e30f, -1e30f, -1e30f, -1e30f};
        for (DWORD k = 0; k < count; ++k) {
            TLVertex p;
            if (!SafeCopy(&p, static_cast<const unsigned char*>(vertices) + k * stride, sizeof(p))) break;
            const float v[4] = {p.x, p.y, p.u, p.v};
            for (int c = 0; c < 4; ++c) { lo[c] = (std::min)(lo[c], v[c]); hi[c] = (std::max)(hi[c], v[c]); }
        }
        fprintf(LogFile, ",\"sx\":[%.1f,%.1f],\"sy\":[%.1f,%.1f],\"u\":[%.4f,%.4f],\"v\":[%.4f,%.4f]", lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], lo[3], hi[3]);
    }
    (void)indices;
    fprintf(LogFile, ",\"stack\":[");
    const auto slot = reinterpret_cast<const DWORD*>(returnSlot);
    int found = 0;
    for (int i = 1; i < 120 && found < 6; ++i) {
        DWORD value = 0;
        if (!SafeCopy(&value, slot + i, 4)) break;
        if (value >= 0x00401000 && value < 0x008a0000) fprintf(LogFile, "%s\"%lx\"", found++ ? "," : "", value);
    }
    fprintf(LogFile, "]}\n");
    ReleaseSRWLockExclusive(&LogLock);
    texture->Release();
}
} // namespace leash_log
