#pragma once

#include <cmath>
#include <cstdint>

namespace bw_inland_block64_fog_v2 {

struct Parameters {
    float red, green, blue, nearDepth, farDepth;
    std::uint32_t diffuseScale;
};
struct SceneColor {
    std::uint32_t packed;
    float depthSpan;
};
static_assert(sizeof(Parameters) == 24 && sizeof(SceneColor) == 8);

struct Snapshot {
    Parameters parameters;
    SceneColor scene;
    float depthX, depthY, depthZ, depthBias;
    bool constantValid;
    bool distanceValid;
};

inline bool DistanceInputsValid(const Snapshot& s) noexcept {
    const auto& p = s.parameters;
    const auto channel = [](float v) { return v >= 0.f && v <= 255.f; };
    return p.diffuseScale <= 256u && channel(p.red) && channel(p.green) && channel(p.blue) &&
           std::isfinite(p.nearDepth) && std::isfinite(p.farDepth) && p.nearDepth < p.farDepth &&
           std::isfinite(s.scene.depthSpan) && s.scene.depthSpan > 0.f &&
           std::isfinite(s.depthX) && std::isfinite(s.depthY) && std::isfinite(s.depthZ) &&
           std::isfinite(s.depthBias);
}

inline bool Supported(const Snapshot& s, std::uint32_t mode) noexcept {
    return mode == 0u || (mode == 2u && s.constantValid) || (mode == 1u && s.distanceValid);
}

inline std::uint32_t Byte(std::uint32_t value, unsigned shift) noexcept {
    return (value >> shift) & 255u;
}

inline std::uint32_t AddSpecular(std::uint32_t specular, std::uint32_t fog) noexcept {
    if (!specular) return fog;
    const auto add = [&](unsigned shift) {
        const auto sum = Byte(specular, shift) + Byte(fog, shift);
        return (sum > 255u ? 255u : sum) << shift;
    };
    return (specular & 0xff000000u) | add(16) | add(8) | add(0);
}

inline std::uint32_t AttenuateDiffuse(std::uint32_t diffuse, std::uint32_t scale) noexcept {
    if (scale >= 256u) return diffuse;
    const auto attenuate = [&](unsigned shift) { return ((Byte(diffuse, shift) * scale) >> 8) << shift; };
    return (diffuse & 0xff000000u) | attenuate(16) | attenuate(8) | attenuate(0);
}

inline float Depth(const Snapshot& s, float x, int height, float z) noexcept {
    // 874C14: the height stays on the x87 stack until the depth has been written to float.
    const float heightScale = .67f;
#if defined(_MSC_VER) && defined(_M_IX86)
    const float depthScaleX = s.depthX, depthScaleY = s.depthY, depthScaleZ = s.depthZ;
    const float bias = s.depthBias;
    float depth;
    __asm {
        fild height
        fmul heightScale
        fmul depthScaleY
        fld z
        fmul depthScaleZ
        faddp st(1), st(0)
        fld x
        fmul depthScaleX
        faddp st(1), st(0)
        fadd bias
        fstp depth
    }
    return depth;
#else
    const double y = static_cast<double>(height) * heightScale;
    return static_cast<float>(((y * s.depthY + static_cast<double>(z) * s.depthZ) +
                               static_cast<double>(x) * s.depthX) + s.depthBias);
#endif
}

inline float Fraction(float depth, float nearDepth, float span) noexcept {
#if defined(_MSC_VER) && defined(_M_IX86)
    float result;
    __asm {
        fld depth
        fsub nearDepth
        fdiv span
        fstp result
    }
    return result;
#else
    return static_cast<float>((static_cast<double>(depth) - nearDepth) / span);
#endif
}

inline int Fade(int remaining, float fraction) noexcept {
    // 7A1400 truncates the x87 operand. The SSE2 path first stores a double.
#if defined(_MSC_VER) && defined(_M_IX86)
    double product;
    __asm {
        fild remaining
        fmul fraction
        fstp product
    }
    return static_cast<int>(product);
#else
    return static_cast<int>(static_cast<double>(remaining) * fraction);
#endif
}

inline std::uint32_t FogChannel(float channel, float fraction) noexcept {
    // 874CC6–874D06 rounds the stored float using the caller's x87 mode.
#if defined(_MSC_VER) && defined(_M_IX86)
    float product;
    std::uint32_t rounded;
    __asm {
        fld channel
        fmul fraction
        fstp product
        fld product
        fistp rounded
    }
    return rounded;
#else
    const float product = static_cast<float>(static_cast<double>(channel) * fraction);
    return static_cast<std::uint32_t>(std::nearbyint(product));
#endif
}

inline bool Apply(const Snapshot& s, std::uint32_t mode, float x, int height, float z,
                  std::uint32_t& diffuse, std::uint32_t& specular) noexcept {
    if (mode == 0u) return true;
    if (!Supported(s, mode)) return false;
    const auto& p = s.parameters;
    auto scale = p.diffuseScale;
    auto fog = s.scene.packed;
    if (mode == 1u) {
        const float depth = Depth(s, x, height, z);
        if (!std::isfinite(depth)) return false;
        const float clamped = depth < p.nearDepth ? p.nearDepth : (depth > p.farDepth ? p.farDepth : depth);
        const float fraction = Fraction(clamped, p.nearDepth, s.scene.depthSpan);
        if (!(fraction >= 0.f && fraction <= 1.f)) return false;
        scale = static_cast<std::uint32_t>(256 - Fade(static_cast<int>(256u - scale), fraction));
        fog = (FogChannel(p.red, fraction) << 16) | (FogChannel(p.green, fraction) << 8) |
              FogChannel(p.blue, fraction);
    }
    diffuse = AttenuateDiffuse(diffuse, scale);
    specular = AddSpecular(specular, fog);
    return true;
}

} // namespace bw_inland_block64_fog_v2
