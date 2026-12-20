// Compiled by test_skinned_blend_table.py. The blend table pair the bridge reads from game memory.
#include "../../src/render-bridge/asi-build-v1/SkinnedBlendTable.h"
#include <cstdio>

static int Check(unsigned long count, unsigned long address, bool sound, int code) {
    unsigned long c = count, a = address;
    if (skinned_blend::SoundTable(c, a) != sound) return code;
    if (sound ? (c != count || a != address) : (c != 0 || a != 0)) return code + 1;
    return 0;
}

int main() {
    const unsigned long at = 0x01234560ul;
    int r = 0;
    if ((r = Check(288, at, true, 10)) || (r = Check(1, at, true, 12)) || (r = Check(65535, at, true, 14)) ||
        (r = Check(0, at, false, 20)) || (r = Check(65536, at, false, 22)) || (r = Check(0x20000001ul, at, false, 24)) ||
        (r = Check(0xfffffffful, at, false, 26)) || (r = Check(288, 0, false, 28)) || (r = Check(288, 0xfffffffful, false, 30)))
        return r;
    std::puts("Sound blend tables kept; zero, oversized and bad-address tables read as no table");
    return 0;
}
