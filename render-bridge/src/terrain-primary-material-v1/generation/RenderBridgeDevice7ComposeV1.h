#pragma once

#include <cstddef>

struct IDirect3DDevice7;

namespace bw_generation_device7_v1 {

inline constexpr std::size_t Device7SlotCount = 49;
using Device7Table = void*[Device7SlotCount];

// The retained metadata host stages these exact hooks before RenderBridge.
constexpr bool metadataSlot(std::size_t slot) noexcept {
  return slot == 0 || slot == 2 || slot == 8 || slot == 35 || slot == 43;
}

constexpr bool stagedMetadataTable(const Device7Table& original, const Device7Table& candidate) noexcept {
  for (std::size_t i = 0; i < Device7SlotCount; ++i) {
    if (!original[i] || !candidate[i] || (original[i] != candidate[i]) != metadataSlot(i))
      return false;
  }
  return true;
}

// The combined host serializes these one-time operations outside loader lock.
// It owns original-table validation, allocation, sealing and publication.
bool prepareRenderBridgeConfiguration();
bool composeRenderBridgeDevice7(IDirect3DDevice7* device, const Device7Table& original,
                               Device7Table& candidate);
bool armRenderBridgeDevice7(IDirect3DDevice7* device, void* const* sealedTable);
bool finishRenderBridgeDevice7(IDirect3DDevice7* device, void* const* currentTable);

} // namespace bw_generation_device7_v1
