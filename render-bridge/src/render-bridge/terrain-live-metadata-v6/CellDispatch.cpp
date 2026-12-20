#include "CellDispatch.h"
namespace bw_metadata_cells {
namespace {
Outcome Known(Backend& b,const DWORD (&r)[4],bool allRoutes) noexcept {
    bool routed=true;
    for(unsigned i=0;i<4;++i) { DWORD v=0; if(!b.Read(i,v) || (v!=Original[i] && v!=r[i])) return Outcome::FatalUnknownForwarding; routed=routed && v==r[i]; }
    return allRoutes && routed?Outcome::Committed:Outcome::PartialKnownForwarding;
}
}
Result Activate(Backend& b,const DWORD (&routes)[4],bool admitted) noexcept {
    Result result;
    if(!admitted) return result;
    result.reason=Reason::RangeRefused;
    if(!b.AdmittedReadWriteRange()) return result;
    result.reason=Reason::InvalidRoute;
    for(unsigned i=0;i<4;++i) {
        if(!routes[i] || routes[i]==Original[i]) return result;
    }
    for(unsigned i=0;i<4;++i) {
        DWORD v=0; if(!b.Read(i,v) || v!=Original[i]) { result.reason=Reason::InitialCellMismatch;result.outcome=Known(b,routes,false);return result; }
    }
    for(unsigned i=0;i<4;++i) {
        DWORD previous=0;
        if(!b.CompareExchange(i,Original[i],routes[i],previous) || previous!=Original[i]) {
            result.reason=Reason::CompareExchangeFailed;result.outcome=Known(b,routes,false);return result;
        }
        result.exposed|=1u<<i;
    }
    result.reason=Reason::VerifiedAllRoutes;result.outcome=Known(b,routes,true);return result;
}
}
