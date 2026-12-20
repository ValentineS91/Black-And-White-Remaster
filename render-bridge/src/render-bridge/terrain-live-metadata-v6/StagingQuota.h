#pragma once
#include <cstdint>
namespace bw_live_metadata {
constexpr unsigned GenericAttemptCapacity=2048,StagingRoleCount=3,StagingAttemptsPerRole=2;
constexpr int QueuedBlock36StagingRole=2;
constexpr unsigned StagingAttemptCapacity=StagingRoleCount*StagingAttemptsPerRole;
constexpr unsigned SurfaceRecordCapacity=GenericAttemptCapacity+StagingAttemptCapacity;
// Values are metadata only. This classifier never dereferences these addresses.
// The containing329-byte native body is separately pinned at fresh entry.
inline int StagingRole(std::uintptr_t caller,std::uintptr_t outputSlot) noexcept {
    if(caller==0x839724 && outputSlot==0xEDD474) return 0;
    if(caller==0x839776 && outputSlot==0xEDD478) return 1;
    if(caller==0x839724 || caller==0x839776 || outputSlot==0xEDD474 || outputSlot==0xEDD478) return -2;
    return -1;
}
}
