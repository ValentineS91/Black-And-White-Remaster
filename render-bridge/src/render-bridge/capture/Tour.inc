// Scripted tour (23 Nov 2026): [capture] tour=<file> drives the camera, the Hand,
// the clock, temple entries and shots from a key list, one key per line:
//
//   <frame> pose x,y,z,fx,fy,fz        camera jumps to this pose (held until the next key)
//   <frame> move x,y,z,fx,fy,fz        camera moves linearly from the previous camera key's
//                                      pose (live, if it was a follow) and arrives here
//   <frame> hold                       camera stays where the previous camera key had it (ends a follow
//                                      or move at its current pose; 5 Dec 2026)
//   <frame> follow <what> dx,dy,dz,fh  camera at the target + (dx,dy,dz) looking at target + (0,fh,0);
//                                      what = creature (the player's), or a class name read from the
//                                      game's RTTI (Pig, Cow, Villager, ...: the nearest such living
//                                      thing to the camera focus when the key starts)
//   <frame> hand x,y | hand off        hold the cursor (the Hand) at this window point
//   <frame> handmove x,y               cursor moves linearly from the previous hand key, arriving here
//   <frame> press [left|right]         hold the Hand's button down from this frame (default left: pick up,
//                                      grab the land; 9 Dec 2026) ...
//   <frame> release [left|right|all]   ... and let it go (default all). Grab = press, release a few frames
//                                      later over the thing; throw = press while holding it, handmove
//                                      fast, release during the move
//   <frame> sync on|off                the game's own camera follows the held pose (Hand picking)
//   <frame> hour H | hour off          hold the game clock at H (0..24)
//   <frame> shot                       write the game window to shots_dir\shot-<frame>.bmp
//   <frame> citadel N                  enter temple room N (-1 leaves), as [capture] citadel
//   <frame> segment <name>             a label (tools\Tour.ps1 reads it; logged here)
//   <frame> colour game|neutral        game: whole-submitted objects keep the game's own TL colour (no
//                                      [objects] neutral_colour or light marks; for a 2001 raster frame,
//                                      24 Nov 2026; since 26 Nov also the original skinned models instead of
//                                      bridge-drawn replacements, and no ground_rewritten smoothing);
//                                      neutral: as configured (the default)
//   <frame> openchest [N]              open the landed reward chest nearest the camera as the player's tap does
//                                      (19 Dec 2026): the game's own open path, GPlayer 0x5DA650 -> Reward vtable
//                                      +0x744 (0x6E5D00), on the game thread. Skipped and logged when no chest is
//                                      listed or it has not landed ([+0x84] != 1, [+0x7C] != 0); with N it is tried
//                                      again each frame for up to N frames until the chest has landed
//   <frame> exit                       end the process
//
// The target is found by the bridge (BWFollowTarget in SkinnedReplace.inc); positions move
// at the simulation's 10 turns per second, so the target is smoothed.
namespace tour {
enum Kind { Pose, Move, Follow, Hold, Hand, HandMove, HandOff, SyncOn, SyncOff, Hour, HourOff, Shot, Citadel, Segment, Exit, Press, Release, ColourGame, ColourNeutral, OpenChest };
struct Key { LONG frame; int kind; float v[7]; char text[32]; };
constexpr int MaxKeys = 1024;   // 256 before 24 Nov 2026
Key keys[MaxKeys];
int count;
bool active;
bool hasPress;
// The buttons held down at this frame by press/release keys (bit 1 left, 2 right).
int ButtonsAt(LONG frame) {
    int b = 0;
    for (int k = 0; k < count && keys[k].frame <= frame; ++k) {
        if (keys[k].kind == Press) b |= int(keys[k].v[0]);
        else if (keys[k].kind == Release) b &= ~int(keys[k].v[0]);
    }
    return b;
}

bool SafeRead(DWORD address, void* out, size_t bytes) {
    SIZE_T done = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(uintptr_t(address)), out, bytes, &done) && done == bytes;
}
DWORD ReadDword(DWORD address) { DWORD v = 0; SafeRead(address, &v, 4); return v; }

