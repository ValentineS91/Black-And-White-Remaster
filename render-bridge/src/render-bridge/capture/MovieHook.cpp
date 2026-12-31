// Full-resolution (4K) hardware-accelerated startup & intro cutscene player for runblack.exe 1.42.
//
// Hooks in memory (after EntryAdmission's SHA-256 verification of runblack.exe):
//   0x00641D7E  call 0x007DEE00  WinMain post-window/D3D/audio init (where logo/pre_intro were NOPped)
//   0x0068F489  call 0x0054D920  Land 1 New Game SET_INTRO_VIDEO(1) -> GGame::StartMovie("data\\intro.bik", 0)
//
// Decodes H.264/AAC MP4s in GPU VRAM via Windows Media Foundation (IMFMediaEngine + IMFDXGIDeviceManager)
// onto a Per-Monitor-V2 DPI-aware borderless D3D11 DXGI flip-model swapchain (B8G8R8A8_UNORM),
// keeping 4K frames out of 32-bit process RAM and out of the D3D7->dxwrapper->Remix path.
//
// An intro film without sound (the public package) gets the 2001 music from the player's own game: IntroMusic.inc.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfmediaengine.h>
#include <mferror.h>
#include <mftransform.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <wmcodecdsp.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <share.h>
#include <vector>

namespace bw_movies {
namespace {

#include "IntroMusic.inc"

constexpr DWORD kStartupPumpCall = 0x00641D7E;   // E8 7D D0 19 00 -> call 0x007DEE00
constexpr DWORD kStartupPumpTarget = 0x007DEE00;
constexpr DWORD kIntroMovieCall = 0x0068F489;    // E8 92 E4 EB FF -> call 0x0054D920
constexpr DWORD kIntroMovieTarget = 0x0054D920;
constexpr DWORD kHasProfileFn = 0x0066B9C0;
constexpr DWORD kNewGameFlagAddr = 0x00D46AB9;
constexpr DWORD kGameHwndAddr = 0x00E85078;
constexpr DWORD kScreenWAddr = 0x00E85058;
constexpr DWORD kScreenHAddr = 0x00E8505A;
constexpr DWORD kFullScreenAddr = 0x00E85060;
constexpr DWORD kAudioMgrAddr = 0x00CD3B20;

// LHaudiodllR.dll IAT slots in runblack.exe 1.42
constexpr DWORD kIatMusicGetVol = 0x008A976C;
constexpr DWORD kIatMusicSetVol = 0x008A9744;
constexpr DWORD kIatSampleGetVol = 0x008A9770;
constexpr DWORD kIatSampleSetVol = 0x008A9748;

struct Config {
    bool enabled = true;
    bool startupLogo = true;
    bool startupPreIntro = false;
    bool startupIntroExistingProfile = true;
    bool forceInCapture = false;
    int maxSeconds = 0;
    int waitAssetsSeconds = 0;   // [movies] wait_for_assets: hold the screen after the startup clips until Remix's mod is loaded (0 = off)
    int dumpFrameMs = 0;
    wchar_t gameDir[MAX_PATH] = {};
    wchar_t logPath[MAX_PATH] = {};
    wchar_t logoPath[MAX_PATH] = {};
    wchar_t preIntroPath[MAX_PATH] = {};
    wchar_t introPath[MAX_PATH] = {};
    wchar_t introMusicPath[MAX_PATH] = {};   // [movies] intro_music: played with an intro film that has no sound of its own
    wchar_t dumpFrameDir[MAX_PATH] = {};
};

Config g_cfg;
volatile LONG g_startupPlayed = 0;
DWORD g_startTick = 0;

void Log(const char* fmt, ...) {
    if (!g_cfg.logPath[0]) return;
    FILE* fp = _wfsopen(g_cfg.logPath, L"a", _SH_DENYNO);
    if (!fp) return;
    fprintf(fp, "%8lu ms  ", GetTickCount() - g_startTick);
    va_list args;
    va_start(args, fmt);
    vfprintf(fp, fmt, args);
    va_end(args);
    fputc('\n', fp);
    fclose(fp);
}

bool BytesAre(DWORD addr, const unsigned char* expected, size_t n) {
    return memcmp(reinterpret_cast<const void*>(addr), expected, n) == 0;
}

bool Patch(DWORD addr, const void* bytes, size_t n) {
    DWORD oldProt = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(addr), n, PAGE_EXECUTE_READWRITE, &oldProt))
        return false;
    memcpy(reinterpret_cast<void*>(addr), bytes, n);
    DWORD unused = 0;
    VirtualProtect(reinterpret_cast<void*>(addr), n, oldProt, &unused);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(addr), n);
    return true;
}

