// Pose-and-capture hook for runblack.exe 1.42 (stock a7cec857 or LOD0 fd5ab54f).
//
// Inactive unless capture.ini exists next to the game executable:
//
//   [capture]
//   save=C:\path\to\some.sav        ; optional: load this save at game start
//   pose=x,y,z,fx,fy,fz             ; optional: hold the camera at this position/focus
//   exit_when=C:\dir\*.dds          ; optional: end the process once a matching file is complete
//   exit_after_frames=6000          ; optional: end the process after this many camera frames
//   record_key=121                  ; optional virtual key (default F10) to append the
//                                   ; current camera to poses.txt; 0 disables
//   land=.\scripts\land2.txt        ; optional, instead of save: start this land script
//                                   ; (any LOAD_LANDSCAPE script: land1-5, playgrounds\*,
//                                   ; mpm_*) through the game's skirmish start
//   save_slot=7                     ; optional (18 Dec 2026, 4 GB save test): the game saves itself into this slot
//   save_at=1500                    ;   once, at this camera frame, from its own autosave call site (0x54EA43 calls
//                                   ;   0x564050; at that frame FUN_00792FB0(save_slot) is called there instead, as the
//                                   ;   game's autosave does). Refused unless [debug] save_root has redirected profiles
//                                   ;   (so the player's own saves are never written). Slots 15-17 are the autosaves, 20
//                                   ;   the exit save; use 0-14.
//   no_game_over=1                  ; optional (8 Dec 2026), with land: the skirmish win/lose check (0x649A20: in skirmish
//                                   ;   mode every player whose town list is empty, as in the story lands started here,
//                                   ;   ends the game: the "You have lost the game" box with Watch Game) is skipped, as
//                                   ;   in a story game. 0 = the check runs (old). Capture.ps1 sets it with -Land.
//   pose_to=x,y,z,fx,fy,fz          ; optional: move from pose to pose_to ...
//   move_start=1200                 ;   ... beginning at this camera frame
//   move_frames=600                 ;   ... over this many camera frames (linear)
//   shots_at=1200,1350,1500         ; optional camera frames at which the game window is
//   shots_dir=C:\dir                ;   copied (PrintWindow) to shots_dir\shot-<frame>.bmp
//   shot_method=pipeline            ; optional (5 Dec 2026): how a shot is taken. pipeline = by the renderer from the
//                                   ;   presented back buffer of that frame (rtx.bwPipelineShots; focus, covering windows
//                                   ;   and minimising do not matter); screen (default, old) = the desktop under the game
//                                   ;   window after waiting for a new image (needs the window uncovered and shown);
//                                   ;   gdi = the screen copy without waiting; both = pipeline + a screen copy of the same
//                                   ;   frame as shot-<frame>-screen.bmp (for comparisons). A shot that fails or would be
//                                   ;   stale is logged "FAILED" and not written, and the process ends with code 3.
//
//   hand=0.5,0.6                    ; optional: the mouse cursor the game reads (GetCursorPos)
//                                   ;   is held at this point of the game window (fractions of
//                                   ;   its client width/height), so the Hand shows there
//   hand_to=0.3,0.7                 ;   ... and moves there linearly over the camera move
//   hand_from=600                   ;   ... from this camera frame (default 1; before: real cursor)
//   hand_press=1320-1345,1405-1430  ; optional (9 Dec 2026): the Hand's action button (the left mouse
//                                   ;   button as the game reads it) is held down over these camera
//                                   ;   frame ranges (A-B: down at A, up at B); A-B:R for the right one
//   sync_camera=900                 ; optional: from this camera frame the game's own camera
//                                   ;   (GCamera) is also set to the held pose each frame, so
//                                   ;   game logic that reads it (the Hand's picking ray) agrees
//                                   ;   with the rendered view
//
//   follow=creature                 ; optional (23 Nov 2026): from follow_from the camera frames a living
//                                   ;   thing found through the bridge ([objects] living_index=1:
//                                   ;   creature, villager (nearest), pig (nearest)), read from the
//                                   ;   game's object data each frame; the pose (if any) holds until
//                                   ;   the target has been seen drawn once
//   follow_from=600                 ;   ... from this camera frame (default 1)
//   follow_view=40,20,3,0           ;   ... distance, height above the target, focus height, heading in
//                                   ;   degrees (0 = the side the pose looks from)
//   follow_orbit=0.2                ;   ... degrees per camera frame round the target
//
//   citadel=0@1500,-1@2100          ; optional: at these camera frames enter the temple (citadel)
//                                   ;   room N (the game's own entry 0x553E10, as its room hotkeys
//                                   ;   do: actions 0x14-0x19 = rooms 0,1,2,5,4,6); room -1 leaves (0x553A70);
//                                   ;   inside, the world camera stops, so camera frames then advance at
//                                   ;   each BeginScene (BWCaptureSceneTick) and shots, dumps and
//                                   ;   exit keep their schedule
//   key_tap=113@350,27@600          ; optional: post WM_KEYDOWN + WM_KEYUP for virtual key VK at camera
//                                   ;   frame N (e.g. 113=VK_F2 toolbar, 27=VK_ESCAPE menu) to the game window
//
// With shots_at, exit_when is only honoured once every shot has been written.
//
// Addresses come from static analysis of runblack.exe (Ghidra, 2026-11-15):
//   0x442622  E8 -> 0x819920   GCamera::Update calls LH3D_SetCamera(pos, focus) (__fastcall)
//   0x54F3B0  game start; its switch reads start mode [GGame+0x25017C] after map init;
//             mode 2 calls LoadFile(0xD01838)
//   0xD0195C  GGame*
//   0x54F716  A1 1C 0B CD 00: start mode 4 (skirmish) reads the setup object [0xCD0B1C];
//             its wide script path at +0x30 is converted (0x53B4A0) and loaded by
//             0x555990 -> 0x552F40, the loader the tutorial uses for landT.txt
// The process is ended with TerminateProcess so the game's quit-time autosave to
// slot 20 never runs.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "SignatureCheck.h"
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <share.h>
#include <d3d11.h>
#include <dxgi1_2.h>

extern "C" int BWFollowTarget(int kind, const float* camera, float* out);   // SkinnedReplace.inc (the tour and [capture] follow)
extern "C" DWORD BWNearestReward(const float* camera, float* out, int* listed, int landed, int log);   // SkinnedReplace.inc (the tour's openchest)
extern "C" volatile long BWTourGameColour;
extern "C" int BWShotTagNow(unsigned long tag);   // RenderBridge.cpp: the shot tag on the game's device (pipeline shots)   // ObjectsWhole.inc: the tour's 'colour game' key (objects keep the game's TL colour)

