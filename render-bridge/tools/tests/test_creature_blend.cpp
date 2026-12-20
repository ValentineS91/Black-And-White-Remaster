// Compile with the same x86 MSVC settings as the bridge.
#include "../../src/render-bridge/asi-build-v1/CreatureBlend.h"
#include <cstdio>
#include <vector>

int main() {
    constexpr size_t pairs = 256*256;
    std::vector<unsigned char> src(pairs+32), dst(pairs+32);
    for (size_t i = 0; i < pairs+16; ++i) src[i+3] = static_cast<unsigned char>(i);
    for (int level = 0; level <= 8; ++level) {
        for (size_t tail = 0; tail < 16; ++tail) {
            const size_t n = pairs + tail;
            for (size_t i = 0; i < n; ++i) dst[i+1] = static_cast<unsigned char>(i/256);
            dst[0] = dst[n+1] = 77;
            creature_blend::MixEight(dst.data()+1, src.data()+3, n, level);
            if (dst[0] != 77 || dst[n+1] != 77) return 1;
            for (size_t i = 0; i < n; ++i) {
                const int a = static_cast<unsigned char>(i/256), b = static_cast<unsigned char>(i);
                if (dst[i+1] != (a*(8-level)+b*level+4)/8) return 2;
            }
        }
    }
    std::puts("All byte pairs, levels 0 through 8 and 16 tail lengths matched");
    return 0;
}