bool FileExists(const wchar_t* path) {
    if (!path || !path[0]) return false;
    const DWORD attrs = GetFileAttributesW(path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

void ResolvePath(const wchar_t* raw, wchar_t (&out)[MAX_PATH]) {
    out[0] = 0;
    if (!raw || !raw[0]) return;
    if ((raw[0] && raw[1] == L':') || (raw[0] == L'\\' && raw[1] == L'\\')) {
        wcsncpy_s(out, raw, _TRUNCATE);
    } else {
        swprintf_s(out, L"%s\\%s", g_cfg.gameDir, raw);
    }
}

bool IsAutomatedCaptureActive() {
    if (g_cfg.forceInCapture) return false;
    wchar_t capIni[MAX_PATH] = {};
    swprintf_s(capIni, L"%s\\capture.ini", g_cfg.gameDir);
    if (!FileExists(capIni)) return false;

    const int exitFrames = static_cast<int>(GetPrivateProfileIntW(L"capture", L"exit_after_frames", 0, capIni));
    if (exitFrames > 0) return true;

    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"capture", L"exit_when", L"", buf, 64, capIni);
    if (buf[0]) return true;
    GetPrivateProfileStringW(L"capture", L"shots_at", L"", buf, 64, capIni);
    if (buf[0]) return true;
    GetPrivateProfileStringW(L"capture", L"tour", L"", buf, 64, capIni);
    if (buf[0]) return true;
    return false;
}

template <typename T>
void SafeRelease(T*& ptr) {
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

bool MakeFileUrl(const wchar_t* path, wchar_t* out, size_t outCap) {
    const wchar_t* prefix = L"file:///";
    size_t pos = 0;
    while (prefix[pos] && pos + 1 < outCap) {
        out[pos] = prefix[pos];
        ++pos;
    }
    for (const wchar_t* p = path; *p; ++p) {
        wchar_t ch = *p;
        if (ch == L'\\') ch = L'/';
        if (ch == L' ' || ch == L'%' || ch == L'#') {
            if (pos + 4 >= outCap) return false;
            swprintf_s(out + pos, outCap - pos, L"%%%02X", static_cast<unsigned int>(ch & 0xFF));
            pos += 3;
        } else {
            if (pos + 2 >= outCap) return false;
            out[pos++] = ch;
        }
    }
    out[pos] = 0;
    return true;
}

bool DumpBackBufferBmp(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* backBuf, const wchar_t* outPath) {
    D3D11_TEXTURE2D_DESC desc = {};
    backBuf->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC stDesc = desc;
    stDesc.Usage = D3D11_USAGE_STAGING;
    stDesc.BindFlags = 0;
    stDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stDesc.MiscFlags = 0;
    stDesc.SampleDesc.Count = 1;
    stDesc.SampleDesc.Quality = 0;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(dev->CreateTexture2D(&stDesc, nullptr, &staging)) || !staging) return false;
    ctx->CopyResource(staging, backBuf);

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        return false;
    }

    const UINT w = desc.Width;
    const UINT h = desc.Height;
    const DWORD rowBytes = w * 4;
    const DWORD imgBytes = rowBytes * h;

    BITMAPFILEHEADER bfh = {};
    bfh.bfType = 0x4D42; // 'BM'
    bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    bfh.bfSize = bfh.bfOffBits + imgBytes;

    BITMAPINFOHEADER bih = {};
    bih.biSize = sizeof(BITMAPINFOHEADER);
    bih.biWidth = static_cast<LONG>(w);
    bih.biHeight = -static_cast<LONG>(h); // top-down BGRA
    bih.biPlanes = 1;
    bih.biBitCount = 32;
    bih.biCompression = BI_RGB;
    bih.biSizeImage = imgBytes;

    FILE* fp = _wfsopen(outPath, L"wb", _SH_DENYNO);
    bool ok = false;
    if (fp) {
        fwrite(&bfh, 1, sizeof(bfh), fp);
        fwrite(&bih, 1, sizeof(bih), fp);
        const unsigned char* src = static_cast<const unsigned char*>(mapped.pData);
        for (UINT y = 0; y < h; ++y) {
            fwrite(src + static_cast<size_t>(y) * mapped.RowPitch, 1, rowBytes, fp);
        }
        fclose(fp);
        ok = true;
    }

    ctx->Unmap(staging, 0);
    staging->Release();
    return ok;
}

class MediaNotify final : public IMFMediaEngineNotify {
public:
    volatile LONG refCount = 1;
    volatile LONG canPlay = 0;
    volatile LONG ended = 0;
    volatile LONG failed = 0;
    volatile DWORD errorCode = 0;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
            *ppv = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&refCount));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG c = static_cast<ULONG>(InterlockedDecrement(&refCount));
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE EventNotify(DWORD evt, DWORD_PTR param1, DWORD /*param2*/) override {
        if (evt == MF_MEDIA_ENGINE_EVENT_CANPLAY || evt == MF_MEDIA_ENGINE_EVENT_LOADEDDATA) {
            InterlockedExchange(&canPlay, 1);
        } else if (evt == MF_MEDIA_ENGINE_EVENT_ENDED) {
            InterlockedExchange(&ended, 1);
        } else if (evt == MF_MEDIA_ENGINE_EVENT_ERROR) {
            InterlockedExchange(&errorCode, static_cast<DWORD>(param1));
            InterlockedExchange(&failed, 1);
        }
        return S_OK;
    }
};