namespace bw_capture {
namespace {

constexpr DWORD SetCameraCall = 0x442622;
constexpr DWORD SetCameraTarget = 0x819920;
constexpr DWORD GameStart = 0x54F3B0;
constexpr DWORD GameStartResume = 0x54F3B5;
constexpr DWORD GGamePointer = 0xD0195C;
constexpr DWORD LoadPathBuffer = 0xD01838;
constexpr DWORD StartModeOffset = 0x25017C;
constexpr DWORD StartModeLoadFile = 2;
constexpr DWORD StartModeSkirmish = 4;
constexpr DWORD SkirmishSetupRead = 0x54F716;

// Stands in for the skirmish setup object: only its script path (+0x30) is
// read on the start path.
struct FakeSkirmishSetup {
    unsigned char unused[0x30];
    wchar_t script[MAX_PATH];
};
FakeSkirmishSetup SkirmishSetup;
bool LandArmed;
bool NoGameOver;   // [capture] no_game_over: skip the skirmish game-over check

using SetCameraFn = void(__fastcall*)(float* position, float* focus);

wchar_t LogPath[MAX_PATH];
wchar_t PosesPath[MAX_PATH];
wchar_t ExitPattern[MAX_PATH];
char SavePath[260];
bool LoadArmed;
bool HasPose;
float Pose[6];
bool HasPoseTo;
float PoseTo[6];
LONG MoveStart, MoveFrames;
constexpr int MaxShots = 240;   // 24 Nov 2026: 64 -> 240 (consecutive-frame strips)
LONG ShotFrames[MaxShots];
int ShotCount, ShotsDone;
wchar_t ShotsDir[MAX_PATH];
LONG ExitAfterFrames;
// save_slot / save_at (see the header).
LONG SaveSlot = -1, SaveAt = 0;
volatile LONG SaveDone = 0;
constexpr DWORD AutosaveCall = 0x0054EA43, AutosaveCheck = 0x00564050, SaveGameSlot = 0x00792FB0;
int FollowKind;                     // 1 creature, 2 villager, 3 pig
LONG FollowFrom = 1;
float FollowView[4] = {40.f, 20.f, 3.f, 0.f};
float FollowOrbit;
LONG FollowHits;
bool HasHand, HasHandTo;
float Hand[2], HandTo[2];
constexpr int MaxPress = 16;
LONG PressFrom[MaxPress], PressTo[MaxPress];
int PressButton[MaxPress], PressCount;   // [capture] hand_press: 1 left, 2 right
LONG HandFrom = 1, SyncCamera;
volatile LONG HandReads;
int RecordKey = VK_F10;
volatile LONG CameraFrames;
constexpr int MaxCitadel = 16;
int CitadelRoom[MaxCitadel];
LONG CitadelFrame[MaxCitadel];
int CitadelCount, CitadelDone;
constexpr int MaxKeyTaps = 32;
int KeyTapVk[MaxKeyTaps];
LONG KeyTapFrame[MaxKeyTaps];
bool KeyTapSent[MaxKeyTaps];
int KeyTapCount;
volatile LONG DetourSinceTick;   // camera detour calls since the last BeginScene tick
LONG TicksWithoutDetour;
LONGLONG ExitCandidateBytes = -1;
DWORD StartTick;

void Log(const char* format, ...) {
    FILE* file = _wfsopen(LogPath, L"a", _SH_DENYNO);
    if (!file) return;
    fprintf(file, "%8lu ms  frame %6ld  ", GetTickCount() - StartTick, CameraFrames);
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

bool Patch(DWORD address, const void* bytes, size_t count) {
    DWORD old = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(address), count, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(reinterpret_cast<void*>(address), bytes, count);
    DWORD ignored = 0;
    VirtualProtect(reinterpret_cast<void*>(address), count, old, &ignored);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(address), count);
    return true;
}

bool BytesAre(DWORD address, const unsigned char* expected, size_t count) {
    return memcmp(reinterpret_cast<const void*>(address), expected, count) == 0;
}

UINT DrainShots();   // pipeline shots still in the renderer: waits for them; non-zero = one failed
void End(const char* reason, UINT code) {
    const UINT shots = DrainShots();
    if (shots && !code) code = shots;
    Log("exit: %s%s", reason, shots ? " (a shot FAILED: exit code 3)" : "");
    TerminateProcess(GetCurrentProcess(), code);
}

void RecordPose(const float* position, const float* focus) {
    FILE* file = _wfsopen(PosesPath, L"a", _SH_DENYNO);
    if (!file) return;
    fprintf(file, "pose-%lu=%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", GetTickCount() - StartTick,
        position[0], position[1], position[2], focus[0], focus[1], focus[2]);
    fclose(file);
    Log("recorded pose %.3f,%.3f,%.3f -> %.3f,%.3f,%.3f",
        position[0], position[1], position[2], focus[0], focus[1], focus[2]);
}

// Ends the process once files matching ExitPattern exist and their number and total
// size have not changed over three checks (Remix writes several images per screenshot).
int ExitStableChecks;
void CheckExitFile() {
    if (!ExitPattern[0]) return;
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW(ExitPattern, &found);
    if (search == INVALID_HANDLE_VALUE) return;
    LONGLONG bytes = 0;
    int files = 0;
    do {
        bytes += (LONGLONG(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
        ++files;
    } while (FindNextFileW(search, &found));
    FindClose(search);
    const LONGLONG signature = bytes * 64 + files;
    if (bytes > 0 && signature == ExitCandidateBytes) {
        if (++ExitStableChecks >= 3) { Log("capture files complete: %d files, %lld bytes", files, bytes); End("capture files complete", 0); }
    } else {
        ExitStableChecks = 0;
    }
    ExitCandidateBytes = signature;
}

struct WindowSearch { DWORD pid; HWND found; };
BOOL CALLBACK MatchGameWindow(HWND window, LPARAM data) {
    auto* search = reinterpret_cast<WindowSearch*>(data);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    char name[32] = {};
    if (owner == search->pid && GetClassNameA(window, name, sizeof(name)) && strcmp(name, "LIONHEAD") == 0) {
        search->found = window;
        return FALSE;
    }
    return TRUE;
}

// Shots wait for a new presented image (24 Nov 2026; [capture] shot_method=gdi = the old screen copy without waiting).
// The screen copy (BitBlt, 63-79 ms at 4K) read whatever the compositor last showed: of 16 consecutive path-traced
// shots about every third was the previous shot's image again, while the desktop itself (measured by duplication
// from outside the game) showed a new image for every game frame. Here a shot first waits, through DXGI desktop
// duplication, until the compositor shows an image presented after the previous shot's (LastPresentTime), at most
// ShotWaitMs, so consecutive shots are consecutive presented frames.
bool ShotGdiOnly;
enum ShotMethodId { ShotScreen, ShotGdi, ShotPipeline, ShotBoth };
int ShotMethod = ShotScreen;
volatile LONG ShotFailures;
namespace dup {
ID3D11Device* device;
ID3D11DeviceContext* context;
IDXGIOutputDuplication* output;
RECT desktop;              // the duplicated output's desktop rectangle
LONGLONG lastPresent;      // LastPresentTime of the previous shot's image
bool failed;
constexpr DWORD ShotWaitMs = 250;

void Release() {
    if (output) output->Release(), output = nullptr;
    if (context) context->Release(), context = nullptr;
    if (device) device->Release(), device = nullptr;
}

bool Init(POINT origin) {
    if (output) return true;
    if (failed) return false;
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) { failed = true; return false; }
    IDXGIAdapter1* adapter = nullptr; IDXGIOutput* found = nullptr;
    for (UINT i = 0; !found && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        IDXGIOutput* candidate = nullptr;
        for (UINT j = 0; adapter->EnumOutputs(j, &candidate) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC desc = {};
            candidate->GetDesc(&desc);
            const RECT& d = desc.DesktopCoordinates;
            if (origin.x >= d.left && origin.x < d.right && origin.y >= d.top && origin.y < d.bottom) { found = candidate; desktop = d; break; }
            candidate->Release();
        }
        if (!found) { adapter->Release(); adapter = nullptr; }
    }
    factory->Release();
    bool ok = false;
    if (found && SUCCEEDED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) {
        IDXGIOutput1* output1 = nullptr;
        if (SUCCEEDED(found->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1)))) {
            const HRESULT hr = output1->DuplicateOutput(device, &output);
            ok = SUCCEEDED(hr);
            if (!ok) Log("shots: desktop duplication unavailable (%08lx), screen copy instead", hr);
            output1->Release();
        }
    }
    if (found) found->Release();
    if (adapter) adapter->Release();
    if (!ok) { Release(); failed = true; }
    return ok;
}

// Waits until the compositor shows an image presented after the previous shot's (DXGI LastPresentTime), at most
// ShotWaitMs; the shot is then copied by the screen copy below. The duplicated image itself is not used: on this
// HDR desktop its 8-bit copy is about 2.3x brighter than the screen copy that every earlier capture used.
// waited: ms spent; accumulated: frames the compositor showed since the previous acquisition. False = could not tell.
bool WaitNewer(POINT origin, DWORD& waited, UINT& accumulated) {
    if (!Init(origin)) return false;
    const DWORD start = GetTickCount();
    bool seen = false; accumulated = 0;
    for (;;) {
        const DWORD elapsed = GetTickCount() - start;
        DXGI_OUTDUPL_FRAME_INFO info = {};
        IDXGIResource* resource = nullptr;
        // Take whatever is pending first; wait only while nothing newer than the previous shot has been shown.
        const HRESULT hr = output->AcquireNextFrame(seen || elapsed >= ShotWaitMs ? 0 : ShotWaitMs - elapsed, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            if (seen || elapsed >= ShotWaitMs) break;
            continue;
        }
        if (hr == DXGI_ERROR_ACCESS_LOST) { Release(); return false; }
        if (FAILED(hr)) return false;
        accumulated += info.AccumulatedFrames;
        if (info.LastPresentTime.QuadPart != 0 && info.LastPresentTime.QuadPart > lastPresent) { lastPresent = info.LastPresentTime.QuadPart; seen = true; }
        resource->Release();
        output->ReleaseFrame();
    }
    waited = GetTickCount() - start;
    return seen;
}}  // namespace dup

// Copies the game window's composed content (what DWM shows: Remix's presented
// image) to a 24-bit BMP. PW_RENDERFULLCONTENT asks DWM for the swap-chain
// content rather than a WM_PRINT repaint.
void WriteShot(LONG frame, const wchar_t* suffix = L"") {
    WindowSearch search = {GetCurrentProcessId(), nullptr};
    EnumWindows(MatchGameWindow, reinterpret_cast<LPARAM>(&search));
    RECT client = {};
    if (!search.found || !GetClientRect(search.found, &client) || client.right <= 0 || client.bottom <= 0) {
        Log("shot %ld: FAILED by screen: no game window", frame);
        InterlockedIncrement(&ShotFailures);
        return;
    }
    const int width = client.right, height = client.bottom;
    const DWORD tick = GetTickCount();
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = height;   // bottom-up, as BMP stores it
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    const char* method = "PrintWindow";
    bool stale = false;
    unsigned long long shotHash = 0;
    const DWORD stride = (DWORD(width) * 3 + 3) & ~3u;
    char waitNote[192] = "";
    if (bitmap && bits && !ShotGdiOnly) {
        POINT origin = {0, 0};
        ClientToScreen(search.found, &origin);
        DWORD waited = 0; UINT accumulated = 0;
        if (dup::WaitNewer(origin, waited, accumulated)) sprintf_s(waitNote, ", after %lu ms for a new image (%u shown since the last)", waited, accumulated);
        else sprintf_s(waitNote, ", no new image seen in %lu ms", waited);
    }
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(memory, bitmap);
        ok = PrintWindow(search.found, memory, 3 /* PW_CLIENTONLY | PW_RENDERFULLCONTENT */) != 0;
        GdiFlush();
        // Remix presents from its own process, which PrintWindow does not see
        // (all black). Then copy the screen under the client area instead: correct
        // only while the game window is uncovered, which the log reports.
        bool black = true;
        const unsigned char* p = static_cast<const unsigned char*>(bits);
        for (DWORD i = 0; i < stride * DWORD(height) && black; i += 997) black = p[i] == 0;
        if (!ok || black) {
            POINT origin = {0, 0};
            ClientToScreen(search.found, &origin);
            // A window over the game's (a video, a notification) would be copied too: the game window is put above
            // every other window for the copy (without taking the focus or closing anything), then put back.
            auto covered = [&]() {
                for (int fy = 1; fy <= 3; ++fy) for (int fx = 1; fx <= 3; ++fx) {
                    POINT at = {origin.x + width * fx / 4, origin.y + height * fy / 4};
                    if (GetAncestor(WindowFromPoint(at), GA_ROOT) != search.found) return true;
                }
                POINT corner = {origin.x + width - 8, origin.y + height - 8};
                return GetAncestor(WindowFromPoint(corner), GA_ROOT) != search.found;
            };
            const bool wasTopmost = (GetWindowLongW(search.found, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            // (a covering window that is itself always on top, e.g. a video player's picture-in-picture, is passed
            // by putting the game window at the top of the always-on-top band too)
            const bool raise = covered();
            if (raise) {
                SetWindowPos(search.found, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                Sleep(120);   // the compositor shows the game's next presents on top
            }
            ok = BitBlt(memory, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY) != 0;
            GdiFlush();
            // A screen copy equal to the previous shot's (3 of 150 consecutive noon shots on 24 Nov, though a new image
            // had been shown): wait for the next new image and copy once more.
            static unsigned long long previousHash = 0;
            auto sampledHash = [&]() {
                unsigned long long h = 1469598103934665603ull;
                const unsigned char* q = static_cast<const unsigned char*>(bits);
                for (DWORD i = 0; i < stride * DWORD(height); i += 61) h = (h ^ q[i]) * 1099511628211ull;
                return h;
            };
            unsigned long long hash = sampledHash();
            if (ok && !ShotGdiOnly && hash == previousHash) {
                POINT dupOrigin = origin; DWORD waited = 0; UINT accumulated = 0;
                dup::WaitNewer(dupOrigin, waited, accumulated);
                ok = BitBlt(memory, 0, 0, width, height, screen, origin.x, origin.y, SRCCOPY) != 0;
                GdiFlush();
                hash = sampledHash();
                strcat_s(waitNote, hash == previousHash ? ", copied again: still the previous image" : ", copied again (was the previous image)");
                stale = hash == previousHash;
            }
            previousHash = hash;
            shotHash = hash;
            const bool stillCovered = covered();
            if (raise && !wasTopmost) SetWindowPos(search.found, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            method = stillCovered ? "screen (game window covered!)" : raise ? "screen (raised over a covering window)" : "screen";
        }
        SelectObject(memory, old);
    }
    if (ok && stale) {
        // The screen still showed the previous shot's picture: never written as if it were this frame.
        Log("shot %ld: FAILED by %s: stale (the screen still shows the previous shot's image, sampled hash %016llx; game window %s)%s",
            frame, method, shotHash, GetForegroundWindow() == search.found ? "active" : "NOT active", waitNote);
        InterlockedIncrement(&ShotFailures);
        ok = false;
    } else if (ok) {
        const DWORD imageBytes = stride * DWORD(height);
        BITMAPFILEHEADER header = {};
        header.bfType = 0x4D42;
        header.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        header.bfSize = header.bfOffBits + imageBytes;
        wchar_t path[MAX_PATH], partial[MAX_PATH];
        swprintf_s(path, L"%s\\shot-%06ld%s.bmp", ShotsDir, frame, suffix);
        swprintf_s(partial, L"%s.part", path);
        FILE* file = _wfsopen(partial, L"wb", _SH_DENYWR);
        if (file) {
            fwrite(&header, sizeof(header), 1, file);
            fwrite(&info.bmiHeader, sizeof(info.bmiHeader), 1, file);
            fwrite(bits, 1, imageBytes, file);
            fclose(file);
            MoveFileExW(partial, path, MOVEFILE_REPLACE_EXISTING);
            Log("shot %ld%ls: %dx%d by %s in %lu ms, sampled hash %016llx, game window %s%s", frame, suffix, width, height, method, GetTickCount() - tick,
                shotHash, GetForegroundWindow() == search.found ? "active" : "NOT active", waitNote);
        } else {
            Log("shot %ld: FAILED: cannot write %ls", frame, partial);
            InterlockedIncrement(&ShotFailures);
        }
    } else if (!stale) {
        Log("shot %ld: FAILED by %s: copy failed (%lu; game window %s)", frame, method, GetLastError(), GetForegroundWindow() == search.found ? "active" : "NOT active");
        InterlockedIncrement(&ShotFailures);
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
}

// Pipeline shots (5 Dec 2026, [capture] shot_method=pipeline). The screen copy above reads the desktop, so it
// depends on the game window being shown, uncovered and composed: with another window active, a lock screen or a
// minimised game it copied the previous picture again ("still the previous image") or failed (error 1159). Here the
// renderer copies the frame's own back buffer instead (rtx.bwPipelineShots; candidate-v1 d3d9_swapchain.cpp bw_shot).
// Shared memory Local\BWShotV1 holds eight slots; a shot at camera frame N fills one (path, state 1) and tags the game's
// device at once with texture factor 0x5B000000|seq (RenderBridge.cpp BWShotTagNow, then the old value back). The tag
// travels in the command stream, so the renderer arms the slot when it reaches that point and copies the back buffer at
// the next Present: the frame drawn from this camera. Each result is checked here (written, a renderer present newer
// than the previous shot's) and logged with the present number and the hash of the written pixels. A shot the renderer
// never takes (no tag seen: rtx.bwPipelineShots off, or an older renderer) or does not finish ends the run at once with
// exit code 3; a watchdog thread applies the time limits even when the game stops drawing.
namespace pipe {
struct Slot {
    volatile LONG seq;
    volatile LONG state;          // 0 free, 1 requested, 2 armed (the renderer saw the tag), 3 written, 4 failed
    LONG frame;
    LONG rtFrame;                 // the renderer's frame id at the copy: advances only for a path-traced frame
    wchar_t path[260];
    unsigned int width, height;
    unsigned long long hash;      // FNV-1a 64 over the written BGR rows
    unsigned long long present;   // the renderer's Present count of the copied frame
    unsigned int format;          // VkFormat of the back buffer
    unsigned int ms;              // arming -> file written
};
struct Shared {
    unsigned int magic, version;
    volatile LONG renderer;
    unsigned int slots;
    Slot slot[8];
};
static_assert(sizeof(Slot) == 568, "Slot layout shared with the renderer");
static_assert(sizeof(Shared) == 16 + 8 * 568, "Shared layout shared with the renderer");
constexpr DWORD TakeLimitMs = 8000;     // requested -> the renderer saw the tag
constexpr DWORD WriteLimitMs = 20000;   // requested -> written
HANDLE mapping;
Shared* view;
LONG nextSeq;
CRITICAL_SECTION lock;
struct Pending { LONG seq; LONG frame; DWORD tick; };
constexpr int MaxPending = 16;
Pending pending[MaxPending];
int pendingCount;
unsigned long long lastHash, lastPresent;
LONG lastFrame = -1, lastRtFrame = -1, written;
volatile LONG failing;

void Fail(LONG frame, const wchar_t* path, const char* why) {
    if (InterlockedExchange(&failing, 1)) return;
    InterlockedIncrement(&ShotFailures);
    if (path && path[0]) DeleteFileW(path);
    Log("shot %ld: FAILED by pipeline: %s (game window %s)", frame, why, GetForegroundWindow() == reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4))) ? "active" : "NOT active");
    End("a shot FAILED", 3);
}

// Reports finished shots in order and applies the time limits. Game thread and watchdog.
void Poll() {
    if (!view) return;
    EnterCriticalSection(&lock);
    while (pendingCount) {
        const Pending p = pending[0];
        Slot& s = view->slot[p.seq % 8];
        const LONG state = s.state;
        const DWORD elapsed = GetTickCount() - p.tick;
        wchar_t path[260];
        memcpy(path, const_cast<const wchar_t*>(s.path), sizeof(path));
        if (state == 3) {
            MemoryBarrier();
            const unsigned long long present = s.present, hash = s.hash;
            const LONG rtFrame = s.rtFrame;
            Log("shot %ld: %ux%u by pipeline (renderer present %llu, renderer frame %ld, back buffer format %u) in %lu ms, hash %016llx, game window %s%s",
                p.frame, s.width, s.height, present, rtFrame, s.format, elapsed, hash,
                IsIconic(reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)))) ? "minimised, " : "",
                GetForegroundWindow() == reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4))) ? "active" : "NOT active");
            if (present <= lastPresent) { LeaveCriticalSection(&lock); Fail(p.frame, path, "stale: its renderer present is not newer than the previous shot's"); return; }
            // A present without a new path-traced frame (a minimised window under an older renderer: Remix rejected the
            // repeated injection) leaves the back buffer as it was, perhaps with a new 2D overlay: stale.
            if (lastRtFrame >= 0 && rtFrame <= lastRtFrame) { LeaveCriticalSection(&lock); Fail(p.frame, path, "stale: the renderer path traced no new frame since the previous shot"); return; }
            if (lastFrame >= 0 && hash == lastHash) { LeaveCriticalSection(&lock); Fail(p.frame, path, "stale: the same pixels as the previous shot"); return; }
            lastPresent = present; lastHash = hash; lastFrame = p.frame; lastRtFrame = rtFrame; ++written;
        } else if (state == 4) {
            LeaveCriticalSection(&lock); Fail(p.frame, path, "the renderer could not write the file"); return;
        } else if (state == 1 && elapsed > TakeLimitMs) {
            LeaveCriticalSection(&lock);
            Fail(p.frame, path, view->renderer ? "the renderer did not take it (its tag never arrived)"
                : "the renderer never took a shot: it needs rtx.bwPipelineShots = True and a renderer that has it (newer than ec7cd4a5); or use shot_method=screen");
            return;
        } else if (state == 2 && elapsed > WriteLimitMs) {
            LeaveCriticalSection(&lock); Fail(p.frame, path, "armed by the renderer but not written in time"); return;
        } else {
            break;   // in order: later shots wait for this one
        }
        for (int k = 1; k < pendingCount; ++k) pending[k - 1] = pending[k];
        --pendingCount;
    }
    LeaveCriticalSection(&lock);
}

