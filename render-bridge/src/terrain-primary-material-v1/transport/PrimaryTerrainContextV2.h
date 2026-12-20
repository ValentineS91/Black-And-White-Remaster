#pragma once
// Pointer-free matched-build terrain draw metadata. Generation identity is
// absent until the producer/upload association actually supplies it.
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace bw_primary_terrain_v2 {
inline constexpr std::uint32_t Abi = 0x42570201u;
inline constexpr std::uint32_t Version = 2u;
inline constexpr std::uint32_t Role = 8u;
inline constexpr std::uint32_t DrawContext = 1u;
inline constexpr std::uint32_t GenerationLinked = 2u;
inline constexpr std::uint32_t AtlasContext = 4u;
inline constexpr std::uint32_t KnownFlags = DrawContext | GenerationLinked | AtlasContext;
inline constexpr std::uint32_t OrdinaryBasePass = 2u;
inline constexpr std::uint64_t BaseGrassMaterial = 0x42575052494d0001ull;

struct alignas(8) Context {
    std::uint32_t cbSize;
    std::uint32_t version;
    std::uint32_t nativePass;
    std::uint32_t flags;
    std::uint32_t blockIndex;
    float originX;
    float originZ;
    std::int32_t gridX;
    std::int32_t gridZ;
    std::uint32_t geometryLod;
    std::uint32_t nativePageMode;
    float atlasU;
    float atlasV;
    std::uint32_t reserved0;
    std::uint64_t landKey;
    std::uint64_t generation;
    std::uint32_t recipeId;
    std::uint32_t reserved1;
};
static_assert(std::is_standard_layout<Context>::value && std::is_trivially_copyable<Context>::value,
    "Terrain metadata must be copied as a fixed POD value");
static_assert(sizeof(Context) == 80 && alignof(Context) == 8, "Matched 32/64-bit context ABI");
static_assert(offsetof(Context, originX) == 20 && offsetof(Context, gridX) == 28
    && offsetof(Context, atlasU) == 44 && offsetof(Context, landKey) == 56
    && offsetof(Context, generation) == 64 && offsetof(Context, recipeId) == 72,
    "Explicit cross-process field offsets");

inline std::uint32_t FloatBits(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}
inline bool Finite(float value) { return (FloatBits(value) & 0x7f800000u) != 0x7f800000u; }
inline bool Zero(float value) { return (FloatBits(value) & 0x7fffffffu) == 0; }

inline bool ValidContext(const Context& c) {
    if (c.cbSize != sizeof(Context) || c.version != Version || c.reserved0 || c.reserved1
        || (c.flags & ~KnownFlags) || !(c.flags & DrawContext)
        || c.nativePass < 1u || c.nativePass > 3u
        || !Finite(c.originX) || !Finite(c.originZ)) return false;
    if (c.flags & AtlasContext) {
        if (!Finite(c.atlasU) || !Finite(c.atlasV)) return false;
    } else if (!Zero(c.atlasU) || !Zero(c.atlasV)) return false;
    if (c.flags & GenerationLinked) {
        if (!c.landKey || !c.generation || !c.recipeId) return false;
    } else if (c.landKey || c.generation || c.recipeId) return false;
    return true;
}

// Representation of atlas passes is reserved for their later reviewed producer.
// The first native/runtime implementation admits only the proved ordinary base.
inline bool AdmittedContext(const Context& c) {
    return ValidContext(c) && c.nativePass == OrdinaryBasePass;
}
} // namespace bw_primary_terrain_v2