struct OverlayWindowState {
    volatile LONG skipClip = 0;
    volatile LONG abortAll = 0;
    DWORD clipStartTick = 0;
};

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OverlayWindowState* st = reinterpret_cast<OverlayWindowState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_SETCURSOR:
            SetCursor(nullptr);
            return TRUE;
        case WM_ERASEBKGND:
            return 1;
        case WM_KEYDOWN:
            if (st && (GetTickCount() - st->clipStartTick >= 300)) {
                if (wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_RETURN) {
                    InterlockedExchange(&st->skipClip, 1);
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            if (st && (GetTickCount() - st->clipStartTick >= 300)) {
                InterlockedExchange(&st->skipClip, 1);
            }
            return 0;
        case WM_CLOSE:
            if (st) {
                InterlockedExchange(&st->skipClip, 1);
                InterlockedExchange(&st->abortAll, 1);
            }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

struct PlaylistJob {
    wchar_t paths[4][MAX_PATH] = {};
    int count = 0;
    bool waitForAssets = false;   // hold the black overlay after the clips until Remix's mod is loaded
};

void ClearSwapChainBlack(ID3D11Device* dev, ID3D11DeviceContext* ctx, IDXGISwapChain1* sc) {
    ID3D11Texture2D* bb = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
        ID3D11RenderTargetView* rtv = nullptr;
        if (SUCCEEDED(dev->CreateRenderTargetView(bb, nullptr, &rtv)) && rtv) {
            const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            ctx->ClearRenderTargetView(rtv, black);
            rtv->Release();
        }
        bb->Release();
    }
    sc->Present(1, 0);
}

// 10 Dec 2026: [movies] wait_for_assets=N. The renderer (rtx.bwAssetsReadyEvent) sets the
// manual-reset event Local\BWRemixAssetsReadyV1 once the Remix mod (USD replacements) is
// loaded. After the startup clips the overlay stays up, black with a slow gold bar at the
// bottom, until the event is set, at most N seconds, so the game never starts on the
// original assets. If the event does not exist within 5 s (renderer without the option),
// the wait ends at once.
void WaitForRemixAssets(HWND overlay, ID3D11Device* dev, ID3D11DeviceContext* ctx, IDXGISwapChain1* sc) {
    const DWORD t0 = GetTickCount();
    const DWORD limitMs = static_cast<DWORD>(g_cfg.waitAssetsSeconds) * 1000u;
    HANDLE ev = nullptr;
    bool ready = false;
    ID3D11DeviceContext1* ctx1 = nullptr;
    ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1));
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    sc->GetDesc1(&desc);
    for (;;) {
        const DWORD el = GetTickCount() - t0;
        if (!ev) {
            ev = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\BWRemixAssetsReadyV1");
            if (!ev && el >= 5000) {
                Log("wait_for_assets: renderer event not found after %lu ms; not waiting", static_cast<unsigned long>(el));
                break;
            }
        }
        if (ev && WaitForSingleObject(ev, 0) == WAIT_OBJECT_0) {
            ready = true;
            break;
        }
        if (el >= limitMs) {
            Log("wait_for_assets: gave up after %lu ms (mod still loading)", static_cast<unsigned long>(el));
            break;
        }
        MSG msg = {};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // Black frame with a short gold bar sweeping along the bottom edge.
        ID3D11Texture2D* bb = nullptr;
        if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
            ID3D11RenderTargetView* rtv = nullptr;
            if (SUCCEEDED(dev->CreateRenderTargetView(bb, nullptr, &rtv)) && rtv) {
                const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
                ctx->ClearRenderTargetView(rtv, black);
                if (ctx1 && desc.Width > 0 && desc.Height > 0) {
                    const LONG w = static_cast<LONG>(desc.Width), h = static_cast<LONG>(desc.Height);
                    const LONG barW = w / 8, barH = (h / 360 > 2) ? h / 360 : 2;
                    const LONG x = static_cast<LONG>((el / 4u) % static_cast<DWORD>(w + barW)) - barW;
                    D3D11_RECT r = { x < 0 ? 0 : x, h - h / 20 - barH, (x + barW > w) ? w : x + barW, h - h / 20 };
                    const float gold[4] = { 0.55f, 0.42f, 0.16f, 1.0f };
                    if (r.right > r.left) ctx1->ClearView(rtv, gold, &r, 1);
                }
                rtv->Release();
            }
            bb->Release();
        }
        sc->Present(1, 0);
    }
    if (ready) {
        Log("wait_for_assets: Remix mod ready after %lu ms", static_cast<unsigned long>(GetTickCount() - t0));
    }
    ClearSwapChainBlack(dev, ctx, sc);
    SafeRelease(ctx1);
    if (ev) CloseHandle(ev);
    (void)overlay;
}