int Outstanding() {
    if (!view) return 0;
    EnterCriticalSection(&lock);
    const int n = pendingCount;
    LeaveCriticalSection(&lock);
    return n;
}

bool Init() {
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), L"Local\\BWShotV1");
    if (!mapping) return false;
    view = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (!view) { CloseHandle(mapping); mapping = nullptr; return false; }
    memset(const_cast<Shared*>(view), 0, sizeof(Shared));
    view->slots = 8; view->version = 1;
    MemoryBarrier();
    view->magic = 0x31535742u;   // 'BWS1'
    InitializeCriticalSection(&lock);
    return true;
}

// Camera frame `frame`: ask the renderer for the frame drawn from this camera.
void Request(LONG frame) {
    if (!view) { Fail(frame, nullptr, "no shared memory for the renderer"); return; }
    const LONG seq = ++nextSeq;
    Slot& s = view->slot[seq % 8];
    // A slot is reused eight shots later, and at most MaxPending shots wait: wait for the older ones (Poll applies the limits).
    for (;;) {
        Poll();
        const LONG state = s.state;
        if ((!s.seq || state == 0 || state >= 3) && Outstanding() < MaxPending) break;
        Sleep(2);
    }
    EnterCriticalSection(&lock);
    wchar_t path[260];
    swprintf_s(path, L"%s\\shot-%06ld.bmp", ShotsDir, frame);
    DeleteFileW(path);
    memcpy(const_cast<wchar_t*>(s.path), path, sizeof(path));
    s.frame = frame; s.rtFrame = 0; s.width = s.height = 0; s.hash = 0; s.present = 0; s.ms = 0;
    InterlockedExchange(&s.state, 1);
    InterlockedExchange(&s.seq, seq);
    pending[pendingCount++] = {seq, frame, GetTickCount()};
    LeaveCriticalSection(&lock);
    if (!BWShotTagNow(0x5B000000u | (unsigned long)(seq & 0xFFFFFF))) Fail(frame, path, "no game device to tag the frame on");
}
}  // namespace pipe

