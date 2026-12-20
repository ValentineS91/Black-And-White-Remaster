#pragma once
#include <Windows.h>
#include <cstdint>
namespace bw_metadata_cells {
constexpr DWORD CellBase=0xFC0B40,CellCount=4;
constexpr DWORD Original[4]={0x873700,0x871E50,0x871E50,0x85D7F0};
constexpr DWORD Thunk[4]={0x8A8D80,0x8A8D88,0x8A8D90,0x8A8D98};
static_assert((CellBase&3)==0 && CellBase+CellCount*4==0xFC0B50,"Fixed aligned bounded cell range");
enum class Outcome { RefusedUnchanged,Committed,PartialKnownForwarding,FatalUnknownForwarding };
enum class Reason { MissingAdmission,RangeRefused,InvalidRoute,InitialCellMismatch,CompareExchangeFailed,VerifiedAllRoutes };
struct Result { Outcome outcome=Outcome::RefusedUnchanged; unsigned exposed=0; Reason reason=Reason::MissingAdmission; };
// Only four fixed admitted RW data cells. This interface cannot modify code or
// page protections. Published original/router targets must outlive all readers.
class Backend {
public:
    virtual bool AdmittedReadWriteRange() noexcept=0;
    virtual bool Read(unsigned index,DWORD& value) noexcept=0;
    virtual bool CompareExchange(unsigned index,DWORD expected,DWORD desired,DWORD& previous) noexcept=0;
    virtual ~Backend()=default;
};
// Requires complete external candidate/module/thunk admission and immutable
// originals already published with observation DISABLED. Never enables it.
Result Activate(Backend&,const DWORD (&routes)[4],bool admissionAndPublication) noexcept;
}
