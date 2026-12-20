#pragma once
// Private read-only primitive; no DllMain, module discovery or patch installer.
#include <Windows.h>
#include <cstdint>

namespace bw_startup_pin {
struct Sha256 {
    std::uint32_t state[8];
    std::uint32_t bytesLow, bytesHigh, used;
    unsigned char block[64];
    void Reset() noexcept;
    bool Update(const void*, DWORD) noexcept;
    void Finish(unsigned char digest[32]) noexcept;
private:
    void Transform() noexcept;
};

enum class PinStatus : DWORD {
    Match, InvalidArgument, OpenFailed, MetadataFailed, SizeMismatch,
    ReadFailed, UnexpectedEof, MetadataChanged, DigestMismatch
};
struct PinResult {
    PinStatus status;
    DWORD win32Error, bytesRead;
    unsigned char digest[32];
};
// Reads only, at most16MiB. Sharing denies writers/deletion while this handle is
// open. This proves file bytes at verification time, not mapped-image identity,
// loader phase, module/IAT provenance, or safe permission to modify instructions.
PinResult VerifyFile(const wchar_t* path, DWORD expectedBytes,
                     const unsigned char expectedDigest[32]) noexcept;
}