// Shots watchdog (5 Dec 2026): pipeline time limits, and a game that stops drawing while shots are still to come
// (camera frames not advancing for StallMs after the first world frame) ends the run at once, code 3.
// 5 Dec 2026 ("roof snow"): the first launch of a new renderer compiles its ray-tracing pipelines in the first frames
// (minutes under load), so before camera frame StallWarmFrames the limit is StallWarmMs.
constexpr DWORD StallMs = 180000, StallWarmMs = 600000;   // later stalls: a new shader variant's first use
constexpr LONG StallWarmFrames = 600;
DWORD WINAPI ShotWatchdog(void*) {
    LONG seen = -1; DWORD since = GetTickCount();
    for (;;) {
        Sleep(250);
        pipe::Poll();
        const LONG frame = CameraFrames;
        if (frame != seen) { seen = frame; since = GetTickCount(); continue; }
        const DWORD limit = frame < StallWarmFrames ? StallWarmMs : StallMs;
        if (frame > 0 && ShotsDone < ShotCount && GetTickCount() - since > limit) {
            InterlockedIncrement(&ShotFailures);
            Log("shot %ld: FAILED: the game stopped drawing at camera frame %ld for %lu s with %d shots to come (game window %s%s)",
                ShotFrames[ShotsDone], frame, limit / 1000, ShotCount - ShotsDone,
                IsIconic(reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)))) ? "minimised" : "shown",
                GetForegroundWindow() == reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4))) ? ", active" : ", NOT active");
            End("the game stopped drawing", 3);
        }
    }
}

// [capture] keep_drawing=1 (5 Dec 2026; Capture.ps1 sets it for runs with shots): the game stops drawing while its window
// is minimised (it is told by WM_SIZE SIZE_MINIMIZED; an inactive or covered window keeps drawing), so a capture would
// stall. The game window is subclassed: SIZE_MINIMIZED is not passed on and WM_ACTIVATE's minimised flag is cleared, so
// the game goes on drawing and the renderer keeps producing frames (pipeline shots copy them). 0 = off (old).
bool KeepDrawing;
WNDPROC GameWindowProc;
HWND SubclassedWindow;
volatile LONG MinimisedSwallowed;
LRESULT CALLBACK KeepDrawingProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_SIZE && wParam == SIZE_MINIMIZED) {
        if (InterlockedIncrement(&MinimisedSwallowed) <= 3) Log("game window minimised: the game is not told (keep_drawing), it goes on drawing");
        return 0;
    }
    if (message == WM_ACTIVATE && HIWORD(wParam)) wParam = MAKEWPARAM(LOWORD(wParam), 0);
    return CallWindowProcA(GameWindowProc, window, message, wParam, lParam);
}
void KeepDrawingWork() {
    if (!KeepDrawing) return;
    const HWND window = reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)));
    if (!window || window == SubclassedWindow || !IsWindow(window)) return;
    const LONG previous = SetWindowLongA(window, GWL_WNDPROC, static_cast<LONG>(reinterpret_cast<LONG_PTR>(&KeepDrawingProc)));
    if (!previous) { Log("keep_drawing: subclassing the game window failed (%lu)", GetLastError()); KeepDrawing = false; return; }
    GameWindowProc = reinterpret_cast<WNDPROC>(LONG_PTR(previous));
    SubclassedWindow = window;
    Log("keep_drawing: the game window is subclassed (minimising it no longer stops the game)");
}

UINT DrainShots() {
    if (pipe::view && !pipe::failing) {
        const DWORD start = GetTickCount();
        while (pipe::Outstanding() && GetTickCount() - start < pipe::WriteLimitMs + 1000) { pipe::Poll(); Sleep(10); }
        if (pipe::Outstanding()) { Log("exit: FAILED: %d pipeline shots unfinished", pipe::Outstanding()); InterlockedIncrement(&ShotFailures); }
        if (pipe::written) Log("shots: %ld written by pipeline", pipe::written);
    }
    return ShotFailures ? 3u : 0u;
}

