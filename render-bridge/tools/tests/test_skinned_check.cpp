// Compiled by test_skinned_check.py. How far a skinned vertex may land from the game's projection of it.
#include "../../src/render-bridge/asi-build-v1/SkinnedCheck.h"
#include <cstdio>
#include <random>

using skinned_check::Limit;
static float Far(const float* a, const float* b, float half) {   // the larger pixel difference of two view positions (one half size)
    const float x = std::abs(a[0] / a[2] - b[0] / b[2]) * half, y = std::abs(a[1] / a[2] - b[1] / b[2]) * half;
    return x > y ? x : y;
}

int main() {
    const float none[3] = {0.f, 0.f, 0.f};
    // Bones already in view space, and anything past about 40 units: the fixed limit, as before.
    if (Limit(.1f, none, 2.f, 1920.f) != .1f || Limit(.05f, none, .7f, 1080.f) != .05f) return 10;
    const float land[3] = {-2963.f, -1103.f, -2978.f};
    if (Limit(.1f, land, 60.f, 1920.f) != .1f) return 11;
    if (Limit(.1f, land, 0.f, 1920.f) != .1f || Limit(.1f, land, -1.f, 1920.f) != .1f) return 12;
    // Refusals logged in play in December 2026 (camera translation, depth, pixels off): all were rounding.
    const struct { float t[3], depth, off; } seen[] = {
        {{-2963.71f, -1104.88f, -2978.87f}, 3.250f, .10f}, {{-2963.17f, -1104.15f, -2978.37f}, 2.812f, .14f},
        {{-2963.01f, -1103.f, -2978.f}, 2.758f, .12f}, {{0.f, 0.f, -4454.f}, 7.84f, .121f}, {{0.f, 0.f, -3546.f}, 4.55f, .19f}};
    for (const auto& s : seen) if (!(s.off <= Limit(.1f, s.t, s.depth, 1920.f))) return 20;
    // The two orders of the same sum in floats, near the camera, on a map of the game's size: never refused by the
    // new limit, often by the old one. A bone 0.05 units out of place is still refused.
    std::mt19937 random(1);
    std::uniform_real_distribution<float> place(500.f, 4500.f), turn(-3.14159f, 3.14159f), unit(-1.f, 1.f), depth(.7f, 6.f);
    int oldRefusals = 0, wrongKept = 0, tried = 0;
    for (int i = 0; i < 200000; ++i) {
        const float yaw = turn(random), pitch = turn(random) * .4f, cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
        const float r[9] = {cy, sy * sp, sy * cp, 0.f, cp, -sp, -sy, cy * sp, cy * cp};   // row vectors
        const float eye[3] = {place(random), 100.f + 100.f * unit(random), place(random)};
        float t[3];
        for (int j = 0; j < 3; ++j) t[j] = -(eye[0] * r[j] + eye[1] * r[3 + j] + eye[2] * r[6 + j]);
        const float z = depth(random), view[3] = {unit(random) * z * .8f, unit(random) * z * .8f, z};
        float bone[3], q[3] = {unit(random), unit(random), unit(random)};
        for (int j = 0; j < 3; ++j) bone[j] = eye[j] + view[0] * r[j * 3] + view[1] * r[j * 3 + 1] + view[2] * r[j * 3 + 2] - q[j];
        float a[3], b[3], w[3];
        for (int j = 0; j < 3; ++j) w[j] = q[j] + bone[j];
        for (int j = 0; j < 3; ++j) {
            const float moved = bone[0] * r[j] + bone[1] * r[3 + j] + bone[2] * r[6 + j] + t[j];   // bone x camera, then the vertex
            a[j] = q[0] * r[j] + q[1] * r[3 + j] + q[2] * r[6 + j] + moved;
            b[j] = w[0] * r[j] + w[1] * r[3 + j] + w[2] * r[6 + j] + t[j];                         // the vertex in the world, then the camera
        }
        if (!(a[2] > .5f) || !(b[2] > .5f)) continue;
        ++tried;
        const float off = Far(a, b, 1920.f), limit = Limit(.1f, t, a[2], 1920.f);
        if (off > limit) { std::printf("rounding refused: %.3f px over %.3f at depth %.2f\n", off, limit, a[2]); return 30; }
        if (off > .1f) ++oldRefusals;
        const float wrong[3] = {b[0] + .05f, b[1] + .05f, b[2]};
        if (Far(a, wrong, 1920.f) <= limit) ++wrongKept;
    }
    if (tried < 100000 || oldRefusals < tried / 100 || wrongKept) return 40;
    std::printf("Close rounding kept (%d of %d draws were refused by the fixed limit), 0.05 units out of place refused, far draws unchanged\n",
        oldRefusals, tried);
    return 0;
}
