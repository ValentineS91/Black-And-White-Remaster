// Compiled by test_iris_pair.py. Stub only the data sources for the real bridge code.
#include <windows.h>
#include <d3d.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static LONG Frames = 100;
static bool leopardEyeTransition = true;
static constexpr int morphSteps = 8;
struct Texture {
    int texW = 1, texH = 1;
    std::vector<unsigned char> texels;
};
static const std::vector<Texture> sharedAlbedos = {
    {1, 1, {220, 20, 20, 255}}, {1, 1, {20, 20, 220, 255}}
};
struct Replacement {
    std::string original;
    int leopardEvil = -1, primitive = 0, sharedAlbedo = 0;
    float uv[2] = {};
    std::vector<Texture> morphs;
};
#include "../../src/render-bridge/asi-build-v1/CreatureIris.inc"

constexpr unsigned mandrill = 10, rhino = 13, leopard = 1;

static void body(unsigned style, DWORD object, float x, float evil = 0.f) {
    Replacement rep;
    rep.original = irisStyles[style - 1].model;
    rep.sharedAlbedo = style == rhino ? 1 : 0;
    if (style == leopard) rep.leopardEvil = 0;
    float root[] = {x, 0.f, 0.f};
    unsigned char vertex[40] = {};
    NoteIrisOwner(rep, object, root, vertex, 1, 0, evil);
}

static unsigned eye(float x, float radius = .04f, DWORD* lid = nullptr) {
    D3DMATRIX matrix{};
    matrix._11 = matrix._22 = matrix._33 = radius;
    return IrisNear(x, 0.f, 0.f, lid, &matrix);
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Failed line %d: %s\n", __LINE__, #expr); return 1; } } while(0)

int main() {
    // Nearest skin is the mandrill. The fresh rhino draw owns both eyes.
    CHECK(eye(0.f) == 0);
    body(mandrill, 16, 0.f);
    body(rhino, 32, .6f);
    CHECK(IrisNear(.1f, 0.f, 0.f) == mandrill);
    CHECK(eye(.1f) == rhino);
    CHECK(eye(.1f) == rhino); // glint
    DWORD lid = 0;
    CHECK(eye(.102f, .1f, &lid) == rhino);
    CHECK((lid & 255u) < ((lid >> 16) & 255u)); // sampled rhino coat
    CHECK(eye(-.1f, .0405f) == rhino);
    CHECK(eye(-.101f, .1f, &lid) == rhino);
    CHECK(eye(.16f) == mandrill); // third distinct eye must fall back
    CHECK(eye(.101f, .1f, &lid) == rhino); // first eye still paired

    // A new draw clears the pair. A differently sized eye belongs to the neighbour.
    ++Frames;
    body(mandrill, 16, 0.f);
    body(rhino, 32, .6f);
    CHECK(eye(.1f, .0586f) == rhino);
    CHECK(eye(-.1f, .0422f) == mandrill);
    CHECK(eye(-.099f, .1f, &lid) == mandrill);
    CHECK((lid & 255u) > ((lid >> 16) & 255u));
    body(mandrill, 16, 0.f);
    CHECK(eye(.1f) == mandrill);

    // A distant body cannot claim a close eye. Old samples last just one frame.
    ++Frames;
    body(rhino, 32, 2.f);
    CHECK(eye(.1f) == mandrill);
    CHECK(eye(12.f) == 0);
    ++Frames;
    CHECK(eye(.1f) == rhino);
    ++Frames;
    CHECK(eye(.1f) == 0);

    // Pair reservations expire at a frame boundary even without new submissions.
    body(mandrill, 16, 0.f);
    body(rhino, 32, .6f);
    CHECK(eye(.1f) == rhino);
    ++Frames;
    CHECK(eye(.1f) == mandrill);

    // Nearest skin is the leopard's previous pose. Apply its current transition.
    Frames += 2;
    body(leopard, 48, 0.f);
    ++Frames;
    body(leopard, 48, 2.f, .875f);
    D3DMATRIX matrix{};
    matrix._11 = matrix._22 = matrix._33 = 1.f;
    CHECK(IrisNear(0.f, 0.f, 0.f, nullptr, &matrix) == leopard);
    CHECK(std::abs(matrix._11 - .15f) < .0001f);
    CHECK(matrix._11 == matrix._22 && matrix._11 == matrix._33);
    // A moving bear remains visible through a short skin cull. No stale pose
    // after four frames, no lookalikes at a different size or distant location.
    Frames+=10;
    body(5,64,10.f);
    CHECK(eye(10.f)==5);
    for (int n=1;n<=4;++n) {
        ++Frames;
        const float x=10.f+.18f*n;
        if (n>1) CHECK(eye(x+.01f,.07f)==0);
        if (n>1) CHECK(eye(x+1.f)==0);
        CHECK(eye(x)==5);
        lid=0;
        CHECK(eye(x+.001f,.1f,&lid)==5 && lid);
    }
    ++Frames;
    CHECK(eye(10.9f)==0);
    std::puts("PASS iris pair ownership, coat, scale, distance, frame and pose fallback");
}