// The game's mouse thread (0x7DBD24) polls GetCursorPos through the import
// table and posts the client position to its window; with [capture] hand the
// position is the chosen point of the game window instead of the real cursor.
using GetCursorPosFn = BOOL(WINAPI*)(LPPOINT);
GetCursorPosFn RealGetCursorPos;
bool TourHandAt(LONG frame, float* at);
bool TourActive();
BOOL WINAPI CaptureGetCursorPos(LPPOINT point) {
    const LONG frame = CameraFrames;
    float tourAt[2] = {};
    const bool byTour = TourHandAt(frame, tourAt);
    if (!point || (TourActive() ? !byTour : (!HasHand || frame < HandFrom))) return RealGetCursorPos(point);
    WindowSearch search = {GetCurrentProcessId(), nullptr};
    EnumWindows(MatchGameWindow, reinterpret_cast<LPARAM>(&search));
    RECT client = {};
    if (!search.found || !GetClientRect(search.found, &client)) return RealGetCursorPos(point);
    float t = 0;
    if (HasHandTo && HasPoseTo && frame > MoveStart) t = MoveFrames > 0 ? float(frame - MoveStart) / float(MoveFrames) : 1.f;
    if (t > 1) t = 1;
    const float fx = byTour ? tourAt[0] : Hand[0] + ((HasHandTo ? HandTo[0] : Hand[0]) - Hand[0]) * t;
    const float fy = byTour ? tourAt[1] : Hand[1] + ((HasHandTo ? HandTo[1] : Hand[1]) - Hand[1]) * t;
    POINT p = {LONG(fx * float(client.right)), LONG(fy * float(client.bottom))};
    ClientToScreen(search.found, &p);
    *point = p;
    if (InterlockedIncrement(&HandReads) == 1) Log("hand: cursor held at %ld,%ld (screen) from camera frame %ld", p.x, p.y, frame);
    return TRUE;
}
// GCamera (docs/GAME_CAMERA_AND_SAVE_LOAD_20261115.md): [GGame+0x2502C0];
// focus x/y/z and position x/y/z are 0x30-byte interpolators at +0x88,
// +0xB8, +0xE8, +0x118, +0x148, +0x178: [0] current, [1] destination,
// [2..3] velocities, [5] elapsed, [6] duration, [7] start.
void SyncGameCamera(const float* pose) {
    const DWORD game = *reinterpret_cast<const DWORD*>(GGamePointer);
    if (!game) return;
    const DWORD camera = *reinterpret_cast<const DWORD*>(game + 0x2502C0);
    if (!camera) return;
    static const DWORD offsets[6] = {0x118, 0x148, 0x178, 0x88, 0xB8, 0xE8};   // pose order: position, focus
    for (int k = 0; k < 6; ++k) {
        float* v = reinterpret_cast<float*>(camera + offsets[k]);
        if (IsBadWritePtr(v, 0x30)) return;
        v[0] = v[1] = v[7] = pose[k];
        v[2] = v[3] = 0.f;
        v[5] = v[6];
    }
}

bool ParseFloats(const char* text, float* out, int count);
int ScriptedButtons(LONG frame);
#include "Tour.inc"
bool TourHandAt(LONG frame, float* at) { return tour::active && tour::HandAt(frame, at); }
bool TourActive() { return tour::active; }

// The Hand's buttons (9 Dec 2026). The game's mouse thread (0x7DBD10) reads the buttons with
// GetAsyncKeyState through the import slot 0x8A9860 (VK 1 and 2, swapped when
// GetSystemMetrics(SM_SWAPBUTTON)), then posts message 0x8009 (wParam bit 1 left, 2 right,
// 4 shift, 8 ctrl, 0x10 middle; lParam the client point) to the game window, whose handler reads
// only the point. The presses themselves are window messages (ButtonWork below); the poll answers
// here too so every reader agrees: held down while a tour press key or a [capture] hand_press range
// holds, the real state otherwise.
using GetAsyncKeyStateFn = SHORT(WINAPI*)(int);
GetAsyncKeyStateFn RealGetAsyncKeyState;
volatile LONG ButtonsLogged = -1;
int ScriptedButtons(LONG frame) {   // bit 1 left, bit 2 right (the game's logical buttons)
    int b = tour::active ? tour::ButtonsAt(frame) : 0;
    for (int k = 0; k < PressCount; ++k) if (frame >= PressFrom[k] && frame < PressTo[k]) b |= PressButton[k];
    return b;
}
SHORT WINAPI CaptureGetAsyncKeyState(int key) {
    const SHORT real = RealGetAsyncKeyState(key);
    if (key != VK_LBUTTON && key != VK_RBUTTON) return real;
    const LONG frame = CameraFrames;
    const int b = ScriptedButtons(frame);
    if (InterlockedExchange(&ButtonsLogged, b) != b) Log("hand buttons %d (scripted) at camera frame %ld", b, frame);
    if (!b) return real;
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    const int logical = (key == VK_LBUTTON) != swapped ? 1 : 2;
    return (b & logical) ? SHORT(unsigned(USHORT(real)) | 0x8000u) : real;
}

