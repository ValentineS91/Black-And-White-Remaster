// [mesh] worker=1 (23 Nov 2026, perf plan step 2): block meshes are built on a
// worker thread instead of inside the game's draw. Building a block (Build: the
// cubic patches at [mesh] fine points, normals, splits) costs milliseconds; while
// the camera moves new blocks come into view every few frames and a zoom-out
// brought tens in one frame (a 205 ms frame in the 23 Nov baseline tour).
//
// The worker never touches the cache: it builds into an Entry of its own and
// hands it back; the game thread swaps finished entries into the cache once per
// frame ("swap"). What it builds:
//  - blocks next to the ones drawn last frame (up to [mesh] worker_ring blocks
//    away) that are not cached yet, nearest to the camera first, so that a block
//    is usually ready before it is first drawn ("prefetch");
//  - a cached block whose heights changed (a landscape edit, a version change):
//    the old mesh is drawn until the new one is swapped in (a few frames).
// A block drawn before its mesh is ready is still built at once on the game
// thread, as before, so nothing is ever left out or drawn from the game's
// triangles: the picture is the same, only where the work happens changes.
// Each finished entry carries the version and neighbourhood hash it was built
// for and is only used if they still hold. The worker reads the shared height
// arrays under a shared lock; the rare rebuilds of those arrays (FillFlags,
// EnsureField) take it exclusively. Only with [mesh] inland_only=1 (whose
// heights need no sea floor); otherwise the old path. 0 = off (old).
// (workerOn, workerRing, onWorker and fieldLock are declared at the top of TerrainMesh.inc.)
// Refused memory (29 Dec 2026): a build or a finished entry that finds no memory is dropped as if it had never been
// asked for; the game thread then pauses all work ahead of need (Relieve). See NoteRefused in TerrainMesh.inc.
namespace worker {
// Game thread only. Preserve already validated epochs outside the edited
// 16-cell block plus 32 nodes of padding (shape halo 8, blur <= 8, cubic
// sampling and normals). Never revive older entries or retag pending jobs.
static void AdvanceDistant(int bx, int bz, LONG previous, LONG current) {
    for (Entry& e : cache) {
        if (e.fillOnly && e.fillEpoch == previous &&
            (std::abs(e.bx - bx) > 48 || std::abs(e.bz - bz) > 48))
            e.fillEpoch = current;
    }
}

static void Log();
struct Job {
    const void* block; int bx, bz; LONG version; DWORD hash; float distance;
    const FillInput* input = nullptr;
    LONG epoch = 0;
};
static LONG fillHits = 0, fillQueued = 0, fillSwapped = 0;
static SRWLOCK lock = SRWLOCK_INIT;
static CONDITION_VARIABLE wake = CONDITION_VARIABLE_INIT;
static std::vector<Job> jobs;          // waiting, nearest first
static std::vector<Entry> done;        // built, for the game thread to swap in
static int busyBx = -1, busyBz = -1;   // the block being built now
static HANDLE thread = nullptr;
static volatile LONG built = 0, swapped = 0, dropped = 0, staleDraws = 0, syncBuilds = 0;
static LONG frame = -1;
static float camera[3] = {};
// Blocks drawn this frame and last frame (block grid 32 x 32: cell / 16).
static unsigned char drawnNow[32 * 32], drawnLast[32 * 32];

// Game thread owns cache and scan state. Only one job can be in flight.
// Protect its cancellation with the same lock as the handoff to done.
static bool discardBusy = false;
static LONG scanVersion = 0;
static int fillStable = 0, fillCursor = 0;
// Refused memory (game thread; refusedCount is written by both).
static LONG refusedSeen = 0, pausedUntil = 0;
static bool fillStopped = false;   // for the rest of this land
static bool Paused() { return refusedCount != refusedSeen || Frames < pausedUntil; }
static void CheckLand() {
    if (!workerFill) return;
    using namespace terrain_heights;
    static LONG count = 0;
    static DWORD first = 0;
    if (filledCount < 2 || !filledFirst || filledBlocks != filledCount - 1 ||
        flagsCount != filledCount || flagsFirst != filledFirst) return;
    if (count == filledCount && first == filledFirst) return;
    const bool changed = count != 0;
    count = filledCount;
    first = filledFirst;
    if (!changed) return;

    // A new block table must get its own preparation allowance even if the
    // old table filled all slots. Ordinary height edits keep their cache.
    std::vector<Entry> retired;
    AcquireSRWLockExclusive(&lock);
    jobs.clear();
    retired.swap(done);
    discardBusy = busyBx >= 0;
    ReleaseSRWLockExclusive(&lock);
    cache.clear();
    memset(drawnLast, 0, sizeof(drawnLast));
    fillStable = fillCursor = 0;
    fillStopped = false;
}

static DWORD WINAPI Main(void*) {
    onWorker = true;
    memory_reserve::optional = true;   // a refusal is dealt with below: the emergency reserve is for code that cannot
    for (;;) {
        AcquireSRWLockExclusive(&lock);
        while (jobs.empty()) SleepConditionVariableSRW(&wake, &lock, INFINITE, 0);
        const Job job = jobs.front();
        jobs.erase(jobs.begin());
        busyBx = job.bx; busyBz = job.bz;
        ReleaseSRWLockExclusive(&lock);
        Entry e;
        e.block = job.block; e.bx = job.bx; e.bz = job.bz;
        bool refused = false;   // memory
        AcquireSRWLockShared(&fieldLock);
        fillInput = job.input;
        try { Build(e); } catch (...) { refused = true; }
        fillInput = nullptr;
        ReleaseSRWLockShared(&fieldLock);
        if (refused) e = Entry();   // half built: give its memory back before anything else
        e.fillOnly = job.input != nullptr;
        e.fillEpoch = job.epoch;
        e.version = job.version; e.hash = job.hash; e.lastUse = 0;
        AcquireSRWLockExclusive(&lock);
        if (discardBusy) {
            discardBusy = false;
            InterlockedIncrement(&dropped);
        } else if (!refused) {
            try { AllocPoint(); done.push_back(std::move(e)); } catch (...) { refused = true; }
        }
        // The rest of the list would fare no better; what is still wanted after the pause is asked for again.
        if (refused) jobs.clear();
        busyBx = busyBz = -1;
        ReleaseSRWLockExclusive(&lock);
        if (refused) NoteRefused("worker", job.bx, job.bz);
        else InterlockedIncrement(&built);
    }
}
// Under lock: a job, a build or a finished entry for this block exists.
static bool PendingLocked(int bx, int bz) {
    if (busyBx == bx && busyBz == bz) return true;
    for (const Job& j : jobs) if (j.bx == bx && j.bz == bz) return true;
    for (const Entry& e : done) if (e.bx == bx && e.bz == bz) return true;
    return false;
}
// Under lock: a job in its place, nearest first. False: memory was refused.
static bool InsertLocked(const Job& job) {
    try {
        AllocPoint();
        auto at = jobs.begin();
        while (at != jobs.end() && at->distance <= job.distance) ++at;
        jobs.insert(at, job);
    } catch (...) { return false; }
    WakeConditionVariable(&wake);
    return true;
}
static void Queue(const void* block, int bx, int bz, LONG version, DWORD hash) {
    if (Paused()) return;
    if (!thread) {
        thread = CreateThread(nullptr, 0, &Main, nullptr, 0, nullptr);
        if (!thread) { workerOn = false; return; }
    }
    const float dx = (bx + 8) * terrain_heights::Cell - camera[0], dz = (bz + 8) * terrain_heights::Cell - camera[2];
    Job job = {block, bx, bz, version, hash, dx * dx + dz * dz};
    AcquireSRWLockExclusive(&lock);
    const bool taken = PendingLocked(bx, bz) || jobs.size() >= 96 || InsertLocked(job);
    ReleaseSRWLockExclusive(&lock);
    if (!taken) NoteRefused("queue", bx, bz);
}
static Entry* Find(const void* block, int bx, int bz) {
    for (Entry& c : cache) if (c.block == block && c.bx == bx && c.bz == bz) return &c;
    return nullptr;
}
// A cache slot for a new block: a free one, else the least recently used one not
// drawn this frame or last; nullptr if every slot is in use.
static Entry* Slot() {
    if (int(cache.size()) < cacheBlocks) {
        try { cache.emplace_back(); return &cache.back(); }   // reserved in Configure: no allocation
        catch (...) { NoteRefused("cache", -1, -1); }
    }
    Entry* oldest = nullptr;
    for (Entry& c : cache) if (c.lastUse < Frames - 1 && (!oldest || c.lastUse < oldest->lastUse)) oldest = &c;
    return oldest;
}
static const unsigned char* BlockAt(int bx, int bz) {
    if (bx < 0 || bz < 0 || bx >= Cells || bz >= Cells) return nullptr;
    unsigned char slot = 0; DWORD pointer = 0;
    if (!SafeCopy(&slot, reinterpret_cast<const void*>(uintptr_t(0x00e9c964 + (bz >> 4) + (bx >> 4) * 32)), 1) || !slot ||
        !SafeCopy(&pointer, reinterpret_cast<const void*>(uintptr_t(0x00e9c564 + 4 * slot)), 4) || !pointer) return nullptr;
    const unsigned char* block = reinterpret_cast<const unsigned char*>(uintptr_t(pointer));
    float x0 = 0, z0 = 0;
    if (!SafeCopy(&x0, block + 0x90c, 4) || !SafeCopy(&z0, block + 0x910, 4) ||
        !std::isfinite(x0) || !std::isfinite(z0) ||
        std::abs(x0 - bx * terrain_heights::Cell) > .05f || std::abs(z0 - bz * terrain_heights::Cell) > .05f) return nullptr;
    return block;
}
// [mesh] worker_fill=N: one bounded pass over the 32x32 block lookup after
// 120 stable terrain frames. Never read game pointers on the worker. Skip
// busy frames and leave existing draw, near-ring and rebuild jobs in charge.
static size_t FillBytes(const Entry& e) {
    return sizeof(Entry) + sizeof(Vertex) * e.vertices.capacity() + sizeof(WORD) * e.indices.capacity()
        + e.alpha.capacity() + sizeof(unsigned short) * (e.colourNode.capacity() + e.colourWeight.capacity())
        + sizeof(DWORD) * e.shape.capacity();
}
static size_t SpeculativeBytes() {
    size_t bytes = 0;
    for (const Entry& e : cache) if (e.fillOnly) bytes += FillBytes(e);
    return bytes;
}
static size_t FillBudget() { return (workerFillAll ? workerFillMb : 64u) * 1024u * 1024u; }  // retained speculative mesh buffers
static int fillOrder[1024];
static LARGE_INTEGER fillStart = {};
// The initial whole-land read can predate save edits. Unlike ring prefetch,
// do not refresh distant blocks or alter the shore field from a speculative job.
static bool FillCurrent(const unsigned char* block, int bx, int bz) {
    unsigned char cells[289 * 8];
    if (!SafeCopy(cells, block, sizeof(cells))) return false;
    for (int r = 0; r < 17; ++r) for (int c = 0; c < 17; ++c) {
        const unsigned char* node = cells + 8 * (r * 17 + c);
        if (node[4] != Alt(bx + r, bz + c)) return false;
        if (r < 16 && c < 16 && ((node[6] ^ Flags(bx + r, bz + c)) & 0x80)) return false;
    }
    return true;
}
static void FillIdle(LONG version, bool ringBusy) {
    if (scanVersion != version) { scanVersion = version; fillStable = fillCursor = 0; }
    using namespace terrain_heights;
    if (holes || flagsCount != filledCount || flagsFirst != filledFirst || !filledFirst ||
        filledCount < 2 || filledCount > 256 || filledBlocks != filledCount - 1 ||
        !std::isfinite(filledScale) || filledScale <= 0) return;
    if (fillStable < 120) { ++fillStable; return; }
    if (fillStopped || Paused() || ringBusy || !thread || fillCursor >= 1024 || int(cache.size()) >= workerFill) return;
    AcquireSRWLockShared(&lock);
    const bool idle = jobs.empty() && busyBx < 0 && done.empty();
    ReleaseSRWLockShared(&lock);
    if (!idle || SpeculativeBytes() >= FillBudget()) return;
    if (fillCursor == 0) {   // the pass's order: the block lookup in rows (old), or nearest to the camera first
        for (int k = 0; k < 1024; ++k) fillOrder[k] = k;
        if (workerFillAll) {
            auto d2 = [](int k) { const float dx = ((k / 32) * 16 + 8) * terrain_heights::Cell - camera[0], dz = ((k % 32) * 16 + 8) * terrain_heights::Cell - camera[2]; return dx * dx + dz * dz; };
            std::stable_sort(fillOrder, fillOrder + 1024, [&](int a, int b) { return d2(a) < d2(b); });
        }
        QueryPerformanceCounter(&fillStart);
    }
    // The game thread is the only producer. Reuse one snapshot only after
    // observing the prior job's completion under lock, never while queued.
    static std::vector<FillInput> snapshot(1);
    for (int scan = 0; scan < 16 && fillCursor < 1024; ++scan) {
        const int k = fillOrder[fillCursor++], bx = (k / 32) * 16, bz = (k % 32) * 16;
        if (fillCursor == 1024 && LogFile) {
            LARGE_INTEGER now, freq; QueryPerformanceCounter(&now); QueryPerformanceFrequency(&freq);
            AcquireSRWLockExclusive(&LogLock);
            fprintf(LogFile, "{\"event\":\"terrain-mesh-fill-done\",\"frame\":%ld,\"seconds\":%.2f,\"cache\":%zu,\"queued\":%ld,\"swapped\":%ld,\"unused_bytes\":%zu}\n",
                Frames, double(now.QuadPart - fillStart.QuadPart) / double(freq.QuadPart), cache.size(), fillQueued, fillSwapped, SpeculativeBytes());
            ReleaseSRWLockExclusive(&LogLock);
        }
        const unsigned char* block = BlockAt(bx, bz);
        if (!block || Find(block, bx, bz) || !FillCurrent(block, bx, bz)) continue;
        FillInput& in = snapshot.front();
        memcpy(in.alt, altitude, sizeof(altitude));
        memcpy(in.flags, cellFlags, sizeof(cellFlags));
        in.scale = filledScale;
        in.version = version;
        if (shapeOn) for (int z = 0; z < 33; ++z) for (int x = 0; x < 33; ++x)
            in.shapeHeights[z * 33 + x] = terrain_heights::At(bx + x - 8, bz + z - 8);
        const Job job = {block, bx, bz, version, Neighbourhood(bx, bz), 1.e30f, &in, surfEpoch};
        AcquireSRWLockExclusive(&lock);
        const bool taken = InsertLocked(job);   // the list is empty (idle, above)
        ReleaseSRWLockExclusive(&lock);
        if (taken) ++fillQueued;
        else NoteRefused("fill", bx, bz);
        break;
    }
}
// Built ahead and never drawn: the idle fill's blocks, and ring blocks the view has not come to for a while.
static bool Unused(const Entry& e) { return e.fillOnly || (e.variants.empty() && e.lastUse < Frames - RefusedRetry); }
// Memory was refused since the last frame, on either thread: no more filling on this land, no building ahead for
// RefusedRetry frames (a block with an old mesh is drawn with it), and the blocks nobody has drawn are given back.
// asked: another part of the hook found no memory (MemoryReserve.inc, also in frames that draw no terrain).
static void Relieve(bool asked) {
    const LONG now = refusedCount;
    if (now == refusedSeen && !asked) return;
    refusedSeen = now;
    pausedUntil = Frames + RefusedRetry;
    fillStopped = true;
    AcquireSRWLockExclusive(&lock);
    jobs.clear();
    ReleaseSRWLockExclusive(&lock);
    static LONG blocks = 0, logNext = 0;
    static size_t bytes = 0;
    const size_t before = cache.size();
    for (const Entry& e : cache) if (Unused(e)) bytes += FillBytes(e);
    cache.erase(std::remove_if(cache.begin(), cache.end(), Unused), cache.end());
    blocks += LONG(before - cache.size());
    if (before == cache.size() || !LogFile || Frames < logNext) return;
    logNext = Frames + 600;
    AcquireSRWLockExclusive(&LogLock);
    fprintf(LogFile, "{\"event\":\"terrain-mesh-released\",\"frame\":%ld,\"refused\":%ld,\"blocks\":%ld,\"bytes\":%zu,\"cache\":%zu}\n", Frames, now, blocks, bytes, cache.size());
    fflush(LogFile);
    ReleaseSRWLockExclusive(&LogLock);
}
// Once per frame, before the first block is drawn: swap finished entries in, queue the ring.
static void BeginFrame(const CpuCamera& cpu) {
    if (frame == Frames) return;
    frame_trace::Timer timing(frame_trace::WaitMs);
    frame = Frames;
    Log();
    memcpy(drawnLast, drawnNow, sizeof(drawnLast));
    memset(drawnNow, 0, sizeof(drawnNow));
    for (int j = 0; j < 3; ++j) camera[j] = -(cpu.t[0] * cpu.r[j * 3 + 0] + cpu.t[1] * cpu.r[j * 3 + 1] + cpu.t[2] * cpu.r[j * 3 + 2]);
    EnsureField();   // the worker never rebuilds it
    CheckLand();
    std::vector<Entry> ready;
    AcquireSRWLockExclusive(&lock);
    ready.swap(done);
    ReleaseSRWLockExclusive(&lock);
    const LONG version = Version();
    for (Entry& r : ready) {
        if (r.version != version || r.hash != Neighbourhood(r.bx, r.bz)) { InterlockedIncrement(&dropped); continue; }
        Entry* e = Find(r.block, r.bx, r.bz);
        if (r.fillOnly) {
            if (e || fillStopped || int(cache.size()) >= workerFill || r.fillEpoch != surfEpoch ||
                BlockAt(r.bx, r.bz) != r.block || SpeculativeBytes() + FillBytes(r) > FillBudget()) {
                InterlockedIncrement(&dropped); continue;
            }
            ++fillSwapped;
        }
        if (e && e->version == r.version && e->hash == r.hash) { InterlockedIncrement(&dropped); continue; }   // built on the game thread meanwhile
        if (!e) e = Slot();
        if (!e) { InterlockedIncrement(&dropped); continue; }
        const bool replacing = e->block == r.block && e->bx == r.bx && e->bz == r.bz;
        const LONG lastUse = replacing ? e->lastUse : Frames;
        *e = std::move(r);
        e->lastUse = lastUse;
        InterlockedIncrement(&swapped);
    }
    Relieve(false);
    // Prefetch: blocks up to workerRing away from those drawn last frame.
    int queued = 0;
    for (int k = Paused() ? 32 * 32 : 0; k < 32 * 32 && queued < 24; ++k) {
        if (!drawnLast[k]) continue;
        const int cbx = k / 32, cbz = k % 32;
        for (int dz = -workerRing; dz <= workerRing && queued < 24; ++dz) for (int dx = -workerRing; dx <= workerRing && queued < 24; ++dx) {
            const int nbx = cbx + dx, nbz = cbz + dz;
            if ((!dx && !dz) || nbx < 0 || nbz < 0 || nbx >= 32 || nbz >= 32 || drawnLast[nbx * 32 + nbz]) continue;
            const int bx = nbx * 16, bz = nbz * 16;
            const unsigned char* block = BlockAt(bx, bz);
            if (!block || Find(block, bx, bz)) continue;
            AcquireSRWLockShared(&lock);
            const bool isPending = PendingLocked(bx, bz);
            ReleaseSRWLockShared(&lock);
            if (isPending) continue;
            Refresh(block, bx, bz);   // its current heights, as its first draw would read them
            Queue(block, bx, bz, version, Neighbourhood(bx, bz));
            ++queued;
        }
    }
    if (workerFill) {
        try { FillIdle(version, queued != 0); }
        catch (...) { NoteRefused("fill", -1, -1); }   // its snapshot; nothing was queued
    }
}
static void Log() {
    if (!LogFile || Frames % 600 != 0) return;
    AcquireSRWLockShared(&lock);
    const size_t waiting = jobs.size();
    ReleaseSRWLockShared(&lock);
    AcquireSRWLockExclusive(&LogLock);
    if (workerFill) fprintf(LogFile, "{\"event\":\"terrain-mesh-fill\",\"frame\":%ld,\"target\":%d,\"queued\":%ld,\"swapped\":%ld,\"hits\":%ld,\"unused_bytes\":%zu}\n",
                            Frames, workerFill, fillQueued, fillSwapped, fillHits, SpeculativeBytes());
    fprintf(LogFile, "{\"event\":\"terrain-mesh-worker\",\"frame\":%ld,\"built\":%ld,\"swapped\":%ld,\"dropped\":%ld,\"stale_draws\":%ld,\"sync_builds\":%ld,\"waiting\":%zu,\"cache\":%zu}\n",
        Frames, built, swapped, dropped, staleDraws, syncBuilds, waiting, cache.size());
    ReleaseSRWLockExclusive(&LogLock);
}
static void Drawn(int bx, int bz) {
    if (bx >= 0 && bz >= 0 && bx < Cells && bz < Cells) drawnNow[(bx >> 4) * 32 + (bz >> 4)] = 1;
}
} // namespace worker
