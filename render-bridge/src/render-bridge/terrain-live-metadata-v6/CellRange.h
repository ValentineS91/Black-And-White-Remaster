#pragma once
#include "CellDispatch.h"
namespace bw_metadata_cells {
enum class RangeReason { Accepted,QueryFailed,NotCommitted,NotImage,WrongAllocation,AcceptedCopyOnWrite,WrongProtection,OutsideRegion };
struct RangeObservation {
    std::uint32_t returnedBytes=0,base=0,allocationBase=0,allocationProtect=0,regionBytes=0,state=0,protect=0,type=0,error=0;
};
// Root-authorized v4: exact cached readable data4 or COW8 only. Native image,
// allocation, complete fixed range and all non-protection guards stay intact.
// No executable/guard/noaccess/nocache/writecombine/unknown modifiers admitted.
// This helper never changes protections or memory.
inline RangeReason ClassifyRange(const RangeObservation& r) noexcept {
    if(r.returnedBytes!=sizeof(MEMORY_BASIC_INFORMATION)) return RangeReason::QueryFailed;
    if(r.state!=MEM_COMMIT) return RangeReason::NotCommitted;
    if(r.type!=MEM_IMAGE) return RangeReason::NotImage;
    if(r.allocationBase!=0x400000) return RangeReason::WrongAllocation;
    if(r.protect!=PAGE_READWRITE && r.protect!=PAGE_WRITECOPY) return RangeReason::WrongProtection;
    if(r.base>CellBase || std::uint64_t(r.base)+r.regionBytes<std::uint64_t(CellBase)+16) return RangeReason::OutsideRegion;
    return r.protect==PAGE_WRITECOPY?RangeReason::AcceptedCopyOnWrite:RangeReason::Accepted;
}
inline bool RangeAccepted(RangeReason r) noexcept { return r==RangeReason::Accepted || r==RangeReason::AcceptedCopyOnWrite; }
}
