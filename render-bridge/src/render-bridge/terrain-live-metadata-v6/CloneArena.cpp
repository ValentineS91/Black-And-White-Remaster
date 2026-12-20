#include "CloneArena.h"
#include <cstring>

namespace bw_live_metadata {
namespace {
struct ArenaLock { SRWLOCK& value; explicit ArenaLock(SRWLOCK& v) noexcept:value(v){AcquireSRWLockExclusive(&value);} ~ArenaLock() noexcept{ReleaseSRWLockExclusive(&value);} };
CloneResult Fail(CloneFailure reason,DWORD error=0) noexcept { return {nullptr,reason,error}; }
}
const char* CloneFailureName(CloneFailure value) noexcept {
    switch(value) {
    case CloneFailure::None:return "none"; case CloneFailure::Input:return "clone-input";
    case CloneFailure::Geometry:return "clone-page-geometry"; case CloneFailure::Capacity:return "clone-budget";
    case CloneFailure::Reserve:return "clone-reserve"; case CloneFailure::Commit:return "clone-commit";
    case CloneFailure::SealRange:return "publish-clone-range"; case CloneFailure::SealQuery:return "publish-clone-query";
    case CloneFailure::SealProtect:return "publish-protect"; case CloneFailure::SealPriorProtection:return "publish-prior-protection";
    case CloneFailure::SealReadback:return "publish-protection-readback";
    }
    return "clone-unknown";
}
CloneResult CloneArena::Copy(void* const* original,unsigned count) noexcept {
    if(!original || !count || count>49) return Fail(CloneFailure::Input);
    ArenaLock guard(lock_);
    if(initialFailure_!=CloneFailure::None) return Fail(initialFailure_,initialError_);
    if(!base_) {
        SYSTEM_INFO info={}; operations_.systemInfo(&info);
        if(info.dwPageSize!=ClonePageBytes || info.dwAllocationGranularity!=65536) {
            initialFailure_=CloneFailure::Geometry; return Fail(initialFailure_);
        }
        ++reserveAttempts_;
        base_=operations_.allocate(nullptr,ClonePageCapacity*ClonePageBytes,MEM_RESERVE,PAGE_NOACCESS);
        if(!base_) { initialError_=GetLastError(); initialFailure_=CloneFailure::Reserve; return Fail(initialFailure_,initialError_); }
    }
    if(slots_==ClonePageCapacity) return Fail(CloneFailure::Capacity);
    const unsigned slot=slots_++;
    auto* page=static_cast<unsigned char*>(base_)+slot*ClonePageBytes;
    void* committed=operations_.allocate(page,ClonePageBytes,MEM_COMMIT,PAGE_READWRITE);
    if(!committed) return Fail(CloneFailure::Commit,GetLastError());
    // An unexpected nonexact mapping is never used. Our Win32 backend cannot
    // produce it, but supplied test operations must not authorize another range.
    if(committed!=page) return Fail(CloneFailure::Commit,ERROR_INVALID_ADDRESS);
    ++committed_; state_[slot]=1;
    std::memcpy(page,original,count*sizeof(void*));
    return {reinterpret_cast<void**>(page),CloneFailure::None,0};
}
CloneResult CloneArena::Seal(void** table) noexcept {
    ArenaLock guard(lock_);
    const auto address=reinterpret_cast<std::uintptr_t>(table),base=reinterpret_cast<std::uintptr_t>(base_);
    if(!base || address<base || address-base>=slots_*ClonePageBytes || (address-base)%ClonePageBytes) return Fail(CloneFailure::SealRange);
    const unsigned slot=static_cast<unsigned>((address-base)/ClonePageBytes);
    if(state_[slot]!=1) return Fail(CloneFailure::SealRange);
    MEMORY_BASIC_INFORMATION before={};
    if(operations_.query(table,&before,sizeof(before))!=sizeof(before)) return Fail(CloneFailure::SealQuery,GetLastError());
    if(before.AllocationBase!=base_ || before.State!=MEM_COMMIT || before.Type!=MEM_PRIVATE || before.Protect!=PAGE_READWRITE) return Fail(CloneFailure::SealQuery);
    DWORD old=0;
    if(!operations_.protect(table,ClonePageBytes,PAGE_READONLY,&old)) return Fail(CloneFailure::SealProtect,GetLastError());
    if(old!=PAGE_READWRITE) return Fail(CloneFailure::SealPriorProtection);
    MEMORY_BASIC_INFORMATION after={};
    if(operations_.query(table,&after,sizeof(after))!=sizeof(after)) return Fail(CloneFailure::SealReadback,GetLastError());
    if(after.AllocationBase!=base_ || after.State!=MEM_COMMIT || after.Type!=MEM_PRIVATE || after.Protect!=PAGE_READONLY) return Fail(CloneFailure::SealReadback);
    state_[slot]=2; ++sealed_;
    return {table,CloneFailure::None,0};
}
CloneStats CloneArena::Stats() noexcept {
    ArenaLock guard(lock_);
    return {reinterpret_cast<std::uintptr_t>(base_),base_?ClonePageCapacity*ClonePageBytes:0,ClonePageCapacity,reserveAttempts_,slots_,committed_,sealed_};
}
}
