#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstdint>

namespace bw_live_metadata {
constexpr unsigned ClonePageBytes=4096,ClonePageCapacity=2056;
enum class CloneFailure : unsigned { None,Input,Geometry,Capacity,Reserve,Commit,SealRange,SealQuery,SealProtect,SealPriorProtection,SealReadback };
struct CloneResult { void** table=nullptr; CloneFailure reason=CloneFailure::None; DWORD lastError=0; };
struct CloneStats {
    std::uintptr_t base=0; unsigned reserveBytes=0,capacity=0,reserveAttempts=0,slots=0,committed=0,sealed=0;
};
// Immutable operations allow fault injection in an own-process test. The live
// host uses only these ordinary Win32 functions, never a native game address.
struct CloneOperations {
    decltype(&VirtualAlloc) allocate=&VirtualAlloc;
    decltype(&VirtualProtect) protect=&VirtualProtect;
    decltype(&VirtualQuery) query=&VirtualQuery;
    decltype(&GetSystemInfo) systemInfo=&GetSystemInfo;
};
class CloneArena final {
    const CloneOperations operations_;
    SRWLOCK lock_=SRWLOCK_INIT;
    void* base_=nullptr;
    unsigned slots_=0,committed_=0,sealed_=0,reserveAttempts_=0;
    CloneFailure initialFailure_=CloneFailure::None;
    DWORD initialError_=0;
    unsigned char state_[ClonePageCapacity]={}; // 0 reserved/failed,1 RW,2 RO
public:
    explicit CloneArena(CloneOperations operations={}) noexcept : operations_(operations) {}
    CloneArena(const CloneArena&)=delete;
    CloneArena& operator=(const CloneArena&)=delete;
    // Storage is never recycled or freed. Every published table and record
    // retains its original identity until process exit, including refused slots.
    CloneResult Copy(void* const* original,unsigned count) noexcept;
    CloneResult Seal(void** table) noexcept;
    CloneStats Stats() noexcept;
};
const char* CloneFailureName(CloneFailure) noexcept;
}
