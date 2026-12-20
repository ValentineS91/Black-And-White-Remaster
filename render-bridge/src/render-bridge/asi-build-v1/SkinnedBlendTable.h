#pragma once
// The creature blend table header read from game memory at primitive +0x28: {count, address}.
// Only a sound pair is used; anything else counts as no table, so callers never size a buffer
// from an unchecked count (a table entry is 8 bytes and vertex indices are 16-bit, so 65535 is
// the most a real table holds). Kept apart so tools/tests/test_skinned_blend_table.cpp can run it.
namespace skinned_blend {
constexpr unsigned long kMaxEntries = 65535;
inline bool SoundTable(unsigned long& count, unsigned long& address) {
    if (count && count <= kMaxEntries && address && address != 0xfffffffful) return true;
    count = address = 0;
    return false;
}
} // namespace skinned_blend
