#pragma once
// Free virtual address space of this 32-bit process, split at 2 GB (17 Dec 2026, large-address-aware trial).
// Unsigned arithmetic throughout: addresses at or above 0x80000000 are ordinary values here.
#include <windows.h>
#include <cstdint>

namespace bw_address_space {

constexpr std::uint64_t TwoGB = 0x80000000ull;

struct Summary {
    std::uint64_t freeLow = 0, freeHigh = 0;         // MEM_FREE bytes below / at or above 2 GB
    std::uint64_t largestLow = 0, largestHigh = 0;   // largest span usable after allocation-granularity alignment
    std::uint64_t maxAddress = 0;                    // lpMaximumApplicationAddress + 1
    bool complete = false;
};

inline void AddSpan(Summary& s, std::uint64_t from, std::uint64_t to, std::uint64_t mask) {
    if (to <= from) return;
    const bool high = from >= TwoGB;
    (high ? s.freeHigh : s.freeLow) += to - from;
    const std::uint64_t aligned = (from + mask) & ~mask;
    if (aligned < to) {
        std::uint64_t& largest = high ? s.largestHigh : s.largestLow;
        if (to - aligned > largest) largest = to - aligned;
    }
}

inline Summary Measure() {
    Summary s;
    SYSTEM_INFO sys = {}; GetSystemInfo(&sys);
    const std::uint64_t mask = sys.dwAllocationGranularity ? sys.dwAllocationGranularity - 1 : 0xffff;
    const std::uint64_t end = std::uint64_t(reinterpret_cast<std::uintptr_t>(sys.lpMaximumApplicationAddress)) + 1;
    s.maxAddress = end;
    std::uint64_t at = reinterpret_cast<std::uintptr_t>(sys.lpMinimumApplicationAddress);
    while (at < end) {
        MEMORY_BASIC_INFORMATION m = {};
        if (VirtualQuery(reinterpret_cast<const void*>(static_cast<std::uintptr_t>(at)), &m, sizeof(m)) != sizeof(m)) return s;
        std::uint64_t next = std::uint64_t(reinterpret_cast<std::uintptr_t>(m.BaseAddress)) + m.RegionSize;
        if (next <= at) return s;
        if (next > end) next = end;
        if (m.State == MEM_FREE) {
            if (at < TwoGB && next > TwoGB) { AddSpan(s, at, TwoGB, mask); AddSpan(s, TwoGB, next, mask); }
            else AddSpan(s, at, next, mask);
        }
        at = next;
    }
    s.complete = true;
    return s;
}

// True when this process really has more than 2 GB of user address space: the executable carries
// IMAGE_FILE_LARGE_ADDRESS_AWARE and the system honours it (64-bit Windows, or /3GB on 32-bit).
inline bool LargeAddressAware(WORD* characteristics = nullptr, std::uint64_t* maxAddress = nullptr) {
    const auto base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    WORD flags = 0;
    if (base) {
        const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew < 4096 - LONG(sizeof(IMAGE_NT_HEADERS32))) {
            const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) flags = nt->FileHeader.Characteristics;
        }
    }
    SYSTEM_INFO sys = {}; GetSystemInfo(&sys);
    const std::uint64_t top = std::uint64_t(reinterpret_cast<std::uintptr_t>(sys.lpMaximumApplicationAddress)) + 1;
    if (characteristics) *characteristics = flags;
    if (maxAddress) *maxAddress = top;
    return (flags & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0 && top > TwoGB;
}

} // namespace bw_address_space
