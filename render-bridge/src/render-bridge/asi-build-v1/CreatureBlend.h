#pragma once
#include <cstddef>
#include <cstring>
#include <emmintrin.h>

namespace creature_blend {
// Same round-to-nearest rule as the scalar eight-step blend. Each channel
// stays in [0, 2044] before the shift. Neither buffer needs to be aligned.
inline void MixEight(unsigned char* dst, const unsigned char* src, std::size_t count, int level) {
    if (level == 8) {
        std::memcpy(dst, src, count);
        return;
    }
    const __m128i zero = _mm_setzero_si128();
    const __m128i w = _mm_set1_epi16(static_cast<short>(level));
    const __m128i round = _mm_set1_epi16(4);
    const auto blend = [&](const __m128i a, const __m128i b) {
        const __m128i delta = _mm_mullo_epi16(_mm_sub_epi16(b, a), w);
        return _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_slli_epi16(a, 3), delta), round), 3);
    };
    std::size_t i = 0;
    for (; count-i >= 16; i += 16) {
        const __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst+i));
        const __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src+i));
        const __m128i lo = blend(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero));
        const __m128i hi = blend(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst+i), _mm_packus_epi16(lo, hi));
    }
    for (; i < count; ++i)
        dst[i] = static_cast<unsigned char>((dst[i]*(8-level) + src[i]*level + 4)/8);
}
} // namespace creature_blend
