#pragma once
#include "../terrain-metadata-host-experiment/MetadataArmingTransaction.h"
#include <cerrno>
#include <intrin.h>
#include <immintrin.h>
#include "CloneArena.h"

namespace bw_live_metadata {
using namespace bw_terrain_boundary;
using namespace bw_terrain_routing;
using namespace bw_metadata_arming;
constexpr DWORD GameBase=0x400000, GameImageBytes=0xBC6000;
class alignas(16) FpGuard {
    unsigned char bytes_[512];
public:
    __declspec(noinline) FpGuard() noexcept { _fxsave(bytes_); __asm { fninit } _mm_setcsr(0x1F80); }
    __declspec(noinline) ~FpGuard() noexcept { _fxrstor(bytes_); }
};
class ErrorGuard {
    DWORD last_; int errno_;
public:
    ErrorGuard() noexcept : last_(GetLastError()),errno_(errno) {}
    ~ErrorGuard() noexcept { errno=errno_; SetLastError(last_); }
};
bool ReadMetadata(std::uintptr_t,void*,unsigned) noexcept;
void Event(const char* format,...) noexcept;
void OpenHost(HANDLE log,DWORD wrapperBase,DWORD wrapperBytes,DWORD entryThread) noexcept;
Router& NativeRouter() noexcept;
bool HostReady() noexcept;
bool IsExecutable(std::uintptr_t,DWORD,DWORD) noexcept;
extern "C" __declspec(noinline) int __fastcall MetadataProducerEntry(std::uint16_t*,std::int32_t,std::uint32_t);
extern "C" __declspec(noinline) HRESULT STDMETHODCALLTYPE MetadataSurfaceLock(IDirectDrawSurface7*,RECT*,DDSURFACEDESC2*,DWORD,HANDLE);
extern "C" __declspec(noinline) HRESULT STDMETHODCALLTYPE MetadataSurfaceUnlock(IDirectDrawSurface7*,RECT*);
extern "C" __declspec(noinline) HRESULT STDMETHODCALLTYPE MetadataSurfaceBlt(IDirectDrawSurface7*,RECT*,IDirectDrawSurface7*,RECT*,DWORD,DDBLTFX*);
#ifdef BW_METADATA_TEST
extern "C" int __fastcall TestProducer(std::uint16_t*,std::int32_t,std::uint32_t);
extern "C" std::uint32_t __fastcall TestStep(void*);
extern "C" std::uint32_t __cdecl TestInitializer();
bool TestReadMetadata(std::uintptr_t,void*,unsigned) noexcept;
bool BootstrapForTest() noexcept;
CloneStats CloneStatsForTest() noexcept;
void CloneFailureForTest(CloneFailure) noexcept;
unsigned SurfaceAttemptsForTest() noexcept;
bool CaptureSurfaceForSiteForTest(IDirectDrawSurface7*,std::uintptr_t,std::uintptr_t);
unsigned StagingAttemptsForTest(unsigned) noexcept;
HRESULT UnlockAtForTest(IDirectDrawSurface7*,RECT*,const void*);
HRESULT BltAtForTest(IDirectDrawSurface7*,RECT*,IDirectDrawSurface7*,RECT*,DWORD,DDBLTFX*,const void*);
#endif
}
