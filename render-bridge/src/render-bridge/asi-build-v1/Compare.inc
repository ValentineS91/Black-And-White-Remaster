// Old/new comparison (11 Dec 2026; included from RenderBridge.cpp).
//
// [compare] key=F11 (a key name F1..F24, or a virtual-key number; 0 or empty = no hotkey, the default): the key
// switches live between the remaster and, as near as the bridge and renderer can, the 2001 look. Read once per frame
// at BeginScene, only while a window of the game's process is in front, on the key's down edge, at most once per
// 250 ms. The switch takes effect at the next BeginScene, so a frame is never half one look and half the other.
// compare_at=F-T,... (diagnostic): camera frames F..T are drawn original (on top of the key's state, inverted).
//
// "Original" means:
//   - bridge: every device hook (draws, EndScene, lights) passes the game's call straight to the device, so none of
//     the bridge's replacements act: skinned .bwsk models, the terrain / shore / sea / seabed meshes and the passes
//     they skip, ObjectsWhole, texture-factor marks, UI remaster scaling and fonts, sky / cloud / weather draws, the
//     bridge's own lights (switched off once on entry), interior look. Per-frame game-memory changes revert as for the
//     tour's 'colour game' frames (BWTourGameColour: page snow painted again, real weather / climate writes paused) and
//     [lod] gives back the game's values. Kept: the capture frame tick, the projection's near-plane repair and the
//     widescreen projection (the 2001 game at 4:3 would be stretched; the geometry stays where it was).
//   - renderer: published in the named shared memory Local\BWCompareV1 (the renderer is another process). The
//     renderer (rtx_context.cpp, bw/main) sets rtx.enableRaytracing and rtx.enableReplacementAssets off while it is
//     set and puts its previous values back after: the game's own draws rasterised by DXVK, the 2001 way.
// Off by default: with no key and no compare_at nothing is created and nothing changes.
namespace bw_capture { LONG CameraFrameNow(); }
namespace bw_compare {
struct Shared { DWORD magic, version; volatile LONG original, seq; };   // magic 'BWCM'
static int key = 0;
static LONG atFrom[16] = {}, atTo[16] = {}; static int atCount = 0;
static volatile LONG original = 0;        // this frame is drawn original
static bool toggled = false, keyDown = false;
static DWORD toggleTick = 0;
static HANDLE mapping = nullptr; static Shared* shared = nullptr;
static LONG switches = 0;
static bool Original() { return original != 0; }
static int KeyFromName(const wchar_t* t) {
    while (*t == L' ') ++t;
    if (!*t) return 0;
    if ((t[0] == L'F' || t[0] == L'f') && t[1] >= L'1' && t[1] <= L'9') {
        const int n = _wtoi(t + 1);
        return n >= 1 && n <= 24 ? VK_F1 + n - 1 : 0;
    }
    const long v = wcstol(t, nullptr, 0);
    return v > 0 && v < 256 ? int(v) : 0;
}
static void Configure(const wchar_t* configuration) {
    wchar_t text[256] = {};
    GetPrivateProfileStringW(L"compare", L"key", L"", text, 32, configuration);
    key = KeyFromName(text);
    GetPrivateProfileStringW(L"compare", L"compare_at", L"", text, 256, configuration);
    atCount = 0;
    for (wchar_t* q = text; *q && atCount < 16;) {
        wchar_t* e = nullptr; const long a = wcstol(q, &e, 10); if (e == q || *e != L'-') break;
        const long b = wcstol(e + 1, &e, 10);
        atFrom[atCount] = a; atTo[atCount] = b; ++atCount;
        while (*e == L',' || *e == L' ') ++e;
        q = e;
    }
    if ((key || atCount) && !shared) {
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), L"Local\\BWCompareV1");
        if (mapping) shared = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        if (shared) { shared->version = 1; InterlockedExchange(&shared->original, 0); shared->magic = 0x4d435742u; }
    }
    if (LogFile && (key || atCount)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"compare-config\",\"key\":%d,\"windows\":%d,\"shared\":%d}\n", key, atCount, shared ? 1 : 0);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
}
static bool GameInFront() {
    DWORD pid = 0;
    const HWND w = GetForegroundWindow();
    return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}
// At BeginScene: this frame's state. Returns 1 when it changed to original, -1 when it changed back, 0 otherwise.
static int Frame(LONG frame) {
    if (!key && !atCount) return 0;
    if (key) {
        // A quick tap can begin and end between two slow frames. Poll the
        // held state as before and also accept a recent press on consecutive
        // foreground frames. Ignore stale taps and keys held on focus gain.
        static bool wasInFront = false;
        const bool inFront = GameInFront();
        const SHORT state = inFront ? GetAsyncKeyState(key) : 0;
        const bool down = (state & 0x8000) != 0;
        const bool pressed = down || (state & 1) != 0;
        if (inFront && wasInFront && pressed && !keyDown && GetTickCount() - toggleTick >= 250) {
            toggled = !toggled;
            toggleTick = GetTickCount();
        }
        wasInFront = inFront;
        keyDown = down;
    }
    bool want = toggled;
    if (atCount) {
        const LONG c = bw_capture::CameraFrameNow();
        for (int k = 0; k < atCount; ++k) if (c >= atFrom[k] && c <= atTo[k]) { want = !want; break; }
    }
    if (want == (original != 0)) return 0;
    InterlockedExchange(&original, want ? 1 : 0);
    ++switches;
    if (shared) { InterlockedExchange(&shared->original, want ? 1 : 0); InterlockedIncrement(&shared->seq); }
    if (LogFile) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"compare\",\"frame\":%ld,\"camera\":%ld,\"original\":%d,\"switches\":%ld}\n", frame, bw_capture::CameraFrameNow(), want ? 1 : 0, switches);
        fflush(LogFile); ReleaseSRWLockExclusive(&LogLock);
    }
    return want ? 1 : -1;
}
}  // namespace bw_compare
