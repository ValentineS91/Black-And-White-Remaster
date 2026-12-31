// Emergency reserve (29 Dec 2026). The game is a 32-bit process and can run out of address space; an operator new that
// finds none throws std::bad_alloc, and where nobody catches it (figure pictures, the sea, weather, interiors) that ends
// the game. [memory] reserve_mb=N (0 = off, the old behaviour) sets N MB of address space aside at start-up; it costs no
// memory. When an operator new of this hook fails, the block is given back to the system and the allocation is tried
// again. Once per frame the game thread logs that, pauses the terrain work done ahead of need (worker::Relieve) and,
// after RetryFrames, sets a new block aside if plenty is free.
//  - Only this hook: it is linked with its own static C runtime, so the handler is not seen by the game or a driver.
//  - Only operator new. malloc never asks the handler (its callers check for null), nor do Direct3D or COM objects.
//  - _set_new_handler, not std::set_new_handler (the same slot): it is told the size, so a request the block could not
//    hold does not spend it, and returning 0 lets operator new throw std::bad_alloc itself, as without a handler.
#include <new.h>
namespace terrain_mesh { namespace worker { static void Relieve(bool asked); } }   // TerrainWorker.inc
namespace memory_reserve {
static const LONG RetryFrames = 240;         // bridge frames, as terrain_mesh::RefusedRetry
static const SIZE_T Slack = 128 * 1024;      // what the heap may add to a request
static SIZE_T reserveBytes = 0;              // 0 = off
static void* volatile block = nullptr;       // the address space set aside; set by the game thread, taken by any
static volatile LONG giving = 0;             // threads inside the give-back
static volatile LONG given = 0, failed = 0;  // blocks given back; calls of the handler. Never reset
static volatile LONG askedKb = 0;            // the last request that failed
static thread_local LONG givenSeen = 0;      // of "given": this thread has tried again since
// This thread copes with a refusal and its work can wait (the mesh worker): it never spends the reserve.
static thread_local bool optional = false;

// Any thread, with any lock held: no allocation, no log, no lock.
static int __cdecl OnRefused(size_t bytes) {
    if (optional) return 0;
    InterlockedExchange(&askedKb, LONG(bytes >> 10));
    int again = 0;
    if (bytes <= reserveBytes - Slack) {
        InterlockedIncrement(&giving);
        void* p = InterlockedExchangePointer(&block, nullptr);
        if (p) { VirtualFree(p, 0, MEM_RELEASE); InterlockedIncrement(&given); }
        InterlockedDecrement(&giving);
        // Another thread may be giving it back at this moment, or have done so since this one's attempt failed. It needs no
        // lock for that, but on a busy PC it can lose its turn for a while: wait by the clock, not by a number of tries.
        const DWORD since = GetTickCount();
        for (int k = 0; !p && giving && GetTickCount() - since < 2000; ++k) { if (k < 200) SwitchToThread(); else Sleep(1); }
        const LONG now = given;
        if (now != givenSeen) { givenSeen = now; again = 1; }
    }
    InterlockedIncrement(&failed);   // last: the game thread then sees the rest
    return again;
}

// [memory] fail_alloc_kb=N (test only; 0 = off): while the reserve is held, the heap refuses this hook's requests of N KB
// or more, as a full address space would. Done in the hook's own import table, so no other module is touched.
using HeapAllocFn = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
static HeapAllocFn heapAlloc = nullptr;
static SIZE_T failBytes = 0;
static LPVOID WINAPI FailingHeapAlloc(HANDLE heap, DWORD flags, SIZE_T bytes) {
    return bytes >= failBytes && block ? nullptr : heapAlloc(heap, flags, bytes);
}
static bool FailHeap() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&OnRefused), &self)) return false;
    unsigned char* base = reinterpret_cast<unsigned char*>(self);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    const DWORD at = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!at) return false;
    for (auto d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + at); d->Name; ++d) {
        if (!d->OriginalFirstThunk) continue;
        const auto names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + d->OriginalFirstThunk);
        const auto slots = reinterpret_cast<IMAGE_THUNK_DATA32*>(base + d->FirstThunk);
        for (int k = 0; names[k].u1.AddressOfData; ++k) {
            if (IMAGE_SNAP_BY_ORDINAL32(names[k].u1.Ordinal) ||
                strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[k].u1.AddressOfData)->Name, "HeapAlloc") != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&slots[k], sizeof(slots[k]), PAGE_READWRITE, &old)) return false;
            heapAlloc = reinterpret_cast<HeapAllocFn>(slots[k].u1.Function);
            slots[k].u1.Function = reinterpret_cast<DWORD>(&FailingHeapAlloc);
            VirtualProtect(&slots[k], sizeof(slots[k]), old, &old);
            return true;
        }
    }
    return false;
}

static void Say(const char* what, LONG frame) {
    if (!LogFile) return;
    const auto space = bw_address_space::Measure();
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"memory-reserve\",\"what\":\"%s\",\"frame\":%ld,\"camera\":%ld,\"mb\":%lu,\"held\":%d,\"asked_kb\":%ld,\"given_back\":%ld,\"failed\":%ld,\"free_mb\":%lu,\"largest_free_mb\":%lu}\n",
        what, frame, bw_capture::CameraFrameNow(), DWORD(reserveBytes >> 20), block ? 1 : 0, askedKb, given, failed,
        DWORD((space.freeLow + space.freeHigh) >> 20), DWORD((std::max)(space.largestLow, space.largestHigh) >> 20));
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// Only if at least twice its size stays free in one piece and five times in all: the reserve must not cause a shortage.
static bool SetAside() {
    const auto space = bw_address_space::Measure();
    if ((std::max)(space.largestLow, space.largestHigh) < 3ull * reserveBytes || space.freeLow + space.freeHigh < 6ull * reserveBytes) return false;
    void* p = VirtualAlloc(nullptr, reserveBytes, MEM_RESERVE, PAGE_NOACCESS);
    if (!p) return false;
    InterlockedExchangePointer(&block, p);
    return true;
}
static void Configure(const wchar_t* configuration) {
    const int mb = (std::min)(256, int(GetPrivateProfileIntW(L"memory", L"reserve_mb", 0, configuration)));
    if (mb <= 0) return;
    reserveBytes = SIZE_T(mb) << 20;
    const bool held = SetAside();
    _set_new_handler(&OnRefused);
    failBytes = SIZE_T(GetPrivateProfileIntW(L"memory", L"fail_alloc_kb", 0, configuration)) << 10;
    if (failBytes && !FailHeap()) failBytes = 0;
    Say(held ? "set-aside" : "not-set-aside", 0);
}
// Game thread, once per frame.
static void Tick(LONG frame) {
    if (!reserveBytes) return;
    static LONG failedSeen = 0, givenLogged = 0, retryAt = 0, logNext = 0;
    const LONG now = failed;
    if (now != failedSeen) {
        failedSeen = now;
        retryAt = frame + RetryFrames;
        terrain_mesh::worker::Relieve(true);
        const bool spent = given != givenLogged;
        if (spent || frame >= logNext) { givenLogged = given; logNext = frame + 600; Say(spent ? "given-back" : "refused", frame); }
    }
    if (block || frame < retryAt) return;
    retryAt = frame + RetryFrames;
    if (SetAside()) Say("set-aside-again", frame);
}
} // namespace memory_reserve
