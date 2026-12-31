// Included in forest_trees. The native outdoor object selector (1.42, 0x5e5cd0)
// stops at a block centre distance of 700. Do not extend its 2,999-slot list.
// Read only current map entries. Never keep a tree or a game pointer to draw
// next frame: a player can uproot it, move it, set it on fire or change lands.
// Big forests ([forest] distant_forests) are found on the same lists; ForestTrees.inc
// has ConsiderForest, which takes their trees from its cache of placements.
namespace distant {
static constexpr unsigned Budget = 240;  // one four-vertex draw per entry, outside the game list
// [forest] distant_forests has places of its own, so that single trees and forests never push each other out. 320 holds
// every forest that can reach the 700 line together on the five lands (at most 284 trees after thinning, from the land
// scripts) and, except on Land 3, all that a view can want over the whole range.
static constexpr float Claim = 80.f;     // a stand claims its places over this many units before the game drops it

static bool Read(DWORD address, void* out, size_t bytes) {
    return address >= 0x10000 && bytes <= 0xffffffffu - address &&
        SafeCopy(out, reinterpret_cast<const void*>(static_cast<uintptr_t>(address)), bytes);
}

// Match an actual resident model to the pack's far card including its UV.
// An actor class alone is insufficient (bushes and hedges use it too).
static int Identify(DWORD mesh) {
    DWORD header[5];
    if (!Read(mesh, header, sizeof(header)) || !header[3] || header[3] > 16) return -1;
    DWORD parts[16];
    if (!Read(header[4], parts, header[3] * 4)) return -1;
    for (DWORD j = 0; j < header[3]; ++j) {
        DWORD sub[3], address, p[8];
        if (!Read(parts[j], sub, sizeof(sub)) || !(sub[0] & 0x80000000u) || (sub[0] & 1u) || sub[1] != 1 ||
            !Read(sub[2], &address, 4) || !Read(address, p, sizeof(p)) || (p[4] & 0xffff) != 4 || p[6] != 2) continue;
        unsigned char vb[4 * 32]; WORD ib[6];
        if (!Read(p[5], vb, sizeof(vb)) || !Read(p[7], ib, sizeof(ib))) continue;
        const auto key = Sig(vb, 32, 4, ib, 2, 12);
        int found = -1;
        for (size_t i = 0; i < donors.size(); ++i) {
            const Donor& d = donors[i];
            if (!d.family || d.farLevel.prims.size() != 1 || d.farLevel.prims[0].sig != key || !d.farLevel.Ready()) continue;
            if (found >= 0) return -1;
            found = int(i);
        }
        return found;
    }
    return -1;
}

// The donor whose far card this resident model is, or -1.
static int ModelOf(DWORD mesh) {
    auto it = distantModels.find(mesh);
    if (it == distantModels.end()) {
        if (distantModels.size() >= 128) return -1;
        it = distantModels.emplace(mesh, Identify(mesh)).first;
    }
    return it->second;
}

// Planted trees and those of a forest miracle. One that was uprooted or felled is another class.
static bool PlantedTree(const DWORD a[18]) {
    return (a[0] == 0x008e92f4u || a[0] == 0x0092ca30u) && !(a[2] & 0x10000u) && a[16];
}

struct Candidate {
    DrawItem item;
    float age, reach;     // age: 0 just released by the game, 1 at this tree's own limit
    DWORD xKey, zKey;
    bool reserved;
    int forest;           // index in stands, -1 for a single tree
};

// The big forests met this frame, for the log and to take each once.
struct Stand { DWORD actor; float x, z, distance; bool reserved; int kept, drawn; LONG native; };
static std::vector<Stand> stands;
static float blockDistance[32][32];     // this frame's distance of every block in range and in view, 0 = any other
static float landDistance[32][32];      // the same for every block of the land, in view or not
static int forestUnknown = 0, forestBuilds = 0;
static void ConsiderForest(const CpuCamera& cpu, DWORD address, const DWORD a[18], float distance, std::vector<Candidate>& list);

// Stable, staggered canopy transition. Preserve the entire tree through the
// handoff, then taper the last short interval around its planted origin.
static float Reach(float scale, float rank, float range) {
    // Favour the taller crowns. Keep the rank independent of camera angle.
    return range * (.32f + .60f * rank + std::clamp((scale - .9f) * .08f, -.06f, .08f));
}

// Share of a tree left to draw as it heats up. The game keeps a fire object on
// anything warmer than its surroundings and draws its flames and scorching only
// inside 700 units, so a burning tree would look healthy again beyond them.
static float Unburnt(DWORD actor, const DWORD a[18]) {
    if (!a[17]) return 1.f;
    DWORD fire[14]; float heat, scorch, ignition;
    if (!Read(a[17], fire, sizeof(fire)) || fire[0] != 0x009996d4u || fire[7] != actor ||
        !Read(a[10] + 0xb4, &ignition, 4)) return 0.f;
    memcpy(&heat, fire + 5, 4); memcpy(&scorch, fire + 13, 4);
    if (!std::isfinite(heat) || !std::isfinite(scorch) || !std::isfinite(ignition)) return 0.f;
    // As the game: on fire from this kind's own ignition point, at least 40.
    heat /= (std::max)(ignition, 40.f);
    return std::clamp((std::min)(2.f - 2.f * heat, 1.f - scorch), 0.f, 1.f);
}

// Rank by the share of its own reach a tree has used, not by the metres it
// has left. A tree the game has only just released must come first whatever
// its reach, or part of a crowded stand (Land 3 has 171 trees in one block)
// vanishes in the frame it is released. One still on the game's list claims
// its place over the last units before that.
static float Age(float distance, float reach, float rank, bool reserved) {
    if (reserved && distance < 700.f) return 1.f / (reach + 1.f) + (700.f - distance) / (Claim * (.3f + .7f * rank));
    return ((std::max)(distance - 700.f, 0.f) + 1.f) / (reach + 1.f);
}

static void Consider(const CpuCamera& cpu, DWORD address, const DWORD cell[2], float distance,
        std::vector<Candidate>& list, std::vector<Candidate>& standTrees, int& unknown) {
    DWORD a[18];
    if (!Read(address, a, sizeof(a))) return;
    if (a[0] == 0x008c5904u) {
        if (distantForests) ConsiderForest(cpu, address, a, distance, standTrees);
        return;
    }
    if (!PlantedTree(a)) return;
    if ((a[5] >> 20) != cell[0] || (a[6] >> 20) != cell[1]) return;
    const float unburnt = Unburnt(address, a);
    if (!(unburnt > 0.f)) return;
    DWORD body[32];
    if (!Read(a[16], body, sizeof(body)) || body[0] != 0x009a2974u || !body[31]) return;
    float m[12]; memcpy(m, body + 5, sizeof(m));
    for (float v : m) if (!std::isfinite(v)) return;
    const float x = m[9], y = m[10], z = m[11], scale = m[4];
    // Match the stationary actor's 16.16 cell position to its render
    // transform. Never synthesize a detached, tilted or held tree.
    if (scale < .05f || scale > 4.f || std::abs(x - float(a[5]) / 6553.6f) > .15f ||
        std::abs(z - float(a[6]) / 6553.6f) > .15f || std::abs(y) > 1000.f ||
        x < 0.f || z < 0.f || x > 5120.f || z > 5120.f ||
        std::abs(m[1]) > .02f || std::abs(m[7]) > .02f ||
        std::abs(m[0]*m[0] + m[6]*m[6] - scale*scale) > .03f * scale*scale) return;
    float v[3];
    for (int j = 0; j < 3; ++j) v[j] = x * cpu.r[j] + (y + 6.f*scale) * cpu.r[3+j] + z * cpu.r[6+j] + cpu.t[j];
    const float radius = 10.f * scale + viewMargin;
    if (v[2] <= 0.f || std::abs(v[0]) * cpu.cotX > v[2] + radius * (cpu.cotX + 1.f) ||
        std::abs(v[1]) * cpu.cotY > v[2] + radius * (cpu.cotY + 1.f)) return;
    // A stand can cross the native threshold in one tick. Claim its places in
    // the budget one tree at a time before that happens, even on the reverse
    // trip. Do not draw any tree still on the native list (bit 8), even during
    // a late refresh.
    const float rank = Hash(int(a[5]), int(a[6]), 73);
    const float reach = Reach(scale, rank, distantRange);
    const bool reserved = (a[9] & 0x100u) != 0;
    const float age = Age(distance, reach, rank, reserved);
    if (!(age < 1.f) || (!reserved && distance <= 660.f)) return;
    const int model = ModelOf(body[31]);
    if (model < 0) { ++unknown; return; }
    const auto& level = donors[model].farLevel;
    list.push_back({{&level, x, y, z, scale * unburnt, m[0]/scale, m[6]/scale}, age, reach, a[5], a[6], reserved, -1});
}

// When more trees want a place than there are, shorten every tree's reach by the
// same factor (limit) until the budget holds. Stable world keys break ties
// independently of traversal order.
static void Spend(std::vector<Candidate>& candidates, unsigned budget, std::vector<DrawItem>& items) {
    float limit = 1.f;
    if (candidates.size() > budget) {
        std::nth_element(candidates.begin(), candidates.begin() + budget, candidates.end(),
            [](const Candidate& a, const Candidate& b) {
                if (a.age != b.age) return a.age < b.age;
                return a.xKey != b.xKey ? a.xKey < b.xKey : a.zKey < b.zKey;
            });
        limit = candidates[budget].age;
    }
    for (size_t i = 0; i < candidates.size() && i < budget; ++i) {
        const Candidate& t = candidates[i];
        if (t.reserved) continue;
        const float u = std::clamp((1.f - t.age / limit) * t.reach / (distantRange * .13f), 0.f, 1.f);
        DrawItem item = t.item;
        item.scale *= u*u*(3.f - 2.f*u);
        if (item.scale <= .035f) continue;
        items.push_back(item);
        if (t.forest >= 0) ++stands[t.forest].drawn;
    }
}

// The game keeps the distance only of blocks in view. A forest covers several: when its nearest one
// left the view, the distance would jump to the next and a third of its trees vanish in one frame.
// So measure all blocks, as 0x877210 does: from the camera to the centre, at sea level when [0xe9cd8c] is
// set (it was on every land tried) and at half the block's height when not.
static void MeasureBlocks(DWORD first) {
    memset(landDistance, 0, sizeof(landDistance));
    static thread_local DWORD blocks[514];
    DWORD count, index[2], level; float eye[3], half, unit, mid, distance;
    if (!Read(0x00e9cd70u, &count, 4) || count < 2 || count > 515 || !Read(0x00e9c568u, blocks, (count - 1) * 4) ||
        !Read(0x00ea1db8u, eye, 12) || !Read(0x008d060cu, &half, 4) || !Read(0x00c3720cu, &unit, 4) || !Read(0x008aa3b4u, &mid, 4) ||
        !Read(0x00e9cd8cu, &level, 4)) return;
    for (DWORD i = 0; i + 1 < count; ++i) {
        struct { float x, z; DWORD index[2], other[2]; LONG height; } b;    // from +0x90c
        if (!Read(blocks[i] + 0x90c, &b, sizeof(b)) || b.index[0] >= 32 || b.index[1] >= 32) continue;
        const float dx = b.x + half - eye[0], dy = (level ? 0.f : float(b.height) * unit * mid) - eye[1], dz = b.z + half - eye[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (std::isfinite(d)) landDistance[b.index[0]][b.index[1]] = d;
    }
    // It must agree with the game's own value for the nearest block, or none of it is used.
    if (!Read(first + 0x914, index, 8) || !Read(first + 0x9bc, &distance, 4) || index[0] >= 32 || index[1] >= 32 ||
        !(std::abs(landDistance[index[0]][index[1]] - distance) < 2.f)) memset(landDistance, 0, sizeof(landDistance));
}
static void Draw(IDirect3DDevice7* device, const CpuCamera& cpu) {
    DWORD block = 0, used = 0;
    float cutoff = 0.f;
    if (!Read(0x00fa92d8u, &block, 4) || !block || !Read(0x00c37200u, &cutoff, 4) || cutoff != 700.f ||
        !Read(0x00d20198u, &used, 4) || used >= 2999) return;
    // An empty list only says that nothing in view is nearer than 700, as from high above a coast. The
    // trees beyond must stay then too: without them, all vanish at once with the last near object.
    if (!used && !distantForests) return;
    static thread_local std::vector<Candidate> candidates, standTrees;
    static thread_local std::vector<DrawItem> items, forestItems;
    candidates.clear(); items.clear(); standTrees.clear(); forestItems.clear();
    stands.clear(); forestUnknown = forestBuilds = 0;
    memset(blockDistance, 0, sizeof(blockDistance));
    if (distantForests) MeasureBlocks(block);
    int unknown = 0;
    // Use the same sorted block chain, native distance, tile indices and
    // cell lists as the game. Limit traversal even on a partially loaded map.
    unsigned visited = 0;
    DWORD seenCells[32] = {};
    for (unsigned k = 0; block && k < 400 && visited < 4096; ++k) {
        DWORD index[2], next;
        float distance;
        if (block > 0xfffff000u || !Read(block + 0x9bc, &distance, 4) || !std::isfinite(distance) ||
            distance >= 700.f + distantRange + (distantForests ? 240.f : 0.f) || !Read(block + 0x9b8, &next, 4) || next == block ||
            !Read(block + 0x914, index, 8)) break;
        block = next;
        if (index[0] < 32 && index[1] < 32) blockDistance[index[0]][index[1]] = distance;
        // Nearer trees only claim places. Those the game has already taken off
        // its list are drawn from 660, for its intermittent refresh on the way back in.
        if (distance <= 700.f - Claim || index[0] >= 32 || index[1] >= 32) continue;
        const DWORD bit = 1u << index[1];
        if (seenCells[index[0]] & bit) break;
        seenCells[index[0]] |= bit;
        DWORD table, cell[3];
        if (!Read(0x00d189d8u + 4 * (32 * index[0] + index[1]), &table, 4) ||
            !Read(table, cell, sizeof(cell)) || !cell[0] || cell[0] > 2048) continue;
        DWORD actors[2048];
        if (!Read(cell[2], actors, cell[0] * 4)) continue;
        for (DWORD i = 0; i < cell[0] && visited < 4096; ++i, ++visited) {
            // Past the end of the range only a forest counts: its nearest block can be out of view.
            DWORD kind;
            if (distance >= 700.f + distantRange && (!Read(actors[i], &kind, 4) || kind != 0x008c5904u)) continue;
            Consider(cpu, actors[i], index, distance, candidates, standTrees, unknown);
        }
    }
    Spend(candidates, Budget, items);
    const size_t single = items.size();
    Spend(standTrees, forestBudget, forestItems);
    // One texture and state change per model, as inside the game's range.
    std::sort(forestItems.begin(), forestItems.end(), [](const DrawItem& a, const DrawItem& b) { return a.level < b.level; });
    items.insert(items.end(), forestItems.begin(), forestItems.end());
    const bool ok = items.empty() || EmitTrees(device, cpu, {}, items);
    if (LogFile && (DumpNow || distantTrace || Frames % 600 == 0)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"distant-trees\",\"frame\":%ld,\"camera\":%ld,\"used\":%lu,\"visited\":%u,\"unknown\":%d,\"eligible\":%zu,\"drawn\":%zu,\"ok\":%d",
            Frames, bw_capture::CameraFrameNow(), used, visited, unknown, candidates.size(), single, int(ok));
        if (distantForests) {
            size_t shown = 0;
            for (const Stand& f : stands) shown += f.drawn > 0;
            fprintf(LogFile, ",\"forests\":%zu,\"forests_drawn\":%zu,\"forest_eligible\":%zu,\"forest_trees\":%zu,\"forest_built\":%d,\"forest_unknown\":%d",
                stands.size(), shown, standTrees.size(), forestItems.size(), forestBuilds, forestUnknown);
        }
        if (distantForests && (DumpNow || distantTrace)) {
            // centre, block distance, still the game's, trees left by thinning, drawn here, drawn by the game's route
            fputs(",\"stands\":[", LogFile);
            for (size_t i = 0; i < stands.size(); ++i) {
                const Stand& f = stands[i];
                fprintf(LogFile, "%s[%.1f,%.1f,%.1f,%d,%d,%d,%ld]", i ? "," : "", f.x, f.z, f.distance, int(f.reserved), f.kept, f.drawn, f.native);
            }
            fputs("]", LogFile);
        }
        if (DumpNow || distantTrace) {
            fputs(",\"trees\":[", LogFile);
            for (size_t i = 0; i < single; ++i) {
                const DrawItem& t = items[i];
                fprintf(LogFile, "%s[%.3f,%.3f,%.3f,%.4f]", i ? "," : "", t.x, t.y, t.z, t.scale);
            }
            fputs("]", LogFile);
        }
        fputs("}\n", LogFile);
        ReleaseSRWLockExclusive(&LogLock);
    }
}
} // namespace distant

static void DrawDistantTrees(IDirect3DDevice7* device, const CpuCamera& cpu) {
    static LONG previous = -1;
    if (previous == Frames || !enabled || hideOnly || donors.empty() || !(distantRange > 0.f)) return;
    previous = Frames;
    distant::Draw(device, cpu);
}

// At the first terrain draw, the map still marks the previous selection.
// The current frame's object pass updates bit 8 before EndScene. Delaying
// only the read and draw avoids a missing frame going out and doubles on
// the way back. Don't keep any actor, mesh placement or COM reference.
static CpuCamera outdoorCamera = {};
static LONG outdoorFrame = -1;
static IDirect3DDevice7* outdoorDevice = nullptr;
static void NoteOutdoorCamera(IDirect3DDevice7* device, const CpuCamera& cpu) {
    if (outdoorFrame == Frames) return;
    outdoorCamera = cpu;
    outdoorDevice = device;
    outdoorFrame = Frames;
}
static void FinishOutdoorTrees(IDirect3DDevice7* device) {
    if (outdoorFrame != Frames || outdoorDevice != device) return;
    DrawDistantTrees(device, outdoorCamera);
}
