#pragma once
#include <windows.h>
#include <bcrypt.h>

// This source distribution compares fixed executable signatures by SHA-256.
// The executable instruction sequences used for comparison are omitted.
namespace bw_signature {
inline bool Matches(const unsigned char* input, ULONG count, const char (&expected)[65]) {
    unsigned char digest[32] = {};
    if (!input || !count || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
            const_cast<unsigned char*>(input), count, digest, sizeof(digest)) < 0)
        return false;
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < sizeof(digest); ++i) {
        if (expected[i * 2] != digits[digest[i] >> 4] ||
            expected[i * 2 + 1] != digits[digest[i] & 15])
            return false;
    }
    return expected[64] == 0;
}
} // namespace bw_signature
