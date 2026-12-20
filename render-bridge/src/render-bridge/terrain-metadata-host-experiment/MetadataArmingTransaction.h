#pragma once
// Offline transaction model. Backend has no live implementation in this folder.
#include "../terrain-routing-experiment/TerrainOriginalRouter.h"
#include "../terrain-startup-experiment/ReadOnlyStartupPins.h"

namespace bw_metadata_arming {
using Address=std::uint32_t;
struct FilePin { DWORD bytes=0; unsigned char sha256[32]={}; };
struct Entries { Address producer=0,stepPriority=0,stepLoop=0,initializer=0; };
struct Originals { Address producer=0,step=0,initializer=0; };
// A receipt is created only by a successful existing Router::PublishOnce.
// It cannot be manufactured by setting a public published=true input.
class RouterReceipt {
public:
    RouterReceipt() noexcept;
    static RouterReceipt Publish(bw_terrain_routing::Router&) noexcept;
    bool Valid() const noexcept { return owner_!=nullptr; }
    const Entries& RoutingEntries() const noexcept { return entries_; }
    const Originals& OriginalEntries() const noexcept { return originals_; }
private:
    explicit RouterReceipt(const bw_terrain_routing::Router*) noexcept;
    const bw_terrain_routing::Router* const owner_;
    const Entries entries_;
    const Originals originals_;
};
struct Manifest {
    unsigned char ancestorSha256[32]={}; // pinned Classic89d2 or Lab a770
    FilePin candidate,routerModule;
    Address gameBase=0,candidateImageBytes=0,candidateEntryRva=0,entryStubReturnRva=0;
    WORD machine=0,characteristics=0,dllCharacteristics=0;
};
enum class PhaseKind { Unknown, Late, ControlledFreshEntryStub };
struct PhaseCertificate {
    PhaseKind kind=PhaseKind::Unknown;
    bool independentlyVerified=false,loaderInitializationFinished=false;
    bool originalEntryUnexecuted=false,relevantThreadsQuiescent=false;
    Address candidateEntryRva=0,entryStubReturnRva=0;
};
struct ModuleEvidence {
    Address base=0,imageBytes=0;
    bool mappedIdentityMatchesPinnedFile=false,canonicalLocalPathVerified=false;
    bw_startup_pin::PinResult filePin={};
};
struct Admission {
    PhaseCertificate phase;
    ModuleEvidence game,stub,wrapper,router;
    bool candidateHeadersVerified=false,loaderChainVerified=false;
    bool routerEntriesExecutableAndLifetimePinned=false;
    WORD machine=0,characteristics=0,dllCharacteristics=0;
    Address entryRva=0,tlsDirectoryBytes=0,relocationDirectoryBytes=0;
};
struct Region {
    Address base=0,bytes=0,allocationBase=0;
    DWORD protection=0;
    bool committed=false,imageMapping=false;
};
class MemoryBackend {
public:
    virtual ~MemoryBackend()=default;
    virtual bool Read(Address,void*,unsigned) noexcept=0;
    virtual bool Query(Address,Region&) noexcept=0;
    // A false return may still have changed protection or written partial bytes.
    // The transaction attempts rollback even for the failing operation.
    virtual bool Protect(Address,unsigned,DWORD,DWORD& previous) noexcept=0;
    virtual bool Write(Address,const void*,unsigned) noexcept=0;
    virtual bool Flush(Address,unsigned) noexcept=0;
};
enum class Outcome { Refused, Committed, RolledBack, RollbackIncomplete };
enum class Reason {
    None,Phase,Manifest,FilePins,MappedIdentity,Headers,Modules,Publication,
    OriginalTargets,IatRead,IatMismatch,GuardRead,GuardMismatch,PageQuery,PageProtection,
    Displacement,Protect,ProtectPreviousMismatch,Write,Readback,Flush,
    ProtectionRestore,ProtectionReadback,FinalGuardReadback
};
enum RollbackStage : unsigned {
    ReopenProtection=1,RestoreBytes=2,RollbackFlush=4,RestoreProtection=8,
    VerifyOriginalBytes=16,VerifyOriginalProtection=32
};
struct Result {
    Outcome outcome=Outcome::Refused;
    Reason reason=Reason::None;
    unsigned attemptedSites=0,attemptedPages=0;
    bool byteStateVerified=false,protectionStateVerified=false,cacheStateVerified=false;
    unsigned rollbackFailures=0,rollbackFailureStages=0;
};
// Pure encoding check is separately testable for the full signed rel32 range.
bool EncodeCall(Address site,Address target,unsigned char (&out)[5]) noexcept;
// All evidence is supplied by an independently reviewed host. It is validated
// as data here; file pins do not themselves prove mapping, phase or quiescence.
// This function performs no module discovery, COM, logging or live Win32 writes.
Result Arm(const Manifest&,const Admission&,const RouterReceipt&,MemoryBackend&) noexcept;
} // namespace bw_metadata_arming