DWORD WINAPI PlaybackThreadProc(LPVOID param) {
    const PlaylistJob* job = static_cast<const PlaylistJob*>(param);
    if (!job || job->count <= 0) return 0;

    // Enable Per-Monitor-V2 DPI awareness on this thread so 3840x2160 is physical 1:1 pixels.
    using SetDpiFn = HANDLE(WINAPI*)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto setDpi = reinterpret_cast<SetDpiFn>(GetProcAddress(user32, "SetThreadDpiAwarenessContext"));
        if (setDpi) setDpi(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)));
    }

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (FAILED(hrMf)) {
        Log("MFStartup failed: 0x%08lX", static_cast<unsigned long>(hrMf));
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }

    HWND gameWnd = *reinterpret_cast<HWND*>(kGameHwndAddr);
    const int cfgW = static_cast<int>(*reinterpret_cast<const WORD*>(kScreenWAddr));
    const int cfgH = static_cast<int>(*reinterpret_cast<const WORD*>(kScreenHAddr));
    const DWORD cfgFs = *reinterpret_cast<const DWORD*>(kFullScreenAddr);

    HMONITOR mon = MonitorFromWindow(gameWnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    const int monX = mi.rcMonitor.left;
    const int monY = mi.rcMonitor.top;
    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;

    int winX = monX, winY = monY, winW = monW, winH = monH;
    if (!cfgFs && cfgW >= 640 && cfgH >= 480 && (cfgW < monW || cfgH < monH)) {
        winW = cfgW;
        winH = cfgH;
        winX = monX + (monW - winW) / 2;
        winY = monY + (monH - winH) / 2;
        if (gameWnd && IsWindowVisible(gameWnd)) {
            RECT cr = {};
            POINT tl = { 0, 0 };
            if (GetClientRect(gameWnd, &cr) && ClientToScreen(gameWnd, &tl)) {
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                if (cw >= 640 && ch >= 480) {
                    winX = tl.x;
                    winY = tl.y;
                    winW = cw;
                    winH = ch;
                }
            }
        }
    }

    Log("overlay target: %dx%d at (%d,%d) [monitor=%dx%d, cfg=%dx%d, fs=%lu]",
        winW, winH, winX, winY, monW, monH, cfgW, cfgH, static_cast<unsigned long>(cfgFs));

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"BW4KMovieOverlay";
    RegisterClassExW(&wc);

    OverlayWindowState winState = {};
    HWND overlay = CreateWindowExW(
        WS_EX_TOPMOST,
        L"BW4KMovieOverlay",
        L"Black & White RTX",
        WS_POPUP | WS_VISIBLE,
        winX, winY, winW, winH,
        nullptr, nullptr, hInst, &winState);
    if (!overlay) {
        Log("CreateWindowExW failed: %lu", GetLastError());
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }
    SetWindowPos(overlay, HWND_TOPMOST, winX, winY, winW, winH, SWP_SHOWWINDOW);
    SetForegroundWindow(overlay);

    ID3D11Device* d3dDev = nullptr;
    ID3D11DeviceContext* d3dCtx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
        fls, 3, D3D11_SDK_VERSION, &d3dDev, &fl, &d3dCtx);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            fls, 3, D3D11_SDK_VERSION, &d3dDev, &fl, &d3dCtx);
    }
    if (FAILED(hr) || !d3dDev || !d3dCtx) {
        Log("D3D11CreateDevice failed: 0x%08lX", static_cast<unsigned long>(hr));
        DestroyWindow(overlay);
        // 10 Dec 2026: give the game its focus back (it pauses, a black screen, while another window has it).
        if (gameWnd && IsWindow(gameWnd)) SetForegroundWindow(gameWnd);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }

    ID3D10Multithread* mt = nullptr;
    if (SUCCEEDED(d3dDev->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void**>(&mt))) && mt) {
        mt->SetMultithreadProtected(TRUE);
        mt->Release();
    }

    UINT resetToken = 0;
    IMFDXGIDeviceManager* dxgiMgr = nullptr;
    hr = MFCreateDXGIDeviceManager(&resetToken, &dxgiMgr);
    if (SUCCEEDED(hr) && dxgiMgr) {
        hr = dxgiMgr->ResetDevice(d3dDev, resetToken);
    }

    IDXGISwapChain1* swapChain = nullptr;
    if (SUCCEEDED(hr)) {
        IDXGIDevice* dxgiDev = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        if (SUCCEEDED(d3dDev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev))) &&
            SUCCEEDED(dxgiDev->GetAdapter(&adapter)) &&
            SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) {
            DXGI_SWAP_CHAIN_DESC1 scd = {};
            scd.Width = static_cast<UINT>(winW);
            scd.Height = static_cast<UINT>(winH);
            scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            scd.SampleDesc.Count = 1;
            scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scd.BufferCount = 2;
            scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            hr = factory->CreateSwapChainForHwnd(d3dDev, overlay, &scd, nullptr, nullptr, &swapChain);
            if (FAILED(hr)) {
                scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
                hr = factory->CreateSwapChainForHwnd(d3dDev, overlay, &scd, nullptr, nullptr, &swapChain);
            }
        }
        SafeRelease(factory);
        SafeRelease(adapter);
        SafeRelease(dxgiDev);
    }

    if (FAILED(hr) || !swapChain || !dxgiMgr) {
        Log("SwapChain/DXGIManager init failed: 0x%08lX", static_cast<unsigned long>(hr));
        SafeRelease(swapChain);
        SafeRelease(dxgiMgr);
        SafeRelease(d3dCtx);
        SafeRelease(d3dDev);
        DestroyWindow(overlay);
        // 10 Dec 2026: give the game its focus back (it pauses, a black screen, while another window has it).
        if (gameWnd && IsWindow(gameWnd)) SetForegroundWindow(gameWnd);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }

    ClearSwapChainBlack(d3dDev, d3dCtx, swapChain);
    ClearSwapChainBlack(d3dDev, d3dCtx, swapChain);

    IMFMediaEngineClassFactory* meFactory = nullptr;
    hr = CoCreateInstance(
        CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IMFMediaEngineClassFactory), reinterpret_cast<void**>(&meFactory));
    if (FAILED(hr) || !meFactory) {
        Log("CoCreateInstance(MFMediaEngineClassFactory) failed: 0x%08lX", static_cast<unsigned long>(hr));
        SafeRelease(swapChain);
        SafeRelease(dxgiMgr);
        SafeRelease(d3dCtx);
        SafeRelease(d3dDev);
        DestroyWindow(overlay);
        // 10 Dec 2026: give the game its focus back (it pauses, a black screen, while another window has it).
        if (gameWnd && IsWindow(gameWnd)) SetForegroundWindow(gameWnd);
        MFShutdown();
        if (SUCCEEDED(hrCo)) CoUninitialize();
        return 1;
    }

    if (g_cfg.dumpFrameDir[0]) {
        CreateDirectoryW(g_cfg.dumpFrameDir, nullptr);
    }

    for (int idx = 0; idx < job->count && !winState.abortAll; ++idx) {
        const wchar_t* filePath = job->paths[idx];
        wchar_t url[MAX_PATH * 3] = {};
        if (!MakeFileUrl(filePath, url, MAX_PATH * 3)) continue;

        MediaNotify* notify = new MediaNotify();
        IMFAttributes* attrs = nullptr;
        IMFMediaEngine* engine = nullptr;
        hr = MFCreateAttributes(&attrs, 3);
        if (SUCCEEDED(hr)) {
            attrs->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, notify);
            attrs->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, dxgiMgr);
            attrs->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
            hr = meFactory->CreateInstance(0, attrs, &engine);
        }
        SafeRelease(attrs);

        if (FAILED(hr) || !engine) {
            Log("clip %d: CreateInstance(IMFMediaEngine) failed: 0x%08lX (%ls)", idx, static_cast<unsigned long>(hr), filePath);
            notify->Release();
            continue;
        }

        BSTR bstrUrl = SysAllocString(url);
        hr = engine->SetSource(bstrUrl);
        SysFreeString(bstrUrl);
        if (SUCCEEDED(hr)) hr = engine->Load();

        // Wait up to 6 seconds for CANPLAY / LOADEDDATA
        const DWORD loadStart = GetTickCount();
        while (!notify->canPlay && !notify->failed && !winState.abortAll && (GetTickCount() - loadStart < 6000)) {
            MSG msg = {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            Sleep(5);
        }

        if (!notify->canPlay || notify->failed) {
            Log("clip %d: load failed (canPlay=%ld failed=%ld err=%lu) %ls",
                idx, notify->canPlay, notify->failed, static_cast<unsigned long>(notify->errorCode), filePath);
            engine->Shutdown();
            engine->Release();
            notify->Release();
            continue;
        }

        DWORD vidW = static_cast<DWORD>(winW), vidH = static_cast<DWORD>(winH);
        engine->GetNativeVideoSize(&vidW, &vidH);
        if (vidW == 0 || vidH == 0) {
            vidW = static_cast<DWORD>(winW);
            vidH = static_cast<DWORD>(winH);
        }

        // Aspect-preserving destination rect inside (winW, winH)
        const double sx = static_cast<double>(winW) / static_cast<double>(vidW);
        const double sy = static_cast<double>(winH) / static_cast<double>(vidH);
        const double scale = (sx < sy) ? sx : sy;
        const int dw = static_cast<int>(vidW * scale + 0.5);
        const int dh = static_cast<int>(vidH * scale + 0.5);
        const int dx = (winW - dw) / 2;
        const int dy = (winH - dh) / 2;
        RECT dstRect = { dx, dy, dx + dw, dy + dh };
        MFVideoNormalizedRect srcRect = { 0.0f, 0.0f, 1.0f, 1.0f };
        MFARGB blackBorder = { 0, 0, 0, 255 };

        engine->SetVolume(1.0);
        engine->SetMuted(FALSE);
        InterlockedExchange(&winState.skipClip, 0);
        winState.clipStartTick = GetTickCount();

        // Require key release before accepting GetAsyncKeyState skip so one key doesn't skip two clips
        bool keysReleased = false;
        hr = engine->Play();
        Log("clip %d: playing %ls (native=%lux%lu -> dst=%d,%d %dx%d, hr=0x%08lX)",
            idx, filePath, static_cast<unsigned long>(vidW), static_cast<unsigned long>(vidH),
            dx, dy, dw, dh, static_cast<unsigned long>(hr));

        DWORD framesTransferred = 0;
        bool dumped = false;

        intro_music::Player music;
        bool musicReady = false;
        if (!engine->HasAudio() && _wcsicmp(filePath, g_cfg.introPath) == 0 && g_cfg.introMusicPath[0]) {
            const DWORD t = GetTickCount();
            musicReady = music.Load(g_cfg.introMusicPath);
            Log("clip %d: no sound in the film; music from %ls: %s (decode=0x%08lX, device=%u, %lu ms of sound, %lu ms)",
                idx, g_cfg.introMusicPath, musicReady ? "ready" : "not available, playing silently", static_cast<unsigned long>(music.decoded),
                music.opened, static_cast<unsigned long>(music.Milliseconds()), GetTickCount() - t);
        }
        bool musicStarted = false;
        int musicResyncs = 0;
        double worstDrift = 0.0;
        DWORD lastSync = 0;

        while (!notify->ended && !notify->failed && !winState.skipClip && !winState.abortAll) {
            MSG msg = {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            const DWORD elapsed = GetTickCount() - winState.clipStartTick;
            const bool anySkipKeyDown =
                (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0 ||
                (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0 ||
                (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0;
            if (!anySkipKeyDown) {
                keysReleased = true;
            } else if (keysReleased && elapsed >= 300) {
                HWND fg = GetForegroundWindow();
                if (fg == overlay || fg == gameWnd) {
                    InterlockedExchange(&winState.skipClip, 1);
                    break;
                }
            }

            if (g_cfg.maxSeconds > 0 && elapsed >= static_cast<DWORD>(g_cfg.maxSeconds) * 1000u) {
                Log("clip %d: reached max_seconds=%d (%lu frames transferred)",
                    idx, g_cfg.maxSeconds, static_cast<unsigned long>(framesTransferred));
                break;
            }

            LONGLONG pts = 0;
            if (engine->OnVideoStreamTick(&pts) == S_OK) {
                ID3D11Texture2D* backBuf = nullptr;
                if (SUCCEEDED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuf))) && backBuf) {
                    const HRESULT hrXfer = engine->TransferVideoFrame(backBuf, &srcRect, &dstRect, &blackBorder);
                    if (SUCCEEDED(hrXfer)) {
                        ++framesTransferred;
                        // Start with the first picture, then keep the two clocks together (checked twice a second).
                        if (musicReady && (!musicStarted || GetTickCount() - lastSync >= 500)) {
                            const double film = engine->GetCurrentTime(), at = musicStarted ? music.Position() : -1.0;
                            lastSync = GetTickCount();
                            if (!musicStarted) { music.PlayFrom(film); musicStarted = true; }
                            else if (at >= 0.0) {
                                const double drift = at - film;
                                if (std::fabs(drift) > std::fabs(worstDrift)) worstDrift = drift;
                                if (std::fabs(drift) > 0.15 && musicResyncs < 8) { ++musicResyncs; music.PlayFrom(film); }
                            }
                        }
                        if (!dumped && g_cfg.dumpFrameMs > 0 && g_cfg.dumpFrameDir[0] &&
                            elapsed >= static_cast<DWORD>(g_cfg.dumpFrameMs)) {
                            wchar_t dumpPath[MAX_PATH] = {};
                            swprintf_s(dumpPath, L"%s\\movie-%d-%dx%d.bmp", g_cfg.dumpFrameDir, idx, winW, winH);
                            const bool ok = DumpBackBufferBmp(d3dDev, d3dCtx, backBuf, dumpPath);
                            Log("clip %d: dumped %ls (ok=%d, elapsed=%lu ms)", idx, dumpPath, ok ? 1 : 0, static_cast<unsigned long>(elapsed));
                            dumped = true;
                        }
                    }
                    backBuf->Release();
                }
                swapChain->Present(1, 0);
            } else {
                Sleep(4);
            }
        }

        Log("clip %d: done (ended=%ld skipped=%ld failed=%ld frames=%lu)",
            idx, notify->ended, winState.skipClip, notify->failed, static_cast<unsigned long>(framesTransferred));
        if (musicStarted) Log("clip %d: music reached %.3f s, film %.3f s, largest difference %.3f s, %d resyncs",
            idx, music.Position(), engine->GetCurrentTime(), worstDrift, musicResyncs);

        ClearSwapChainBlack(d3dDev, d3dCtx, swapChain);
        engine->Pause();
        engine->Shutdown();
        engine->Release();
        notify->Release();
    }

    if (job->waitForAssets && !winState.abortAll) {
        WaitForRemixAssets(overlay, d3dDev, d3dCtx, swapChain);
    }

    SafeRelease(meFactory);
    SafeRelease(swapChain);
    SafeRelease(dxgiMgr);
    SafeRelease(d3dCtx);
    SafeRelease(d3dDev);
    DestroyWindow(overlay);
    UnregisterClassW(L"BW4KMovieOverlay", hInst);

    if (gameWnd && IsWindow(gameWnd) && IsWindowVisible(gameWnd)) {
        SetForegroundWindow(gameWnd);
    }

    MFShutdown();
    if (SUCCEEDED(hrCo)) CoUninitialize();
    return 0;
}