// GGame::EnterCitadel 0x553E10 (__thiscall: ECX = GGame, room, force); called through
// __fastcall with EDX unused (both pop the two stack arguments).
using EnterCitadelFn = void(__fastcall*)(DWORD game, DWORD unused, int room, int force);
void CitadelWork(LONG frame) {
    while (CitadelDone < CitadelCount && frame >= CitadelFrame[CitadelDone]) {
        const int room = CitadelRoom[CitadelDone++];
        const DWORD game = *reinterpret_cast<const DWORD*>(GGamePointer);
        if (!game) { Log("citadel %d refused: GGame is null", room); continue; }
        const DWORD before = *reinterpret_cast<const DWORD*>(game + 0x205A28);
        if (room < 0) {
            // Leave: GGame::LeaveCitadel 0x553A70 (__fastcall, ECX = GGame). It sets the game to quit
            // unless [0xBEC284] is 7, so it is called only then.
            if (*reinterpret_cast<const DWORD*>(0xBEC284) != 7) { Log("citadel: leave refused ([0xBEC284] = %lu)", *reinterpret_cast<const DWORD*>(0xBEC284)); continue; }
            reinterpret_cast<void(__fastcall*)(DWORD)>(0x553A70)(game);
            Log("citadel: leave (mode %lu -> %lu)", before, *reinterpret_cast<const DWORD*>(game + 0x205A28));
            continue;
        }
        reinterpret_cast<EnterCitadelFn>(0x553E10)(game, 0, room, 0);
        Log("citadel: room %d requested (mode %lu -> %lu)", room, before, *reinterpret_cast<const DWORD*>(game + 0x205A28));
    }
}
// The Hand's button presses as the game takes them: its window procedure (0x7DC0xx) sets the button flags of the
// input object 0xE85204 (0x7E4B80) from WM_LBUTTONDOWN/UP and WM_RBUTTONDOWN/UP; message 0x8009's wParam is not
// read (only its position). So each change of the scripted buttons is posted to the game window [0xE8C0F4] as
// those messages at the Hand's point (the GetAsyncKeyState answer above keeps the mouse thread's view the same).
void ButtonWork(LONG frame) {
    static int last = 0;
    if (!PressCount && !tour::hasPress) return;
    const int b = ScriptedButtons(frame);
    if (b == last) return;
    const HWND window = reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)));
    POINT p = {};
    if (!window || !CaptureGetCursorPos(&p) || !ScreenToClient(window, &p)) { Log("hand buttons: no game window at camera frame %ld", frame); return; }
    const LPARAM at = LPARAM((DWORD(p.y) << 16) | (DWORD(p.x) & 0xFFFFu));
    const WPARAM held = WPARAM(((b & 1) ? MK_LBUTTON : 0) | ((b & 2) ? MK_RBUTTON : 0));
    for (int bit = 1; bit <= 2; bit <<= 1) {
        if ((b ^ last) & bit) {
            const UINT message = bit == 1 ? ((b & bit) ? WM_LBUTTONDOWN : WM_LBUTTONUP) : ((b & bit) ? WM_RBUTTONDOWN : WM_RBUTTONUP);
            PostMessageA(window, message, held, at);
            Log("hand button %s %s at %ld,%ld (client), camera frame %ld", bit == 1 ? "left" : "right", (b & bit) ? "down" : "up", p.x, p.y, frame);
        }
    }
    last = b;
}
void KeyTapWork(LONG frame) {
    if (!KeyTapCount) return;
    HWND window = reinterpret_cast<HWND>(uintptr_t(*reinterpret_cast<const DWORD*>(0x00E8C0F4)));
    if (!window || !IsWindow(window)) {
        WindowSearch search = {GetCurrentProcessId(), nullptr};
        EnumWindows(MatchGameWindow, reinterpret_cast<LPARAM>(&search));
        window = search.found;
    }
    if (!window) return;
    for (int k = 0; k < KeyTapCount; ++k) {
        if (KeyTapSent[k] || frame < KeyTapFrame[k]) continue;
        const int vk = KeyTapVk[k];
        const UINT scan = MapVirtualKeyA(static_cast<UINT>(vk), MAPVK_VK_TO_VSC) & 0xFFu;
        const bool ext = (vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE ||
            vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_DIVIDE;
        const DWORD base = 1u | (scan << 16) | (ext ? (1u << 24) : 0u);
        const LPARAM downLp = static_cast<LPARAM>(base);
        const LPARAM upLp = static_cast<LPARAM>(base | (1u << 30) | (1u << 31));
        PostMessageA(window, WM_KEYDOWN, static_cast<WPARAM>(vk), downLp);
        PostMessageA(window, WM_KEYUP, static_cast<WPARAM>(vk), upLp);
        KeyTapSent[k] = true;
        Log("key_tap: VK %d (scan 0x%02x) posted at camera frame %ld", vk, scan, frame);
    }
}
// Shots, citadel entries and the exit checks for a camera frame.
void FrameWork(LONG frame) {
    KeepDrawingWork();
    ButtonWork(frame);
    KeyTapWork(frame);
    CitadelWork(frame);
    // Shot frames are camera frames; the window shows the image of a frame or
    // two earlier (presentation queue).
    while (ShotsDone < ShotCount && frame >= ShotFrames[ShotsDone]) {
        const LONG at = ShotFrames[ShotsDone++];
        if (ShotMethod == ShotPipeline || ShotMethod == ShotBoth) pipe::Request(at);
        if (ShotMethod != ShotPipeline) WriteShot(at, ShotMethod == ShotBoth ? L"-screen" : L"");
        if (ShotFailures) End("a shot FAILED", 3);   // never go on writing stale or missing shots
    }
    pipe::Poll();
    if (frame % 15 == 0 && ShotsDone >= ShotCount && !pipe::Outstanding()) CheckExitFile();
    if (ExitAfterFrames && frame >= ExitAfterFrames) End("exit_after_frames reached", 2);
}

// [capture] follow: position and focus round the target, on the side the current view looks from.
bool FollowPose(LONG frame, float* current) {
    if (!FollowKind || frame < FollowFrom) return false;
    float target[3];
    if (!BWFollowTarget(FollowKind, current, target)) return false;
    float dx = current[0] - current[3], dz = current[2] - current[5];
    const float l = sqrtf(dx * dx + dz * dz);
    if (l > 1e-3f) { dx /= l; dz /= l; } else { dx = 0; dz = -1; }
    const float a = (FollowView[3] + FollowOrbit * float(frame - FollowFrom)) * 3.14159265f / 180.f;
    const float rx = dx * cosf(a) - dz * sinf(a), rz = dx * sinf(a) + dz * cosf(a);
    current[0] = target[0] + rx * FollowView[0]; current[1] = target[1] + FollowView[1]; current[2] = target[2] + rz * FollowView[0];
    current[3] = target[0]; current[4] = target[1] + FollowView[2]; current[5] = target[2];
    if (InterlockedIncrement(&FollowHits) % 300 == 1) Log("follow: target %.2f,%.2f,%.2f", target[0], target[1], target[2]);
    return true;
}
void __fastcall SetCameraDetour(float* position, float* focus) {
    InterlockedIncrement(&DetourSinceTick);
    const LONG frame = InterlockedIncrement(&CameraFrames);
    if (frame == 1) Log("first world camera frame");
    if (RecordKey && (GetAsyncKeyState(RecordKey) & 1)) RecordPose(position, focus);
    if (frame == 1 || frame % 600 == 0)
        Log("game camera %.3f,%.3f,%.3f -> %.3f,%.3f,%.3f",
            position[0], position[1], position[2], focus[0], focus[1], focus[2]);
    if (tour::active) {
        float current[6];
        if (tour::CameraPose(frame, current)) {
            memcpy(position, current, 3 * sizeof(float));
            memcpy(focus, current + 3, 3 * sizeof(float));
            if (tour::SyncOnAt(frame)) SyncGameCamera(current);
        }
        tour::Frame(frame);
    } else if (HasPose) {
        float t = 0;
        if (HasPoseTo && frame > MoveStart) t = MoveFrames > 0 ? float(frame - MoveStart) / float(MoveFrames) : 1.f;
        if (t > 1) t = 1;
        float current[6];
        for (int i = 0; i < 6; ++i) current[i] = Pose[i] + (PoseTo[i] - Pose[i]) * t;
        memcpy(position, current, 3 * sizeof(float));
        memcpy(focus, current + 3, 3 * sizeof(float));
        FollowPose(frame, current);
        memcpy(position, current, 3 * sizeof(float));
        memcpy(focus, current + 3, 3 * sizeof(float));
        if (SyncCamera && frame >= SyncCamera) { if (frame == SyncCamera) Log("game camera synced to the pose from here"); SyncGameCamera(current); }
        if (HasPoseTo && (frame == MoveStart || frame == MoveStart + MoveFrames))
            Log("camera %s %.3f,%.3f,%.3f -> %.3f,%.3f,%.3f", frame == MoveStart ? "leaves" : "reaches",
                current[0], current[1], current[2], current[3], current[4], current[5]);
    } else if (FollowKind) {
        float current[6] = {position[0], position[1], position[2], focus[0], focus[1], focus[2]};
        if (FollowPose(frame, current)) { memcpy(position, current, 12); memcpy(focus, current + 3, 12); }
    }
    FrameWork(frame);
    reinterpret_cast<SetCameraFn>(SetCameraTarget)(position, focus);
}

// Automated tours can start before the renderer's replacement meshes arrive.
// Hold the pre-simulation boundary, not the camera counter (animals would move).
// The renderer's asset thread owns and resets this manual-reset event at both
// load start and device teardown. Never create, set or reset it here.
static DWORD TourAssetWaitLimit() {
    if (!tour::active || CameraFrames != 0) return 0;
    wchar_t value[12] = {};
    const DWORD n = GetEnvironmentVariableW(L"BW_CAPTURE_WAIT_ASSETS_MS", value, _countof(value));
    if (!n || n >= _countof(value)) return 0;
    DWORD limit = 0;
    for (DWORD i = 0; i < n; ++i) {
        if (value[i] < L'0' || value[i] > L'9') return 0;
        if (limit < 120000u) limit = limit * 10u + DWORD(value[i] - L'0');
    }
    return limit > 120000u ? 120000u : limit;
}

static void WaitForTourAssets(DWORD limit) {
    if (!limit) return;
    const DWORD start = GetTickCount();
    HANDLE ready = nullptr;
    const char* result = "timeout";
    Log("tour assets: waiting up to %lu ms before simulation", limit);
    for (;;) {
        const DWORD elapsed = GetTickCount() - start;
        if (elapsed >= limit) break;
        if (!ready) {
            ready = OpenEventW(SYNCHRONIZE, FALSE, L"Local\\BWRemixAssetsReadyV1");
            if (!ready && elapsed >= 5000u) { result = "no renderer event"; break; }
        }
        DWORD slice = limit - elapsed;
        if (!ready && slice > 40u) slice = 40u;
        const DWORD count = ready ? 1u : 0u;
        const DWORD status = MsgWaitForMultipleObjectsEx(count, ready ? &ready : nullptr, slice, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (ready && status == WAIT_OBJECT_0) { result = "ready"; break; }
        if (status == WAIT_FAILED) { result = "wait failed"; break; }
        if (status == WAIT_TIMEOUT) continue;
        // Service the game's window and Remix messages without running a game
        // tick. Return to the deadline check even under sustained message traffic.
        MSG msg = {};
        bool closing = false;
        for (unsigned i = 0; i < 32 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == WM_QUIT) { PostQuitMessage(int(msg.wParam)); closing = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_CLOSE) { closing = true; break; }
        }
        if (closing) { result = "closing"; break; }
    }
    if (ready) CloseHandle(ready);
    Log("tour assets: %s after %lu ms", result, GetTickCount() - start);
}

extern "C" const char* BWSaveRootSummary();
// Replaces the game's autosave check at its one call site (game thread, between game turns). At save_at the game
// saves into save_slot through its own save routine, exactly where its autosave would; otherwise the check runs.
int __cdecl CaptureAutosave(int force) {
    if (SaveSlot >= 0 && !SaveDone && CameraFrames >= SaveAt) {
        SaveDone = 1;
        const char* root = BWSaveRootSummary();
        if (!root || !strstr(root, "\"state\":\"redirected\"")) Log("save refused: profiles are not redirected ([debug] save_root)");
        else {
            Log("save: slot %ld at camera frame %ld", SaveSlot, LONG(CameraFrames));
            reinterpret_cast<void(__cdecl*)(int)>(SaveGameSlot)(int(SaveSlot));
            Log("save: slot %ld written", SaveSlot);
            return 1;
        }
    }
    return reinterpret_cast<int(__cdecl*)(int)>(AutosaveCheck)(force);
}

extern "C" void __cdecl BeforeGameStart() {
    if (!LoadArmed && !LandArmed) return;
    const bool load = LoadArmed;
    LoadArmed = LandArmed = false;
    WaitForTourAssets(TourAssetWaitLimit());
    const DWORD game = *reinterpret_cast<const DWORD*>(GGamePointer);
    if (!game) { Log("load refused: GGame is null at game start"); return; }
    if (load) {
        strcpy_s(reinterpret_cast<char*>(LoadPathBuffer), 260, SavePath);
        *reinterpret_cast<DWORD*>(game + StartModeOffset) = StartModeLoadFile;
        Log("load requested: %s", SavePath);
    } else {
        *reinterpret_cast<DWORD*>(game + StartModeOffset) = StartModeSkirmish;
        Log("land requested: %ls", SkirmishSetup.script);
    }
}

__declspec(naked) void GameStartHook() {
    __asm {
        pushad
        pushfd
        call BeforeGameStart
        popfd
        popad
        push ebp            // the five original bytes: push ebp; mov ebp,esp; push -1
        mov ebp, esp
        push -1
        push GameStartResume
        ret
    }
}

bool ParseFloats(const char* text, float* out, int count) {
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = strtof(text, &end);
        if (end == text) return false;
        text = end;
        while (*text == ',' || *text == ' ') ++text;
    }
    return true;
}

