// Included after the existing landscape and terrain detail helpers.
#include "NativeTerrainPrimaryPolicy.h"

namespace native_terrain_primary_v1 {
namespace pp = bw_native_terrain_primary_v1;
namespace nl = native_landscape_trace_v1;
struct DrawContext {
    pp::BlockFields draw, canonical;
    DWORD drawBlock, canonicalBlock, outer;
    bool scratch;
};
static bool ReadStackWord(const void* slot, size_t offset, DWORD& value) {
    const uintptr_t anchor = reinterpret_cast<uintptr_t>(slot);
    const NT_TIB* tib = reinterpret_cast<const NT_TIB*>(NtCurrentTeb());
    if (!pp::StackContains(anchor, reinterpret_cast<uintptr_t>(tib->StackLimit),
            reinterpret_cast<uintptr_t>(tib->StackBase), offset)) return false;
    return nl::SafeRead(&value, reinterpret_cast<const void*>(anchor + offset), sizeof(value));
}
static bool ReadBlockFields(DWORD address, pp::BlockFields& fields) {
    if (!address || (address & 3u) || address > UINT32_MAX - pp::BlockBytes) return false;
    // Capture only this draw's metadata. Nothing here observes a generation or
    // promotes mutable material/country tables into completed-content identity.
    unsigned char bytes[0xc4];
    if (!nl::SafeRead(bytes, reinterpret_cast<const void*>(address + 0x908u), sizeof(bytes))) return false;
    memcpy(&fields.blockIndex, bytes + 0x00, 4);
    memcpy(&fields.worldX, bytes + 0x04, 4);
    memcpy(&fields.worldZ, bytes + 0x08, 4);
    memcpy(&fields.gridX, bytes + 0x0c, 4);
    memcpy(&fields.gridZ, bytes + 0x10, 4);
    memcpy(&fields.lod, bytes + 0x28, 4);
    memcpy(&fields.sourceMode, bytes + 0x2c, 4);
    memcpy(&fields.pageMode, bytes + 0x30, 4);
    memcpy(&fields.atlasU, bytes + 0xbc, 4);
    memcpy(&fields.atlasV, bytes + 0xc0, 4);
    return true;
}
static bool ReadDrawContext(const void* slot, DrawContext& context) {
    DrawContext candidate = {};
    if (!ReadStackWord(slot, pp::OuterOffset, candidate.outer)
        || candidate.outer != pp::OrdinaryOuter
        || !ReadStackWord(slot, pp::DrawBlockOffset, candidate.drawBlock)
        || !ReadStackWord(slot, pp::CanonicalBlockOffset, candidate.canonicalBlock)
        || !ReadBlockFields(candidate.drawBlock, candidate.draw)
        || !ReadBlockFields(candidate.canonicalBlock, candidate.canonical)) return false;
    DWORD count = 0, tableValue = 0;
    if (!nl::SafeRead(&count, reinterpret_cast<const void*>(pp::BlockCount), sizeof(count))
        || !pp::BlockTableIndex(candidate.draw.blockIndex, count)
        || !nl::SafeRead(&tableValue, reinterpret_cast<const void*>(pp::BlockTable
            + candidate.draw.blockIndex * sizeof(DWORD)), sizeof(tableValue))
        || !pp::CanonicalJoin(candidate.drawBlock, candidate.canonicalBlock,
            tableValue, candidate.canonical.sourceMode)
        || !pp::FieldsValid(candidate.draw, candidate.canonical)) return false;
    candidate.scratch = candidate.drawBlock == pp::ScratchBlock;
    context = candidate;
    return true;
}
} // namespace native_terrain_primary_v1