// The follow target comes from the bridge (SkinnedReplace.inc, BWFollowTarget: the game's thing list,
// position from the thing's 3D object), the same finder Capture.ps1 -Follow uses (25 Nov 2026; the
// tour had its own copy reading the thing's fixed-point position). Kinds: creature (the player's),
// villager, pig (the nearest to the camera focus when the key starts).
int FollowKindOf(const char* what) {
    if (!_stricmp(what, "creature")) return 1;
    // Four Gods test rows. Targets must still resolve to a living creature.
    for (int i=0;i<4;++i) {
        const char* names[]={"giant1","giant2","giant3","giant4"};
        if (!_stricmp(what,names[i])) return 10+i;
    }
    if (!_stricmp(what, "villager") || !_stricmp(what, "specialvillager")) return 2;
    if (!_stricmp(what, "pig")) return 3;
    if (!_stricmp(what, "cow")) return 4;     // 5 Dec 2026 (engine "figure cost")
    if (!_stricmp(what, "sheep")) return 5;
    if (!_stricmp(what, "horse")) return 6;   // 5 Dec 2026 (engine "lod pop")
    if (!_stricmp(what, "child")) return 7;   //   a villager drawn with a P_BOY / P_GIRL replacement
    if (!_stricmp(what, "tortoise")) return 8;   // 5 Dec 2026 (assets "wild animals")
    if (!_stricmp(what, "wolf")) return 9;
    return 0;
}
// Follow state: the target chosen when a follow key starts, its smoothed position.
int followKey = -1;
float followAt[3];
bool followValid;
float lastPose[6];
bool hasLastPose;

