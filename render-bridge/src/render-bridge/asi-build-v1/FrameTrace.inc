// [perf] trace=1 (23 Nov 2026): one line per bridge frame in frame-trace.csv next to
// the game (tools\Tour.ps1 cuts it into segments by camera frame). Needs [perf]
// sections=1 for the draw count and the section times; frame_ms alone works without.
// Columns: bridge frame, capture camera frame, frame time (BeginScene to BeginScene),
// draws sent to the wrapped device, game_ms (the frame less every timed bridge
// section and submission: the game's own code and non-draw D3D calls), the
// terrain mesh's own time, objects + skinning, all submission (calls into the
// wrapped device), the present (Flip); then detail timers other code adds to:
// terrain mesh block builds, new texture-map variants, colour refreshes (ms, count).
namespace frame_trace {
static bool enabled = false;
static FILE* file = nullptr;
static LARGE_INTEGER frequency = {}, last = {};
static double lastSelf[perf_sections::Count] = {}, lastDown = 0, lastTop = 0, lastDraws = 0;
enum Detail { BuildMs, Builds, VariantMs, Variants, ColourMs, Colours, WaitMs, Waits, DetailCount };
static double detail[DetailCount] = {}, lastDetail[DetailCount] = {};   // never reset; per-frame differences are written
struct Timer {
    int slot; LARGE_INTEGER start = {};
    explicit Timer(int which) : slot(which) { if (enabled) QueryPerformanceCounter(&start); }
    ~Timer() {
        if (!enabled) return;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        detail[slot] += double(now.QuadPart - start.QuadPart) * 1000.0 / double(frequency.QuadPart);
        detail[slot + 1] += 1;
    }
};
static void Configure(const wchar_t* configuration) {
    enabled = GetPrivateProfileIntW(L"perf", L"trace", 0, configuration) != 0;
    if (!enabled) return;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) { enabled = false; return; }
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) { enabled = false; return; }
    wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - path), L"frame-trace.csv");
    file = _wfsopen(path, L"w", _SH_DENYNO);
    if (!file) { enabled = false; return; }
    fprintf(file, "frame,camera,ms,draws,game_ms,terrain_ms,objects_ms,submit_ms,flip_ms,build_ms,builds,variant_ms,variants,colour_ms,colours,wait_ms,waits,upload_ms,create_ms\n");
    QueryPerformanceFrequency(&frequency);
}
static void Tick(LONG frame, LONG camera) {
    if (!enabled) return;
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    namespace ps = perf_sections;
    if (last.QuadPart) {
        const double ms = double(now.QuadPart - last.QuadPart) * 1000.0 / double(frequency.QuadPart);
        auto d = [](int id) { return ps::totalSelf[id] - lastSelf[id]; };
        auto q = [](int k) { return detail[k] - lastDetail[k]; };
        const double timed = ps::totalTop - lastTop;
        fprintf(file, "%ld,%ld,%.3f,%.0f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.0f,%.3f,%.0f,%.3f,%.0f,%.3f,%.0f,%.3f,%.3f\n", frame - 1, camera, ms, ps::totalDraws - lastDraws,
            ms - timed + d(ps::Sleep), d(ps::Terrain), d(ps::Objects) + d(ps::Skinned), ps::totalDown - lastDown, d(ps::Flip),
            q(BuildMs), q(Builds), q(VariantMs), q(Variants), q(ColourMs), q(Colours), q(WaitMs), q(Waits), d(ps::Lock) + d(ps::Unlock) + d(ps::BltFast), d(ps::Create));
        if (frame % 30 == 0) fflush(file);
    }
    last = now;
    for (int i = 0; i < ps::Count; ++i) lastSelf[i] = ps::totalSelf[i];
    for (int k = 0; k < DetailCount; ++k) lastDetail[k] = detail[k];
    lastDown = ps::totalDown; lastTop = ps::totalTop; lastDraws = ps::totalDraws;
}
} // namespace frame_trace
