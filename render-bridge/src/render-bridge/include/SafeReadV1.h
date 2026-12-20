#pragma once
// Game-memory reads of the hook (18 Dec 2026, large-address-aware follow-up).
// The handled access violations (500-1500 a run, all inside memcpy) came from the [sky] fire_skip_class walk:
// it took every word of a particle system's memory (floats such as 0x3F800000, fill words 0xCDCDCDCD) as an
// object pointer and read its vtable. Those candidate pointers are now tested first (PlausibleObject:
// 4-aligned and in a committed readable region, VirtualQuery with a per-thread region cache), so the walk
// never faults. Ordinary copies of known game structures stay a plain memcpy: checking each of them cost
// ~2.7 ms a frame at the village. Their __try remains, and any fault it catches is counted by call site
// ("safe-read" in render-bridge.jsonl, offsets into RenderBridge.asi for RenderBridge.map), so a new faulting
// read shows up instead of hiding. Unsigned arithmetic throughout: an address at or above 0x80000000 is an
// ordinary address (large-address-aware exe), never a sign of "invalid".
#include <windows.h>
#include <intrin.h>
#include <cstdint>
#include <cstring>
#include <cstdio>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace bw_safe_read {

struct Site { volatile LONG at; volatile LONG refused; volatile LONG caught; };
inline Site sites[24] = {};
inline volatile LONG refusedTotal = 0, caughtTotal = 0;
// Per-run counts for the "safe-read" line: checked copies, Readable() calls and VirtualQuery calls.
inline volatile LONG copies = 0, checks = 0, queries = 0;

inline void Note(const void* caller, bool caught) {
    const LONG at = LONG(uintptr_t(caller) - uintptr_t(&__ImageBase));
    InterlockedIncrement(caught ? &caughtTotal : &refusedTotal);
    for (Site& s : sites) {
        LONG now = s.at;
        if (!now) now = InterlockedCompareExchange(&s.at, at, 0), now = now ? now : at;
        if (now == at) { InterlockedIncrement(caught ? &s.caught : &s.refused); return; }
    }
}

// Readable regions remembered per thread (16, replaced in turn), so the walk's candidate tests rarely query.
// A remembered region may be freed later; the read that follows a test is still a guarded Copy.
struct Region { uintptr_t from = 0, to = 0; };
constexpr int Remembered = 16;
inline thread_local Region regions[Remembered];
inline thread_local int nextRegion = 0;

inline void Forget() { for (Region& r : regions) r = {}; }

inline bool ReadableProtect(DWORD protect) {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    switch (protect & 0xff) {
    case PAGE_READONLY: case PAGE_READWRITE: case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ: case PAGE_EXECUTE_READWRITE: case PAGE_EXECUTE_WRITECOPY: return true;
    default: return false;
    }
}

inline bool Readable(const void* address, size_t bytes) {
    const uintptr_t from = uintptr_t(address);
    if (from < 0x10000u || !bytes || from > UINTPTR_MAX - bytes) return false;
    const uintptr_t end = from + bytes;
    checks = checks + 1;
    for (const Region& r : regions) if (from >= r.from && end <= r.to) return true;
    uintptr_t current = from;
    while (current < end) {
        MEMORY_BASIC_INFORMATION m = {};
        InterlockedIncrement(&queries);
        if (VirtualQuery(reinterpret_cast<const void*>(current), &m, sizeof(m)) != sizeof(m) ||
            m.State != MEM_COMMIT || !ReadableProtect(m.Protect)) return false;
        const uintptr_t base = uintptr_t(m.BaseAddress), next = base + m.RegionSize;
        if (next <= current) return false;
        regions[nextRegion] = {base, next};
        nextRegion = (nextRegion + 1) % Remembered;
        current = next;
    }
    return true;
}

// Copy bytes from address; false if the copy faulted (counted against the caller).
inline bool Copy(void* out, const void* address, size_t bytes, const void* caller) {
    copies = copies + 1;   // statistics only: not atomic, so it costs nothing measurable
    if (!out || !address || !bytes) return false;
    __try { std::memcpy(out, address, bytes); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { Forget(); Note(caller, true); return false; }
}

// A plausible C++ object pointer of the game: 4-aligned and readable for its vtable slot.
inline bool PlausibleObject(DWORD obj) {
    if (obj < 0x01000000u || (obj & 3u)) return false;
    if (Readable(reinterpret_cast<const void*>(uintptr_t(obj)), 4)) return true;
    InterlockedIncrement(&refusedTotal);   // a word that would have faulted before 18 Dec
    return false;
}

// One "safe-read" line: totals and the call sites (offsets into RenderBridge.asi).
inline void Describe(FILE* f, long frame, long camera) {
    static LONG lastCopies = 0, lastChecks = 0, lastQueries = 0; static long lastFrame = 0;
    const LONG c = copies, k = checks, q = queries; const long span = frame > lastFrame ? frame - lastFrame : 1;
    std::fprintf(f, "{\"event\":\"safe-read\",\"frame\":%ld,\"camera\":%ld,\"copies_per_frame\":%.1f,\"checks_per_frame\":%.1f,\"queries_per_frame\":%.1f,\"refused\":%ld,\"caught\":%ld,\"sites\":[",
        frame, camera, double(c - lastCopies) / span, double(k - lastChecks) / span, double(q - lastQueries) / span, refusedTotal, caughtTotal);
    lastCopies = c; lastChecks = k; lastQueries = q; lastFrame = frame;
    bool first = true;
    for (const Site& s : sites) {
        if (!s.at) break;
        std::fprintf(f, "%s{\"rva\":\"0x%lx\",\"refused\":%ld,\"caught\":%ld}", first ? "" : ",", s.at, s.refused, s.caught);
        first = false;
    }
    std::fprintf(f, "]}\n");
}

}  // namespace bw_safe_read