// Returns false when the player could not start (no D3D11 device, swap chain or media engine).
bool RunPlaylistBlocking(const PlaylistJob& job) {
    if (job.count <= 0) return true;
    PlaylistJob copy = job;
    HANDLE hThread = CreateThread(nullptr, 0, PlaybackThreadProc, &copy, 0, nullptr);
    if (!hThread) {
        Log("CreateThread(PlaybackThreadProc) failed: %lu", GetLastError());
        return false;
    }
    for (;;) {
        const DWORD wait = MsgWaitForMultipleObjects(1, &hThread, FALSE, 16, QS_ALLINPUT);
        if (wait == WAIT_OBJECT_0) break;
        MSG msg = {};
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    DWORD code = 0;
    GetExitCodeThread(hThread, &code);
    CloseHandle(hThread);
    return code == 0;
}

void __cdecl StartupMoviesDetour() {
    // Always call the original WinMain message pump first.
    reinterpret_cast<void(__cdecl*)()>(kStartupPumpTarget)();

    if (InterlockedCompareExchange(&g_startupPlayed, 1, 0) != 0) return;
    if (!g_cfg.enabled) return;
    if (IsAutomatedCaptureActive()) {
        Log("startup movies skipped (automated capture.ini active)");
        return;
    }

    PlaylistJob job = {};
    if (g_cfg.startupLogo && FileExists(g_cfg.logoPath) && job.count < 4) {
        wcsncpy_s(job.paths[job.count++], g_cfg.logoPath, _TRUNCATE);
    }
    if (g_cfg.startupPreIntro && FileExists(g_cfg.preIntroPath) && job.count < 4) {
        wcsncpy_s(job.paths[job.count++], g_cfg.preIntroPath, _TRUNCATE);
    }

    const bool newGameFlag = (*reinterpret_cast<const BYTE*>(kNewGameFlagAddr) != 0);
    const int hasProfile = reinterpret_cast<int(__cdecl*)()>(kHasProfileFn)();
    if (g_cfg.startupIntroExistingProfile && !newGameFlag && hasProfile != 0 &&
        FileExists(g_cfg.introPath) && job.count < 4) {
        wcsncpy_s(job.paths[job.count++], g_cfg.introPath, _TRUNCATE);
    }

    Log("startup trigger: count=%d (hasProfile=%d newGame=%d)", job.count, hasProfile, newGameFlag ? 1 : 0);
    if (job.count > 0) {
        job.waitForAssets = g_cfg.waitAssetsSeconds > 0;
        RunPlaylistBlocking(job);
    }
}

using StartMovieFn = void(__thiscall*)(void*, const char*, int);
using AudioGetMusicVolFn = long(__thiscall*)(void*);
using AudioSetMusicVolFn = void(__thiscall*)(void*, unsigned long);
using AudioGetSampleVolFn = unsigned long(__thiscall*)(void*);
using AudioSetSampleVolFn = void(__thiscall*)(void*, unsigned long);

void MuteGameAudio(void*& outAudioSys, long& outMusicVol, unsigned long& outSampleVol) {
    outAudioSys = nullptr;
    outMusicVol = 0;
    outSampleVol = 0;
    __try {
        const DWORD mgr = *reinterpret_cast<const DWORD*>(kAudioMgrAddr);
        if (!mgr) return;
        void* audioSys = *reinterpret_cast<void* const*>(mgr + 0x14);
        if (!audioSys) return;
        auto getMusic = *reinterpret_cast<AudioGetMusicVolFn const*>(kIatMusicGetVol);
        auto setMusic = *reinterpret_cast<AudioSetMusicVolFn const*>(kIatMusicSetVol);
        auto getSample = *reinterpret_cast<AudioGetSampleVolFn const*>(kIatSampleGetVol);
        auto setSample = *reinterpret_cast<AudioSetSampleVolFn const*>(kIatSampleSetVol);
        if (!getMusic || !setMusic || !getSample || !setSample) return;
        outMusicVol = getMusic(audioSys);
        outSampleVol = getSample(audioSys);
        setMusic(audioSys, 0);
        setSample(audioSys, 0);
        outAudioSys = audioSys;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outAudioSys = nullptr;
    }
}

void RestoreGameAudio(void* audioSys, long musicVol, unsigned long sampleVol) {
    if (!audioSys) return;
    __try {
        auto setMusic = *reinterpret_cast<AudioSetMusicVolFn const*>(kIatMusicSetVol);
        auto setSample = *reinterpret_cast<AudioSetSampleVolFn const*>(kIatSampleSetVol);
        if (setMusic) setMusic(audioSys, static_cast<unsigned long>(musicVol));
        if (setSample) setSample(audioSys, sampleVol);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall IntroMovieDetour(void* ggameEcx, void* /*edxUnused*/, const char* moviePath, int audioArg) {
    if (g_cfg.enabled && !IsAutomatedCaptureActive() && FileExists(g_cfg.introPath)) {
        Log("intro movie hook triggered (path=%s) -> playing 4K MP4", moviePath ? moviePath : "(null)");
        void* audioSys = nullptr;
        long savedMusic = 0;
        unsigned long savedSample = 0;
        MuteGameAudio(audioSys, savedMusic, savedSample);

        PlaylistJob job = {};
        wcsncpy_s(job.paths[0], g_cfg.introPath, _TRUNCATE);
        job.count = 1;
        job.waitForAssets = g_cfg.waitAssetsSeconds > 0;
        const bool played = RunPlaylistBlocking(job);

        RestoreGameAudio(audioSys, savedMusic, savedSample);
        // 10 Dec 2026: always hand the call on to the game. StartMovie (0x54D920) does more than play: it pauses the
        // game, opens the Bink movie and starts its timer, and the end of that movie is what moves the story on (the Land 1
        // script waits for it). Returning without it left the game paused on black after the 4K intro, skipped or not.
        // The installed stand-in is nominally two seconds. Returning from StartMovie need not end playback.
        if (played) Log("4K intro done; handing on to the game's movie step (stand-in %s)", moviePath ? moviePath : "(null)");
        // 10 Dec 2026: the 4K player could not start (seen: D3D11CreateDevice 0x887A0004 late in a session);
        // play the game's own intro movie instead of skipping it.
        else Log("4K player failed; falling back to the game's own movie player");
    }
    const DWORD start = GetTickCount();
    reinterpret_cast<StartMovieFn>(kIntroMovieTarget)(ggameEcx, moviePath, audioArg);
    Log("game movie call returned after %lu ms", GetTickCount() - start);
}

} // namespace
} // namespace bw_movies

extern "C" void BWMovieInstall() {
    using namespace bw_movies;
    g_startTick = GetTickCount();

    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return;
    wchar_t* slash = wcsrchr(exePath, L'\\');
    if (!slash) return;
    *slash = 0;
    wcsncpy_s(g_cfg.gameDir, exePath, _TRUNCATE);
    swprintf_s(g_cfg.logPath, L"%s\\movies-4k.log", g_cfg.gameDir);

    // Truncate previous log for this run
    if (FILE* fp = _wfsopen(g_cfg.logPath, L"w", _SH_DENYNO)) fclose(fp);

    wchar_t iniPath[MAX_PATH] = {};
    swprintf_s(iniPath, L"%s\\render-bridge.ini", g_cfg.gameDir);

    g_cfg.enabled = GetPrivateProfileIntW(L"movies", L"enabled", 1, iniPath) != 0;
    g_cfg.startupLogo = GetPrivateProfileIntW(L"movies", L"startup_logo", 1, iniPath) != 0;
    g_cfg.startupPreIntro = GetPrivateProfileIntW(L"movies", L"startup_pre_intro", 0, iniPath) != 0;
    g_cfg.startupIntroExistingProfile = GetPrivateProfileIntW(L"movies", L"startup_intro_existing_profile", 1, iniPath) != 0;
    g_cfg.forceInCapture = GetPrivateProfileIntW(L"movies", L"force_in_capture", 0, iniPath) != 0;
    g_cfg.maxSeconds = static_cast<int>(GetPrivateProfileIntW(L"movies", L"max_seconds", 0, iniPath));
    g_cfg.waitAssetsSeconds = static_cast<int>(GetPrivateProfileIntW(L"movies", L"wait_for_assets", 0, iniPath));
    g_cfg.dumpFrameMs = static_cast<int>(GetPrivateProfileIntW(L"movies", L"dump_frame_ms", 0, iniPath));

    wchar_t rawLogo[MAX_PATH] = {}, rawPre[MAX_PATH] = {}, rawIntro[MAX_PATH] = {};
    GetPrivateProfileStringW(L"movies", L"logo", L"Data\\Movies4K\\logo_rtx_4k.mp4", rawLogo, MAX_PATH, iniPath);
    GetPrivateProfileStringW(L"movies", L"pre_intro", L"", rawPre, MAX_PATH, iniPath);
    GetPrivateProfileStringW(L"movies", L"intro", L"Data\\Movies4K\\INTRO_rtx_4k.mp4", rawIntro, MAX_PATH, iniPath);
    wchar_t rawMusic[MAX_PATH] = {};
    GetPrivateProfileStringW(L"movies", L"intro_music", L"Audio\\Music\\Intro\\intro.sad", rawMusic, MAX_PATH, iniPath);
    GetPrivateProfileStringW(L"movies", L"dump_frame_dir", L"", g_cfg.dumpFrameDir, MAX_PATH, iniPath);

    ResolvePath(rawLogo, g_cfg.logoPath);
    ResolvePath(rawPre, g_cfg.preIntroPath);
    ResolvePath(rawIntro, g_cfg.introPath);
    ResolvePath(rawMusic, g_cfg.introMusicPath);

    if (!g_cfg.enabled) {
        Log("disabled via render-bridge.ini [movies] enabled=0");
        return;
    }

    static const unsigned char kExpectedStartup[5] = { 0xE8, 0x7D, 0xD0, 0x19, 0x00 };
    static const unsigned char kExpectedIntro[5] = { 0xE8, 0x92, 0xE4, 0xEB, 0xFF };

    bool okStartup = false, okIntro = false;
    if (BytesAre(kStartupPumpCall, kExpectedStartup, 5)) {
        unsigned char p[5] = { 0xE8 };
        const DWORD rel = reinterpret_cast<DWORD>(&StartupMoviesDetour) - (kStartupPumpCall + 5);
        memcpy(p + 1, &rel, 4);
        okStartup = Patch(kStartupPumpCall, p, 5);
    }
    if (BytesAre(kIntroMovieCall, kExpectedIntro, 5)) {
        unsigned char p[5] = { 0xE8 };
        const DWORD rel = reinterpret_cast<DWORD>(&IntroMovieDetour) - (kIntroMovieCall + 5);
        memcpy(p + 1, &rel, 4);
        okIntro = Patch(kIntroMovieCall, p, 5);
    }

    Log("installed: startupHook=%d introHook=%d logo=%ls (exists=%d) preIntro=%ls (en=%d) intro=%ls (exists=%d) forceInCap=%d maxSec=%d",
        okStartup ? 1 : 0, okIntro ? 1 : 0,
        g_cfg.logoPath, FileExists(g_cfg.logoPath) ? 1 : 0,
        g_cfg.preIntroPath, g_cfg.startupPreIntro ? 1 : 0,
        g_cfg.introPath, FileExists(g_cfg.introPath) ? 1 : 0,
        g_cfg.forceInCapture ? 1 : 0, g_cfg.maxSeconds);
}