bool FollowPose(int k, LONG frame, float* pose) {
    const Key& key = keys[k];
    const int kind = FollowKindOf(key.text);
    float p[3];
    const float* around = hasLastPose ? lastPose + 3 : key.v;
    const float camera[3] = {around[0], around[1], around[2]};
    const bool found = kind && BWFollowTarget(kind, camera, p);
    if (followKey != k) {
        followKey = k;
        followValid = found;
        if (found) { memcpy(followAt, p, sizeof(p)); Log("tour: follow %s = target at %.1f,%.1f,%.1f", key.text, p[0], p[1], p[2]); }
        else Log("tour: follow %s: not found%s", key.text, kind ? "" : " (creature, villager, pig)");
    }
    if (!followValid) return false;
    if (found) {
        // The simulation moves things 10 times a second: ease toward the latest position.
        for (int i = 0; i < 3; ++i) followAt[i] += (p[i] - followAt[i]) * 0.12f;
        if (frame % 60 == 0) Log("tour: %s at %.1f,%.1f,%.1f", key.text, p[0], p[1], p[2]);
    }
    for (int i = 0; i < 3; ++i) pose[i] = followAt[i] + key.v[i];
    pose[3] = followAt[0]; pose[4] = followAt[1] + key.v[3]; pose[5] = followAt[2];
    return true;
}
// openchest (19 Dec 2026). Reward (Black\Reward.cpp, vtable 0x941894): +0x84 state (1 landed, 2 opened), +0x7C opened
// flag. The tap reaches the game as packet action 0x20 (0x63C420) -> GPlayer::OpenReward 0x5DA650 (__thiscall, ECX =
// player, the reward; RET 4): checks vtable +0x190 (alive) and +0x740 (0x6E5CC0: same owner, state != 2), then calls
// +0x744 (0x6E5D00: state 1 and flag 0 -> state 2, flag 1, 0x6E5710 swaps in Data\Misc\coffre.l3d / coffre.anm).
// The local player is 0x555850 (__fastcall, ECX = GGame). Only a tour that has the key calls any of this.
int CallGame(DWORD function, DWORD self, DWORD argument) {
    __try { return reinterpret_cast<int(__fastcall*)(DWORD, DWORD, DWORD)>(uintptr_t(function))(self, 0, argument); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
DWORD LocalPlayer(DWORD game) {
    __try { return reinterpret_cast<DWORD(__fastcall*)(DWORD)>(uintptr_t(0x555850))(game); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// One try of key k at this frame; true when it is finished (opened, refused for good, or out of tries).
bool TryOpenChest(int k, LONG frame) {
    Key& key = keys[k];
    const bool last = frame >= key.frame + LONG(key.v[0]);
    const bool first = frame == key.frame;
    static const float none[3] = {};
    const float* at = hasLastPose ? lastPose : none;   // the camera position
    float p[3] = {};
    int listed = 0;
    DWORD reward = BWNearestReward(at, p, &listed, 1, first || last);   // a landed, closed chest first
    if (!reward) reward = BWNearestReward(at, p, &listed, 0, 0);       // else the nearest, to say why not
    if (!reward) { if (first || last) Log("tour: openchest at frame %ld: no reward chest listed (%d rewards)%s", frame, listed, last ? ", skipped" : ", trying again"); return last; }
    const DWORD vtable = ReadDword(reward), state = ReadDword(reward + 0x84), opened = ReadDword(reward + 0x7C);
    if (vtable != 0x00941894u) { Log("tour: openchest: thing %08lx has vtable %08lx, not a Reward; skipped", reward, vtable); return true; }
    if (state != 1 || opened != 0) {
        if (first || last) Log("tour: openchest at frame %ld: chest %08lx at %.1f,%.1f,%.1f not landed or already open (state %lu, flag %lu)%s", frame, reward, p[0], p[1], p[2], state, opened, last ? ", skipped" : ", trying again");
        return last || state == 2;
    }
    const DWORD game = ReadDword(GGamePointer);
    const DWORD player = game ? LocalPlayer(game) : 0;
    if (!player) { Log("tour: openchest: no local player; skipped"); return true; }
    const int result = CallGame(0x5DA650, player, reward);
    Log("tour: openchest at frame %ld: chest %08lx at %.1f,%.1f,%.1f, player %08lx: open path returned %d, state %lu -> %lu, flag %lu",
        frame, reward, p[0], p[1], p[2], player, result, state, ReadDword(reward + 0x84), ReadDword(reward + 0x7C));
    if (result == 0 && ReadDword(reward + 0x84) == 1) {
        // The owner check (+0x740) refused: the chest is not the local player's (a script reward). Its open (+0x744) directly.
        const DWORD id = ReadDword(player + 0x39C), open = ReadDword(vtable + 0x744);
        const int direct = open == 0x006E5D00u ? CallGame(open, reward, id) : -2;
        Log("tour: openchest: owner check refused; Reward +0x744 called directly: returned %d, state %lu, flag %lu", direct, ReadDword(reward + 0x84), ReadDword(reward + 0x7C));
    }
    return true;
}
bool IsCamera(int kind) { return kind == Pose || kind == Move || kind == Follow || kind == Hold; }
bool KeyPose(int k, LONG frame, float* pose) {
    if (keys[k].kind == Follow) return FollowPose(k, frame, pose);
    if (keys[k].kind == Hold) {   // the pose of the frame before, taken once
        if (keys[k].v[6] == 0.f) { if (!hasLastPose) return false; memcpy(keys[k].v, lastPose, 6 * sizeof(float)); keys[k].v[6] = 1.f; Log("tour: hold at %.2f,%.2f,%.2f -> %.2f,%.2f,%.2f", lastPose[0], lastPose[1], lastPose[2], lastPose[3], lastPose[4], lastPose[5]); }
        memcpy(pose, keys[k].v, 6 * sizeof(float));
        return true;
    }
    memcpy(pose, keys[k].v, 6 * sizeof(float));
    return true;
}
// The camera pose for this frame; false before the first camera key.
bool CameraPose(LONG frame, float* pose) {
    int previous = -1, next = -1;
    for (int k = 0; k < count; ++k) {
        if (!IsCamera(keys[k].kind)) continue;
        if (keys[k].frame <= frame) previous = k;
        else { next = k; break; }
    }
    if (previous < 0) return false;
    float from[6];
    if (!KeyPose(previous, frame, from)) { if (!hasLastPose) return false; memcpy(from, lastPose, sizeof(from)); }
    if (next >= 0 && keys[next].kind == Move) {
        const float t = float(frame - keys[previous].frame) / float((keys[next].frame - keys[previous].frame > 1 ? keys[next].frame - keys[previous].frame : 1L));
        for (int i = 0; i < 6; ++i) pose[i] = from[i] + (keys[next].v[i] - from[i]) * t;
    } else {
        memcpy(pose, from, sizeof(from));
    }
    memcpy(lastPose, pose, sizeof(lastPose));
    hasLastPose = true;
    return true;
}
// The cursor point (fractions of the window) for this frame; false = the real cursor.
bool HandAt(LONG frame, float* at) {
    int previous = -1, next = -1;
    for (int k = 0; k < count; ++k) {
        const int kind = keys[k].kind;
        if (kind != Hand && kind != HandMove && kind != HandOff) continue;
        if (keys[k].frame <= frame) previous = k;
        else { next = k; break; }
    }
    if (previous < 0 || keys[previous].kind == HandOff) return false;
    at[0] = keys[previous].v[0]; at[1] = keys[previous].v[1];
    if (next >= 0 && keys[next].kind == HandMove) {
        const float t = float(frame - keys[previous].frame) / float((keys[next].frame - keys[previous].frame > 1 ? keys[next].frame - keys[previous].frame : 1L));
        at[0] += (keys[next].v[0] - at[0]) * t; at[1] += (keys[next].v[1] - at[1]) * t;
    }
    return true;
}
// The last state key of a pair (on/off) at or before this frame.
int LastOf(LONG frame, int on, int off) {
    int last = -1;
    for (int k = 0; k < count && keys[k].frame <= frame; ++k) if (keys[k].kind == on || keys[k].kind == off) last = k;
    return last;
}
// Per camera frame, from the camera detour: the clock, segment labels, exit.
void Frame(LONG frame) {
    const int hour = LastOf(frame, Hour, HourOff);
    if (hour >= 0 && keys[hour].kind == Hour) {
        const float h = keys[hour].v[0], zero = 0.f;
        SIZE_T done = 0;
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00BF3380)), &h, 4, &done);
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00BF3384)), &h, 4, &done);
        WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(uintptr_t(0x00D1A268)), &zero, 4, &done);
    }
    const int colour = LastOf(frame, ColourGame, ColourNeutral);
    InterlockedExchange(&BWTourGameColour, colour >= 0 && keys[colour].kind == ColourGame ? 1 : 0);
    // The game's mouse thread (0x7DBD10) polls the cursor only while the game is the
    // active application ([0xC311A8] != 0; else it sleeps), so a tour run in the
    // background got no Hand. While a hand key holds, the position it would post
    // (message 0x8009 to the game window [0xE8C0F4], buttons 0) is posted here when
    // that thread is idle.
    float handAt[2];
    if (HandAt(frame, handAt)) {
        const DWORD gameActive = ReadDword(0x00C311A8);
        static LONG loggedFrame = -1000;
        if (frame - loggedFrame >= 300) { loggedFrame = frame; Log("tour: hand %.2f,%.2f, game %s", handAt[0], handAt[1], gameActive ? "active" : "inactive (hand posted by the hook)"); }
        if (!gameActive) {
            const HWND window = reinterpret_cast<HWND>(uintptr_t(ReadDword(0x00E8C0F4)));
            POINT p = {};
            if (window && CaptureGetCursorPos(&p))
                PostMessageA(window, 0x8009, WPARAM(ScriptedButtons(frame)), LPARAM((DWORD(p.y) << 16) | (DWORD(p.x) & 0xFFFFu)));
        }
    }
    for (int k = 0; k < count; ++k) {
        if (keys[k].frame != frame) continue;
        if (keys[k].kind == Segment) Log("tour: segment %s", keys[k].text);
        if (keys[k].kind == Exit) End("tour exit", 0);
    }
    for (int k = 0; k < count && keys[k].frame <= frame; ++k)
        if (keys[k].kind == OpenChest && keys[k].v[6] == 0.f && TryOpenChest(k, frame)) keys[k].v[6] = 1.f;
}
bool SyncOnAt(LONG frame) { const int k = LastOf(frame, SyncOn, SyncOff); return k >= 0 && keys[k].kind == SyncOn; }

