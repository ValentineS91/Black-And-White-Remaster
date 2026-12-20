// Included in forest_trees. The native outdoor object selector (1.42, 0x5e5cd0)
// stops at a block centre distance of 700. Do not extend its 2,999-slot list.
// Read only current map entries. Never keep a tree or a game pointer to draw
// next frame: a player can uproot it, move it, set it on fire or change lands.
namespace distant {
static constexpr unsigned Budget = 240;  // one four-vertex draw per entry, outside the game list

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

struct Candidate {
    DrawItem item;
    float priority;
    DWORD xKey, zKey;
    bool reserved;
};

// Stable, staggered canopy transition. Preserve the entire tree through the
// handoff, then taper the last short interval around its planted origin.
static float Reach(float scale, float rank, float range) {
    // Favour the taller crowns. Keep the rank independent of camera angle.
    return range * (.32f + .60f * rank + std::clamp((scale - .9f) * .08f, -.06f, .08f));
}

static void Consider(const CpuCamera& cpu, DWORD address, const DWORD cell[2], float distance,
        std::vector<Candidate>& list, int& unknown) {
    DWORD a[17];
    if (!Read(address, a, sizeof(a)) || a[0] != 0x008e92f4u || (a[2] & 0x10000u) || !a[16]) return;
    if ((a[5] >> 20) != cell[0] || (a[6] >> 20) != cell[1]) return;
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
    // A stand can cross the native threshold in one tick. Ease its priority
    // into the budget before that happens, even on the reverse trip. Do not
    // draw any tree still on the native list (bit 8), even during a late refresh.
    const float rank = Hash(int(a[5]), int(a[6]), 73);
    const float reach = Reach(scale, rank, distantRange);
    const float left = reach - (distance - 700.f);
    if (!(left > 0)) return;
    auto it = distantModels.find(body[31]);
    if (it == distantModels.end()) {
        if (distantModels.size() >= 128) return;
        it = distantModels.emplace(body[31], Identify(body[31])).first;
    }
    if (it->second < 0) { ++unknown; return; }
    const auto& level = donors[it->second].farLevel;
    // Use distance left, not the fraction left. Each metre of retreat must
    // cost every candidate equally so a crowded stand doesn't grow back.
    const bool reserved = (a[9] & 0x100u) != 0;
    const float priority = reserved && distance < 700.f ? left * ((distance - 660.f) / 40.f) : left;
    list.push_back({{&level, x, y, z, scale, m[0]/scale, m[6]/scale}, priority, a[5], a[6], reserved});
}

static void Draw(IDirect3DDevice7* device, const CpuCamera& cpu) {
    DWORD block = 0, used = 0;
    float cutoff = 0.f;
    if (!Read(0x00fa92d8u, &block, 4) || !block || !Read(0x00c37200u, &cutoff, 4) || cutoff != 700.f ||
        !Read(0x00d20198u, &used, 4) || !used || used >= 2999) return;
    static thread_local std::vector<Candidate> candidates;
    static thread_local std::vector<DrawItem> items;
    candidates.clear(); items.clear();
    int unknown = 0;
    // Use the same sorted block chain, native distance, tile indices and
    // cell lists as the game. Limit traversal even on a partially loaded map.
    unsigned visited = 0;
    DWORD seenCells[32] = {};
    for (unsigned k = 0; block && k < 400 && visited < 4096; ++k) {
        DWORD index[2], next;
        float distance;
        if (block > 0xfffff000u || !Read(block + 0x9bc, &distance, 4) || !std::isfinite(distance) ||
            distance >= 700.f + distantRange || !Read(block + 0x9b8, &next, 4) || next == block ||
            !Read(block + 0x914, index, 8)) break;
        block = next;
        // Allow for the game's intermittent refresh on the way back in.
        if (distance <= 660.f || index[0] >= 32 || index[1] >= 32) continue;
        const DWORD bit = 1u << index[1];
        if (seenCells[index[0]] & bit) break;
        seenCells[index[0]] |= bit;
        DWORD table, cell[3];
        if (!Read(0x00d189d8u + 4 * (32 * index[0] + index[1]), &table, 4) ||
            !Read(table, cell, sizeof(cell)) || !cell[0] || cell[0] > 2048) continue;
        DWORD actors[2048];
        if (!Read(cell[2], actors, cell[0] * 4)) continue;
        for (DWORD i = 0; i < cell[0] && visited < 4096; ++i, ++visited)
            Consider(cpu, actors[i], index, distance, candidates, unknown);
    }
    // When many forests are visible, fade the least persistent candidates
    // first. Stable world keys break ties independently of traversal order.
    float edge = 0.f;
    if (candidates.size() > Budget) {
        std::nth_element(candidates.begin(), candidates.begin() + Budget, candidates.end(),
            [](const Candidate& a, const Candidate& b) {
                if (a.priority != b.priority) return a.priority > b.priority;
                return a.xKey != b.xKey ? a.xKey < b.xKey : a.zKey < b.zKey;
            });
        edge = candidates[Budget].priority;
    }
    for (size_t i = 0; i < candidates.size() && i < Budget; ++i) {
        const Candidate& t = candidates[i];
        if (t.reserved) continue;
        const float u = std::clamp((t.priority - edge) / (distantRange * .13f), 0.f, 1.f);
        DrawItem item = t.item;
        item.scale *= u*u*(3.f - 2.f*u);
        if (item.scale > .035f) items.push_back(item);
    }
    const bool ok = items.empty() || EmitTrees(device, cpu, {}, items);
    if (LogFile && (DumpNow || distantTrace || Frames % 600 == 0)) {
        AcquireSRWLockExclusive(&LogLock);
        fprintf(LogFile, "{\"event\":\"distant-trees\",\"frame\":%ld,\"camera\":%ld,\"used\":%lu,\"visited\":%u,\"unknown\":%d,\"eligible\":%zu,\"drawn\":%zu,\"ok\":%d",
            Frames, bw_capture::CameraFrameNow(), used, visited, unknown, candidates.size(), items.size(), int(ok));
        if (DumpNow || distantTrace) {
            fputs(",\"trees\":[", LogFile);
            for (size_t i = 0; i < items.size(); ++i) {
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
