#include "../../src/render-bridge/include/SignatureCheck.h"
#pragma comment(lib, "bcrypt.lib")

int main() {
    const unsigned char sample[] = {'a', 'b', 'c'};
    constexpr char digest[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    if (!bw_signature::Matches(sample, 3, digest)) return 1;
    if (bw_signature::Matches(sample, 2, digest)) return 2;
    if (bw_signature::Matches(nullptr, 3, digest)) return 3;
    return 0;
}
