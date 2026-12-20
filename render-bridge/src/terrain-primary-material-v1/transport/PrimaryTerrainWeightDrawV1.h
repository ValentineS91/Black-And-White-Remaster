#pragma once

#if __has_include("remixapi/PrimaryTerrainContextV2.h")
#include "remixapi/PrimaryTerrainContextV2.h"
#else
#include "PrimaryTerrainContextV2.h"
#endif

namespace bw_primary_terrain_weights_v1 {

// Use the new private indexed-UP command only after both peers negotiate
// this ABI. An acknowledged registration uploads the image once. This
// packet carries the terrain handle and a server-issued registration ID.
inline constexpr std::uint32_t Abi = 0x42570301u;
inline constexpr std::uint32_t Role = bw_primary_terrain_v2::Role;

struct alignas(8) DrawPacket {
  // Exact existing tagged draw prefix order.
  std::uint32_t abiVersion;
  std::uint32_t cbSize;
  std::uint32_t role;
  std::uint32_t textureHandle;
  bw_primary_terrain_v2::Context context;
  std::uint32_t weightRegistration;
  std::uint32_t reserved;
};

static_assert(std::is_standard_layout<DrawPacket>::value && std::is_trivially_copyable<DrawPacket>::value);
static_assert(sizeof(DrawPacket) == 104 && alignof(DrawPacket) == 8);
static_assert(offsetof(DrawPacket, abiVersion) == 0 && offsetof(DrawPacket, cbSize) == 4 &&
              offsetof(DrawPacket, role) == 8 && offsetof(DrawPacket, textureHandle) == 12 &&
              offsetof(DrawPacket, context) == 16 && offsetof(DrawPacket, weightRegistration) == 96 &&
              offsetof(DrawPacket, reserved) == 100);

inline bool validContext(const bw_primary_terrain_v2::Context& c) noexcept {
  return (c.flags & bw_primary_terrain_v2::GenerationLinked) &&
    !(c.flags & bw_primary_terrain_v2::AtlasContext) && bw_primary_terrain_v2::AdmittedContext(c);
}

inline bool sameGeneration(const bw_primary_terrain_v2::Context& a,
                           const bw_primary_terrain_v2::Context& b) noexcept {
  return validContext(a) && validContext(b) && a.blockIndex == b.blockIndex &&
    a.landKey == b.landKey && a.generation == b.generation && a.recipeId == b.recipeId &&
    a.gridX == b.gridX && a.gridZ == b.gridZ && a.originX == b.originX && a.originZ == b.originZ &&
    a.nativePageMode == b.nativePageMode;
}

inline bool valid(const DrawPacket& packet) noexcept {
  return packet.abiVersion == Abi && packet.cbSize == sizeof(DrawPacket) && packet.role == Role &&
    !packet.reserved && packet.textureHandle && packet.weightRegistration && validContext(packet.context);
}

// Conversion does not qualify the resources. The sender holds native terrain
// and the receiver resolves the registered sidecar and the exact
// actual stage-0 resource, ownership, uploaded generation and weight texture
// descriptor; then admits the mixed shading scope. Refusal forwards the
// ordinary native draw once. Legacy and V2 keep their original wire shapes.
inline bool make(std::uint32_t texture, std::uint32_t weights,
                 const bw_primary_terrain_v2::Context& context, DrawPacket& output) noexcept {
  const DrawPacket packet = {Abi, sizeof(DrawPacket), Role, texture, context, weights, 0};
  if (!valid(packet))
    return false;
  output = packet;
  return true;
}

template<typename Writer>
inline void write(Writer& writer, const DrawPacket& packet) {
  std::uint32_t words[sizeof(DrawPacket) / sizeof(std::uint32_t)];
  std::memcpy(words, &packet, sizeof(packet));
  for (const auto word : words)
    writer.send_many(word);
}

// Call only after the ordinary four-DWORD prefix identified the negotiated
// ABI and the command reader has verified room for the exact remaining 22
// DWORDs. Malformed prefix size is a framing error, not a V1/V2 fallback.
template<typename Reader>
inline DrawPacket readPayload(std::uint32_t abi, std::uint32_t size, std::uint32_t role,
                              std::uint32_t texture, Reader read) {
  DrawPacket packet = {abi, size, role, texture, {}, 0, 0};
  std::uint32_t words[sizeof(packet.context) / sizeof(std::uint32_t)];
  for (auto& word : words)
    word = read();
  std::memcpy(&packet.context, words, sizeof(packet.context));
  packet.weightRegistration = read();
  packet.reserved = read();
  return packet;
}

} // namespace bw_primary_terrain_weights_v1