bool SiblingPath(wchar_t (&out)[MAX_PATH], const wchar_t* name) {
    if (!GetModuleFileNameW(nullptr, out, MAX_PATH)) return false;
    wchar_t* slash = wcsrchr(out, L'\\');
    if (!slash) return false;
    return wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - out), name) == 0;
}

} // namespace
// The camera frame (frames since the pose was first applied), for the bridge's [dump] camera_frames.
LONG CameraFrameNow() { return CameraFrames; }
// Called by the bridge at every BeginScene. Once world frames have started, a
// BeginScene with no camera detour since the previous one for two ticks in a
// row means the world camera has stopped (inside the temple): the camera frame
// then advances here so shots, dumps and the exit keep their schedule.
void SceneTick() {
    if (!CameraFrames) return;
    if (InterlockedExchange(&DetourSinceTick, 0)) { TicksWithoutDetour = 0; return; }
    if (++TicksWithoutDetour < 2) return;
    if (TicksWithoutDetour == 2) Log("no world camera: frames advance at BeginScene");
    const LONG frame = InterlockedIncrement(&CameraFrames);
    FrameWork(frame);
}
} // namespace bw_capture

extern "C" void BWCaptureInstall() {
    using namespace bw_capture;
    wchar_t config[MAX_PATH];
    if (!SiblingPath(config, L"capture.ini") || GetFileAttributesW(config) == INVALID_FILE_ATTRIBUTES) return;
    if (!SiblingPath(LogPath, L"capture.log") || !SiblingPath(PosesPath, L"poses.txt")) return;
    StartTick = GetTickCount();
    DeleteFileW(LogPath);

    char text[512] = {};
    char configA[MAX_PATH] = {};
    WideCharToMultiByte(CP_ACP, 0, config, -1, configA, MAX_PATH, nullptr, nullptr);
    GetPrivateProfileStringA("capture", "save", "", SavePath, sizeof(SavePath), configA);
    GetPrivateProfileStringA("capture", "pose", "", text, sizeof(text), configA);
    HasPose = text[0] && ParseFloats(text, Pose, 6);
    if (text[0] && !HasPose) Log("pose ignored: expected six numbers, got '%s'", text);
    GetPrivateProfileStringW(L"capture", L"exit_when", L"", ExitPattern, MAX_PATH, config);
    ExitAfterFrames = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"exit_after_frames", 0, config));
    SaveSlot = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"save_slot", static_cast<UINT>(-1), config));
    SaveAt = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"save_at", 0, config));
    RecordKey = static_cast<int>(GetPrivateProfileIntW(L"capture", L"record_key", VK_F10, config));
    char poseTo[512] = {};
    GetPrivateProfileStringA("capture", "pose_to", "", poseTo, sizeof(poseTo), configA);
    HasPoseTo = HasPose && poseTo[0] && ParseFloats(poseTo, PoseTo, 6);
    if (poseTo[0] && !HasPoseTo) Log("pose_to ignored: needs pose and six numbers, got '%s'", poseTo);
    MoveStart = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"move_start", 0, config));
    MoveFrames = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"move_frames", 0, config));
    char shots[512] = {};
    GetPrivateProfileStringA("capture", "shots_at", "", shots, sizeof(shots), configA);
    GetPrivateProfileStringW(L"capture", L"shots_dir", L"", ShotsDir, MAX_PATH, config);
    {   // shot_method: screen (default: the screen copy after desktop duplication saw a new image, see dup), gdi (the
        // old screen copy only), pipeline (the renderer's back buffer, see pipe), both (pipeline + screen, for comparisons)
        char method[16] = {};
        GetPrivateProfileStringA("capture", "shot_method", "", method, sizeof(method), configA);
        ShotGdiOnly = _stricmp(method, "gdi") == 0;
        ShotMethod = ShotGdiOnly ? ShotGdi : _stricmp(method, "pipeline") == 0 ? ShotPipeline : _stricmp(method, "both") == 0 ? ShotBoth : ShotScreen;
        if (method[0] && ShotMethod == ShotScreen && _stricmp(method, "screen") != 0) Log("shot_method '%s' unknown: screen", method);
    }
    for (const char* cursor = shots; *cursor && ShotCount < MaxShots;) {
        char* end = nullptr;
        const long value = strtol(cursor, &end, 10);
        if (end == cursor) break;
        if (!ShotCount || value > ShotFrames[ShotCount - 1]) ShotFrames[ShotCount++] = value;
        cursor = end;
        while (*cursor == ',' || *cursor == ' ') ++cursor;
    }
    if (ShotCount && !ShotsDir[0]) { Log("shots_at ignored: no shots_dir"); ShotCount = 0; }
    GetPrivateProfileStringW(L"capture", L"land", L"", SkirmishSetup.script, MAX_PATH, config);
    char hand[128] = {};
    GetPrivateProfileStringA("capture", "hand", "", hand, sizeof(hand), configA);
    HasHand = hand[0] && ParseFloats(hand, Hand, 2);
    GetPrivateProfileStringA("capture", "hand_to", "", hand, sizeof(hand), configA);
    HasHandTo = HasHand && hand[0] && ParseFloats(hand, HandTo, 2);
    HandFrom = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"hand_from", 1, config));
    SyncCamera = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"sync_camera", 0, config));
    char press[256] = {};
    GetPrivateProfileStringA("capture", "hand_press", "", press, sizeof(press), configA);
    for (const char* cursor = press; *cursor && PressCount < MaxPress;) {
        char* end = nullptr;
        const long a = strtol(cursor, &end, 10);
        if (end == cursor || *end != '-') break;
        const long b = strtol(end + 1, &end, 10);
        int button = 1;
        if (*end == ':') { button = (end[1] == 'R' || end[1] == 'r') ? 2 : 1; end += 2; }
        PressFrom[PressCount] = a; PressTo[PressCount] = b; PressButton[PressCount++] = button;
        cursor = end;
        while (*cursor == ',' || *cursor == ' ') ++cursor;
    }
    char follow[64] = {};
    GetPrivateProfileStringA("capture", "follow", "", follow, sizeof(follow), configA);
    FollowKind = _stricmp(follow, "creature") == 0 ? 1 : _stricmp(follow, "villager") == 0 ? 2 : _stricmp(follow, "pig") == 0 ? 3 : 0;
    if (follow[0] && !FollowKind) Log("follow ignored: '%s' (creature, villager, pig)", follow);
    FollowFrom = static_cast<LONG>(GetPrivateProfileIntW(L"capture", L"follow_from", 1, config));
    GetPrivateProfileStringA("capture", "follow_view", "", follow, sizeof(follow), configA);
    if (follow[0] && !ParseFloats(follow, FollowView, 4)) Log("follow_view ignored: '%s'", follow);
    GetPrivateProfileStringA("capture", "follow_orbit", "0", follow, sizeof(follow), configA);
    FollowOrbit = strtof(follow, nullptr);
    if (FollowKind) Log("follow: kind %d from camera frame %ld, view %.1f,%.1f,%.1f,%.1f, orbit %.3f", FollowKind, FollowFrom, FollowView[0], FollowView[1], FollowView[2], FollowView[3], FollowOrbit);
    char citadel[256] = {};
    GetPrivateProfileStringA("capture", "citadel", "", citadel, sizeof(citadel), configA);
    for (const char* cursor = citadel; *cursor && CitadelCount < MaxCitadel;) {
        char* end = nullptr;
        const long room = strtol(cursor, &end, 10);
        if (end == cursor || *end != '@') break;   // room -1 = leave
        const long at = strtol(end + 1, &end, 10);
        CitadelRoom[CitadelCount] = int(room); CitadelFrame[CitadelCount] = at; ++CitadelCount;
        cursor = end;
        while (*cursor == ',' || *cursor == ' ') ++cursor;
    }
    wchar_t tourPath[MAX_PATH] = {};
    GetPrivateProfileStringW(L"capture", L"tour", L"", tourPath, MAX_PATH, config);
    if (tourPath[0] && tour::Load(tourPath)) {
        // The tour's shots and temple entries join the lists above (keys are in frame order).
        for (int k = 0; k < tour::count; ++k) {
            const tour::Key& key = tour::keys[k];
            if (key.kind == tour::Shot && ShotCount < MaxShots && (!ShotCount || key.frame > ShotFrames[ShotCount - 1])) ShotFrames[ShotCount++] = key.frame;
            if (key.kind == tour::Citadel && CitadelCount < MaxCitadel) { CitadelRoom[CitadelCount] = int(key.v[0]); CitadelFrame[CitadelCount++] = key.frame; }
            if (key.kind == tour::Hand || key.kind == tour::HandMove) HasHand = true;
            if (key.kind == tour::Press) tour::hasPress = true;
        }
        if (ShotCount && !ShotsDir[0]) { Log("tour shots ignored: no shots_dir"); ShotCount = 0; }
    }
    if (CitadelCount) Log("citadel: %d entries, first room %d at camera frame %ld", CitadelCount, CitadelRoom[0], CitadelFrame[0]);
    char keyTap[256] = {};
    GetPrivateProfileStringA("capture", "key_tap", "", keyTap, sizeof(keyTap), configA);
    for (const char* cursor = keyTap; *cursor && KeyTapCount < MaxKeyTaps;) {
        char* end = nullptr;
        const long vk = strtol(cursor, &end, 10);
        if (end == cursor || *end != '@') break;
        const long at = strtol(end + 1, &end, 10);
        if (vk > 0 && vk <= 255) {
            KeyTapVk[KeyTapCount] = static_cast<int>(vk);
            KeyTapFrame[KeyTapCount] = at;
            KeyTapSent[KeyTapCount] = false;
            ++KeyTapCount;
        }
        cursor = end;
        while (*cursor == ',' || *cursor == ' ') ++cursor;
    }
    if (KeyTapCount) Log("key_tap: %d entries, first VK %d at camera frame %ld", KeyTapCount, KeyTapVk[0], KeyTapFrame[0]);

    static constexpr char callDigest[] = "fd13781f2810e7504ff35ff3425038fd5530f5d5a6369283cd6decb6dac18575";
    static constexpr char startDigest[] = "19bad2162e08fd3b256f0af4024c51343feb7827eb43fd73dcfea11a662668d8";
    if (!bw_signature::Matches(reinterpret_cast<const unsigned char*>(SetCameraCall), 5, callDigest) || !bw_signature::Matches(reinterpret_cast<const unsigned char*>(GameStart), 5, startDigest)) {
        Log("refused: game code at the hook sites is not runblack.exe 1.42");
        return;
    }

    unsigned char patch[5] = {0xE8};
    const DWORD cameraRel = reinterpret_cast<DWORD>(&SetCameraDetour) - (SetCameraCall + 5);
    memcpy(patch + 1, &cameraRel, 4);
    if (!Patch(SetCameraCall, patch, 5)) { Log("refused: camera patch failed (%lu)", GetLastError()); return; }

    if (SavePath[0]) {
        if (GetFileAttributesA(SavePath) == INVALID_FILE_ATTRIBUTES) Log("save not found, starting normally: %s", SavePath);
        else LoadArmed = true;
    } else if (SkirmishSetup.script[0]) {
        static constexpr char setupReadDigest[] = "cf02a7cd931c78be604b9d98e46f32b4f94ce3c444b273e892bd166c924fa16a";
        unsigned char setupPatch[5] = {0xB8};   // mov eax, offset SkirmishSetup
        const DWORD setup = reinterpret_cast<DWORD>(&SkirmishSetup);
        memcpy(setupPatch + 1, &setup, 4);
        if (!bw_signature::Matches(reinterpret_cast<const unsigned char*>(SkirmishSetupRead), 5, setupReadDigest)) Log("land refused: skirmish start code differs");
        else if (!Patch(SkirmishSetupRead, setupPatch, 5)) Log("land patch failed (%lu)", GetLastError());
        else LandArmed = true;
        if (LandArmed && GetPrivateProfileIntW(L"capture", L"no_game_over", 0, config) != 0) {
            // 0x649B59 cmp byte [GGame+0x599C],bl / 0x649B5F jnz 0x64A67F (game already over: skip the check). The jnz
            // becomes a jmp, so the skirmish/multiplayer win-lose block never runs, as in a story game (flag 0x205A0C 0).
            static constexpr char overJumpDigest[] = "30777aa49a96f232fa0df2ae932b94a5925637b790d99c5b0c171194167c96c8";
            static const unsigned char overSkip[6] = {0xE9, 0x1B, 0x0B, 0x00, 0x00, 0x90};
            if (!bw_signature::Matches(reinterpret_cast<const unsigned char*>(0x649B5F), 6, overJumpDigest)) Log("no_game_over refused: game-over check code differs");
            else if (!Patch(0x649B5F, overSkip, 6)) Log("no_game_over patch failed (%lu)", GetLastError());
            else { NoGameOver = true; Log("no_game_over: skirmish game-over check skipped"); }
        }
    }
    if (HasHand) {
        // The import table slot of USER32!GetCursorPos (runblack.exe 1.42: 0x8A9878).
        DWORD* slot = reinterpret_cast<DWORD*>(0x8A9878);
        const DWORD real = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorPos"));
        if (*slot != real) Log("hand refused: import slot 0x8A9878 is not GetCursorPos");
        else {
            RealGetCursorPos = reinterpret_cast<GetCursorPosFn>(real);
            const DWORD mine = reinterpret_cast<DWORD>(&CaptureGetCursorPos);
            if (!Patch(0x8A9878, &mine, 4)) { Log("hand patch failed (%lu)", GetLastError()); HasHand = false; }
            else Log("hand: %.3f,%.3f%s from camera frame %ld; sync_camera=%ld", Hand[0], Hand[1], HasHandTo ? " (moving)" : "", HandFrom, SyncCamera);
        }
    }
    if (PressCount || tour::hasPress) {
        // The import table slot of USER32!GetAsyncKeyState (runblack.exe 1.42: 0x8A9860, the mouse thread's button reads).
        DWORD* slot = reinterpret_cast<DWORD*>(0x8A9860);
        const DWORD real = reinterpret_cast<DWORD>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetAsyncKeyState"));
        if (*slot != real) Log("hand_press refused: import slot 0x8A9860 is not GetAsyncKeyState");
        else {
            RealGetAsyncKeyState = reinterpret_cast<GetAsyncKeyStateFn>(real);
            const DWORD mine = reinterpret_cast<DWORD>(&CaptureGetAsyncKeyState);
            if (!Patch(0x8A9860, &mine, 4)) Log("hand_press patch failed (%lu)", GetLastError());
            else Log("hand buttons: %d hand_press ranges%s", PressCount, tour::hasPress ? ", tour press keys" : "");
        }
    }
    if (SaveSlot >= 0) {
        unsigned char autosave[5] = {0xE8};
        const DWORD oldRel = AutosaveCheck - (AutosaveCall + 5);
        memcpy(autosave + 1, &oldRel, 4);
        if (SaveSlot > 14 || SaveAt <= 0) { Log("save refused: save_slot must be 0-14 and save_at a camera frame"); SaveSlot = -1; }
        else if (!BytesAre(AutosaveCall, autosave, 5)) { Log("save refused: autosave call site differs"); SaveSlot = -1; }
        else {
            const DWORD rel = reinterpret_cast<DWORD>(&CaptureAutosave) - (AutosaveCall + 5);
            memcpy(autosave + 1, &rel, 4);
            if (!Patch(AutosaveCall, autosave, 5)) { Log("save patch failed (%lu)", GetLastError()); SaveSlot = -1; }
            else Log("save: slot %ld at camera frame %ld (game autosave call site)", SaveSlot, SaveAt);
        }
    }
    if (LoadArmed || LandArmed) {
        patch[0] = 0xE9;
        const DWORD startRel = reinterpret_cast<DWORD>(&GameStartHook) - (GameStart + 5);
        memcpy(patch + 1, &startRel, 4);
        if (!Patch(GameStart, patch, 5)) { Log("load hook patch failed (%lu)", GetLastError()); LoadArmed = LandArmed = false; }
    }
    Log("installed: save=%s land=%ls pose=%s exit_after_frames=%ld exit_when=%ls record_key=%d",
        SavePath[0] ? SavePath : "(none)", LandArmed ? SkirmishSetup.script : L"(none)", HasPose ? text : "(none)",
        ExitAfterFrames, ExitPattern[0] ? ExitPattern : L"(none)", RecordKey);
    if (HasPoseTo) Log("path: to %s from camera frame %ld over %ld frames", poseTo, MoveStart, MoveFrames);
    static const char* const methodNames[] = {"screen", "gdi", "pipeline", "both"};
    if (ShotCount && (ShotMethod == ShotPipeline || ShotMethod == ShotBoth) && !pipe::Init())
        Log("shots: FAILED: no shared memory for pipeline shots (%lu)", GetLastError());
    if (ShotCount) CloseHandle(CreateThread(nullptr, 0, ShotWatchdog, nullptr, 0, nullptr));
    KeepDrawing = GetPrivateProfileIntW(L"capture", L"keep_drawing", 0, config) != 0;
    if (ShotCount) Log("shots: %d, first at camera frame %ld, into %ls, method %s", ShotCount, ShotFrames[0], ShotsDir, methodNames[ShotMethod]);
}