bool Load(const wchar_t* path) {
    FILE* file = _wfsopen(path, L"r", _SH_DENYNO);
    if (!file) { Log("tour: cannot open %ls", path); return false; }
    char line[256];
    while (fgets(line, sizeof(line), file) && count < MaxKeys) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#' || *p == ';' || *p == '\r' || *p == '\n') continue;
        Key key = {};
        char word[16] = {}, rest[200] = {};
        long frame = 0;
        const int fields = sscanf_s(p, "%ld %15s %199[^\r\n]", &frame, word, unsigned(sizeof(word)), rest, unsigned(sizeof(rest)));
        if (fields < 2) { Log("tour: bad line: %s", p); continue; }
        key.frame = frame;
        bool ok = true;
        if (!strcmp(word, "pose") || !strcmp(word, "move")) { key.kind = word[0] == 'p' ? Pose : Move; ok = ParseFloats(rest, key.v, 6); }
        else if (!strcmp(word, "follow")) {
            key.kind = Follow;
            char what[32] = {};
            char numbers[160] = {};
            ok = sscanf_s(rest, "%31s %159[^\r\n]", what, unsigned(sizeof(what)), numbers, unsigned(sizeof(numbers))) == 2 && ParseFloats(numbers, key.v, 4);
            strcpy_s(key.text, what);
        }
        else if (!strcmp(word, "hand")) { if (!strncmp(rest, "off", 3)) key.kind = HandOff; else { key.kind = Hand; ok = ParseFloats(rest, key.v, 2); } }
        else if (!strcmp(word, "handmove")) { key.kind = HandMove; ok = ParseFloats(rest, key.v, 2); }
        else if (!strcmp(word, "sync")) key.kind = strncmp(rest, "off", 3) ? SyncOn : SyncOff;
        else if (!strcmp(word, "hour")) { if (!strncmp(rest, "off", 3)) key.kind = HourOff; else { key.kind = Hour; ok = ParseFloats(rest, key.v, 1); } }
        else if (!strcmp(word, "shot")) key.kind = Shot;
        else if (!strcmp(word, "hold")) key.kind = Hold;
        else if (!strcmp(word, "citadel")) { key.kind = Citadel; key.v[0] = float(atoi(rest)); }
        else if (!strcmp(word, "segment")) { key.kind = Segment; strncpy_s(key.text, rest, _TRUNCATE); }
        else if (!strcmp(word, "exit")) key.kind = Exit;
        else if (!strcmp(word, "openchest")) { key.kind = OpenChest; key.v[0] = float(atoi(rest)); }
        else if (!strcmp(word, "colour")) key.kind = strncmp(rest, "game", 4) ? ColourNeutral : ColourGame;
        else if (!strcmp(word, "press")) { key.kind = Press; key.v[0] = !strncmp(rest, "right", 5) ? 2.f : 1.f; }
        else if (!strcmp(word, "release")) { key.kind = Release; key.v[0] = !strncmp(rest, "left", 4) ? 1.f : !strncmp(rest, "right", 5) ? 2.f : 3.f; }
        else ok = false;
        if (!ok) { Log("tour: bad line: %s", p); continue; }
        if (count && key.frame < keys[count - 1].frame) { Log("tour: keys out of order at frame %ld", frame); continue; }
        keys[count++] = key;
    }
    fclose(file);
    active = count > 0;
    Log("tour: %d keys from %ls", count, path);
    return active;
}
} // namespace tour
