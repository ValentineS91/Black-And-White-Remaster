#pragma once
// How far a skinned vertex may land from the game's own projection of it before the bridge decides that
// the bones are not the ones the game used (SkinnedReplace.inc and ObjectsWhole.inc).
// The Hand's renderer, which also draws the creatures and the advisors, keeps its bones in world space.
// Bone x camera then subtracts two numbers the size of the camera's distance from the map corner
// (thousands of units), so the result is only good to a few steps of a float at that size, about
// 0.0005 units. That is invisible at 20 units but is half a pixel at 2, and the fixed limit of 0.1 pixel
// refused the replacement: a creature, Hand or advisor near the camera flicked to the faceted 2001 model.
// All 1,172 refusals in the captures of December 2026 were this rounding, at most 1.7 steps; none was a
// wrong bone, which lands tens of pixels away. Kept apart so tools/tests/test_skinned_check.cpp can run it.
#include <cmath>
namespace skinned_check {
constexpr float kSteps = 4.f;                       // float steps allowed, over twice the most seen
constexpr float kFloatStep = 1.f / 8388608.f;       // 2^-23
// limit: the fixed limit in pixels. cameraT: the translation of the camera the bones were multiplied by
// (all zero when the game's bones were already in view space: the fixed limit then stands). depth: the
// vertex's view depth. half: half the picture in pixels along the axis compared.
inline float Limit(float limit, const float* cameraT, float depth, float half) {
    const float size = std::sqrt(cameraT[0] * cameraT[0] + cameraT[1] * cameraT[1] + cameraT[2] * cameraT[2]);
    if (!(size > 0.f) || !(depth > 0.f) || !std::isfinite(size)) return limit;
    const float rounding = kSteps * kFloatStep * size * half / depth;
    return rounding > limit ? rounding : limit;
}
} // namespace skinned_check
