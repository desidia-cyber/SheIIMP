// coop_world_partb.cpp -- [R10-PARTB] Part B long-tail co-op sync:
//   1. Boss arena entry / fog-wall partner pull & per-boss quirks (S45: HeadTree underground, etc.)
//   2. Dungeon variant sync (S73: BP_LevelInstanceSelector_C / TombZone LoadLevel)
//   3. Non-save-flag world puzzles & horde spawners (S28-S39, S47-S48: pressure plates, bells,
//      lanterns, illusory walls, drawbridges, BP_Spawner_C)
//   4. Non-hit Shell abilities & Seal state (S9, S18: Harden / Parry / Guard / Slayer / Shell abilities)
//
// Wire sections:
//   ,"bsa":[seq,"bossTail",x,y,z,quirk]
//   ,"dng":[["selectorTail","eventAssetPath"],...]
//   ,"pzl":[[seq,"actorTail",kind,val],...]
//   ,"abl":[seq,"verbOrAbility",active]
// Kill switch: PARTB_OFF.txt (Toggles::partB, default ON).

#include "ms2_ue.h"
#include "coop_state.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace coop {
namespace partb {

namespace {

using ue::UObject;
using ue::UFunction;

constexpr double kTxRepeatSecs = 3.0;

double Mono() {
    using namespace std::chrono;
    static const steady_clock::time_point t0 = steady_clock::now();
    return duration_cast<duration<double>>(steady_clock::now() - t0).count();
}

bool Live(UObject* o) { return o != nullptr && ue::IsValid(o); }

std::string EscapeStr(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '"' || c == '\\' || (unsigned char)c < 0x20) continue;
        out.push_back(c);
    }
    return out;
}

std::vector<std::string> SplitTuple(const std::string& s) {
    std::vector<std::string> tok;
    bool inQ = false; std::string cur;
    for (char c : s) {
        if (c == '"') { inQ = !inQ; continue; }
        if (!inQ && c == ',') { tok.push_back(cur); cur.clear(); continue; }
        if (!inQ && (c == '[' || c == ']' || c == ' ')) continue;
        cur.push_back(c);
    }
    if (!cur.empty()) tok.push_back(cur);
    return tok;
}

// --- 1. Boss arena entry & per-boss quirks (S45) ---
int g_bsaSeq = 0;
std::string g_bsaBossTail;
Vec3 g_bsaPos;
int g_bsaQuirk = 0; // bit0=HeadTreeUnderground
int g_lastPeerBsaSeq = 0;
int g_bossPulls = 0;
int g_bossQuirksSynced = 0;

// --- 2. Dungeon variant sync (S73) ---
struct DngEntry {
    std::string selectorTail;
    std::string eventPath;
};
std::vector<DngEntry> g_dngList;
std::unordered_set<std::string> g_dngApplied;
int g_dngSynced = 0;

// --- 3. Non-save-flag puzzles & horde spawners (S28-S39, S47-S48) ---
struct PzlEvent {
    int seq = 0;
    std::string tail;
    int kind = 0; // 1=puzzle, 2=illusory, 3=spawner
    int val = 0;
    double at = 0;
};
std::unordered_map<std::string, int> g_pzlSeen;
std::deque<PzlEvent> g_pzlQ;
int g_nextPzlSeq = 1, g_lastRxPzlSeq = 0;
int g_pzlTx = 0, g_pzlRx = 0;

// --- 4. Seal verb & non-hit Shell abilities (S9, S18) ---
int g_ablSeq = 0;
std::string g_ablName;
int g_ablActive = 0;
std::string g_sealName;
int g_lastPeerAblSeq = 0;
int g_ablSynced = 0;
bool g_hardenFrozen = false;

bool g_hardenLab = false;

// --- 5. NG+ / Send Ova safety guard (S61) ---
int g_ngpSeq = 0;
int g_lastPeerNgpSeq = 0;
bool g_ngpHooked = false;
int g_ngpVetoed = 0;

// --- 6. Night Mode sync (S74: BP_DayNight_Interaction_Thestus_C) ---
int g_nmSeq = 0;
int g_nmState = -1; // -1=unknown, 0=day, 1=night
int g_lastPeerNmSeq = 0;
int g_nmSynced = 0;

bool OnResetForNewGamePlusPre(UObject*, UFunction*, void*) {
    if (!state().toggles.partB) return false;
    if (net::FileExists("NGPLUS_GUARD_OFF.txt")) return false;
    const bool peerFresh = state().peer.present && (net::Wall() - state().peer.wallAt <= 6);
    if (peerFresh && state().puppet.phase == Phase::Sync) {
        ++g_ngpVetoed;
        ++g_ngpSeq;
        net::Log("partb: VETOED S_ResetForNewGamePlus in active co-op (vetoed=%d) -- disconnect or create NGPLUS_GUARD_OFF.txt to advance to NG+", g_ngpVetoed);
        return true; // skip/veto the unilateral NG+ reset
    }
    ++g_ngpSeq;
    net::Log("partb: S_ResetForNewGamePlus allowed (solo, seq=%d)", g_ngpSeq);
    return false;
}

// [R12-CINEPUPPET] BP_CinematicPlayer's trigger reads through a null (+0xa8) when an
// actor that is not a real player walks in: rig r12_world1 faulted on the GUEST when
// only the host stepped in, i.e. on the host's puppet (exe+0x5472dd2, swallowed).
// The puppet must never start a boss intro here -- the guest gets the cinematic from
// the cinematic sync -- so that overlap is skipped.  CINEPUPPET_OFF.txt disables it.
int g_cinePuppetSkips = 0;
int g_cineOverlapLogs = 0;
bool OnCinematicTriggerPre(UObject* self, UFunction* fn, void* parms) {
    if (!fn || !parms) return false;
    const int32_t off = ue::PropOffsetStruct(reinterpret_cast<ue::UStruct*>(fn), "OtherActor");
    if (off < 0) return false;
    UObject* other = nullptr;
    ue::ReadMem(reinterpret_cast<const uint8_t*>(parms) + off, &other, sizeof(other));
    UObject* pup = puppet::Actor();
    const bool isPuppet = other && pup && other == pup;
    const bool skip = isPuppet && !net::FileExists("CINEPUPPET_OFF.txt");
    if (skip) ++g_cinePuppetSkips;
    if (g_cineOverlapLogs < 30) {
        ++g_cineOverlapLogs;
        net::Log("partb: cinematic trigger %s overlapped by %s %s%s", net::Tail(self).c_str(),
                 Live(other) ? ue::GetClassName(other).c_str() : "<null>",
                 isPuppet ? "(the partner's puppet)" : (other == net::Pawn() ? "(our pawn)" : ""),
                 skip ? " -- skipped" : "");
    }
    return skip;
}
bool g_cineHooked = false;

// ---------------------------------------------------------------------------
// 1. Boss arena entry & quirks
// ---------------------------------------------------------------------------
void SampleBossArena() {
    UObject* pawn = net::Pawn();
    if (!Live(pawn)) return;

    std::string activeBoss;
    Vec3 bossPos;
    int quirk = 0;

    for (UObject* ai : ue::FindAllOf("BPC_BossAI_C")) {
        if (!Live(ai)) continue;
        if (!ue::GetBool(ai, "bIsAggroed")) continue;
        UObject* owner = ue::GetOuter(ai);
        if (!Live(owner)) continue;
        bool dead = false;
        if (combat::HealthNorm(owner, &dead) <= 0.001 || dead) continue;

        activeBoss = net::Tail(owner);
        bossPos = net::Loc(owner);
        // Check HeadTree underground state via AActor::IsHidden() (immune to bitfield masks)
        bool hidden = false;
        if (UFunction* fnHid = ue::FindFunction(owner, "IsHidden")) {
            ue::Params p(fnHid);
            if (ue::Call(owner, fnHid, p.data())) hidden = p.Get<bool>("ReturnValue");
        } else {
            hidden = ue::GetBool(owner, "bHidden");
        }
        if (hidden) quirk |= 1;
        break;
    }

    if (activeBoss != g_bsaBossTail || quirk != g_bsaQuirk) {
        g_bsaBossTail = activeBoss;
        g_bsaPos = bossPos;
        g_bsaQuirk = quirk;
        ++g_bsaSeq;
    }
}

int g_lastAppliedQuirk = 0;
ue::ObjRef g_quirkHiddenBoss;

void UndoBossQuirk(const char* why) {
    if ((g_lastAppliedQuirk & 1) != 0) {
        UObject* target = g_quirkHiddenBoss.Get();
        if (Live(target)) {
            if (UFunction* fn = ue::FindFunction(target, "SetActorHiddenInGame")) {
                ue::Params p(fn);
                p.Set<bool>("bNewHidden", false);
                ue::Call(target, fn, p.data());
                net::Log("partb: unhid boss %s (%s)", net::Tail(target).c_str(), why);
            }
        }
    }
    g_lastAppliedQuirk = 0;
    g_quirkHiddenBoss = nullptr;
}

void ClearHardenFreezeImpl(const char* why) {
    if (g_hardenFrozen) {
        UObject* mesh = puppet::Mesh();
        if (Live(mesh)) {
            if (UFunction* fn = ue::FindFunction(mesh, "SetPlayRate")) {
                ue::Params p(fn);
                p.Set<float>("Rate", 1.0f);
                ue::Call(mesh, fn, p.data());
                net::Log("partb: puppet Harden UNFREEZE (%s)", why);
            }
        }
        g_hardenFrozen = false;
    }
}

void ApplyPeerBossArena(int seq, const std::string& bossTail, double bx, double by, double bz, int quirk) {
    if (seq <= g_lastPeerBsaSeq) return;
    g_lastPeerBsaSeq = seq;
    if (bossTail.empty()) return;

    UObject* pawn = net::Pawn();
    if (!Live(pawn)) return;

    // If partner is inside a boss arena and we are stuck outside the fog wall (1500..12000 uu),
    // pull us cleanly to the partner's side inside the arena!
    const Vec3 bossLoc{bx, by, bz};
    const double myDist = Dist(net::Loc(pawn), bossLoc);
    const double peerDist = state().peer.present ? Dist(state().peer.pos, bossLoc) : 1e9;
    if (myDist > 1500.0 && myDist < 12000.0 && peerDist < 3000.0) {
        if (UFunction* fnTp = ue::FindFunction(pawn, "K2_TeleportTo")) {
            ue::Params p(fnTp);
            ue::FVector dst{state().peer.pos.X, state().peer.pos.Y, state().peer.pos.Z + 80.0};
            ue::FRotator rot{0.0, state().peer.rot.Yaw, 0.0};
            p.Set<ue::FVector>("DestLocation", dst);
            p.Set<ue::FRotator>("DestRotation", rot);
            if (ue::Call(pawn, fnTp, p.data())) {
                ++g_bossPulls;
                net::Log("partb: pulled local player into boss arena %s (was %.0f uu away)",
                         bossTail.c_str(), myDist);
            }
        }
    }

    // Sync HeadTree underground visibility quirk (hide when underground, unhide when surfacing)
    if ((quirk & 1) != (g_lastAppliedQuirk & 1)) {
        UObject* matchOwner = nullptr;
        UObject* clsFallback = nullptr;
        // Extract class prefix from bossTail (e.g. "BP_DwarfBoss_C" from "BP_DwarfBoss_C_2147...")
        std::string clsPrefix = bossTail;
        size_t cPos = clsPrefix.find("_C_");
        if (cPos != std::string::npos) clsPrefix.resize(cPos + 2);
        for (UObject* ai : ue::FindAllOf("BPC_BossAI_C")) {
            if (!Live(ai)) continue;
            UObject* owner = ue::GetOuter(ai);
            if (!Live(owner)) continue;
            if (net::Tail(owner) == bossTail) { matchOwner = owner; break; }
            if (!clsFallback && !clsPrefix.empty() && ue::GetClassName(owner) == clsPrefix) {
                clsFallback = owner;
            }
        }
        UObject* target = matchOwner ? matchOwner : clsFallback;
        if (Live(target)) {
            if (UFunction* fn = ue::FindFunction(target, "SetActorHiddenInGame")) {
                ue::Params p(fn);
                p.Set<bool>("bNewHidden", (quirk & 1) != 0);
                ue::Call(target, fn, p.data());
                g_lastAppliedQuirk = quirk;
                g_quirkHiddenBoss = (quirk & 1) ? ue::ObjRef(target) : ue::ObjRef();
                ++g_bossQuirksSynced;
                net::Log("partb: synced boss underground quirk=%d on %s", quirk & 1, net::Tail(target).c_str());
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 2. Dungeon variant sync (S73)
// ---------------------------------------------------------------------------
void SampleDungeonVariants() {
    if (state().local.role != "host") return;
    g_dngList.clear();
    for (UObject* sel : ue::FindAllOf("BP_LevelInstanceSelector_C")) {
        if (!Live(sel)) continue;
        if (!ue::GetBool(sel, "bIsLevelLoaded")) continue;
        UObject* ev = nullptr;
        if (!ue::Get<UObject*>(sel, "LastEventLoaded", ev) || !Live(ev)) continue;
        std::string evPath = ue::GetFullName(ev);
        size_t sp = evPath.find(' ');
        if (sp != std::string::npos) evPath.erase(0, sp + 1);
        if (evPath.size() < 8) continue;
        g_dngList.push_back(DngEntry{net::Tail(sel), evPath});
    }
}

void ApplyPeerDungeonVariant(const std::string& selTail, const std::string& evPath) {
    if (state().local.role == "host" || selTail.empty() || evPath.empty()) return;
    const std::string key = selTail + "|" + evPath;
    if (g_dngApplied.count(key)) return;

    UObject* targetSel = nullptr;
    for (UObject* sel : ue::FindAllOf("BP_LevelInstanceSelector_C")) {
        if (Live(sel) && net::Tail(sel) == selTail) { targetSel = sel; break; }
    }
    if (!Live(targetSel)) return;

    // Check if already loaded with the exact same event asset
    UObject* curEv = nullptr;
    if (ue::Get<UObject*>(targetSel, "LastEventLoaded", curEv) && Live(curEv)) {
        std::string curPath = ue::GetFullName(curEv);
        size_t sp = curPath.find(' ');
        if (sp != std::string::npos) curPath.erase(0, sp + 1);
        if (curPath == evPath) {
            g_dngApplied.insert(key);
            net::Log("partb: dungeon variant %s already matches the host (%s)", selTail.c_str(),
                     evPath.c_str());
            return;
        }
        // Mismatched layout -> unload first
        if (UFunction* fnUnl = ue::FindFunction(targetSel, "UnloadLevel")) {
            ue::Params p(fnUnl);
            ue::Call(targetSel, fnUnl, p.data());
        }
    }

    UObject* evAsset = net::Find(evPath, true);
    if (!Live(evAsset)) return;

    if (UFunction* fnLoad = ue::FindFunction(targetSel, "LoadLevel")) {
        ue::Params p(fnLoad);
        p.Set<UObject*>("SelectedEvent", evAsset);
        if (ue::Call(targetSel, fnLoad, p.data())) {
            g_dngApplied.insert(key);
            ++g_dngSynced;
            net::Log("partb: synced dungeon variant %s -> %s", selTail.c_str(), evPath.c_str());
        }
    }
}

// ---------------------------------------------------------------------------
// 3. Non-save-flag puzzles & horde spawners (S28-S39, S47-S48)
// ---------------------------------------------------------------------------
// [R11-LIFT] lifts and drawbridges -----------------------------------------
// Every class here implements BPI_LiftCall::TriggerMovingActor(TopLevelLever) and
// GetLiftStateBool(Top).  FindAllOf includes subclasses, so an object can come back
// under two names (BP_Circle_Wooden_Elevator_C is a BP_Wooden_Elevator_Platform_01_C
// in some builds): ForEachMover visits each object once.
// coop\LIFTSYNC_OFF.txt: no lift/drawbridge events at all (send or apply).
const char* const kMoverClasses[] = {
    "BP_Drawbridge_C", "BP_Wooden_Elevator_Platform_01_C", "BP_Circle_Wooden_Elevator_C",
    "BP_Grand_Elevator_02_C", "BP_Grand_Elevator_Snow_C", "BP_FC_Elevator_C",
};
struct MoverSeen {
    int restTop = -1;       // last top/bottom state seen while NOT moving
    bool moving = false;
    double echoUntil = 0.0; // a ride we started for the peer: do not send it back
    int echoDest = -1;
    int rideDest = -1;      // [R12-LIFT] where the current ride is heading (grand elevators)
};

// [R12-LIFT] A grand elevator's GetLiftStateBool already reports the NEW end while
// it rides (rig r12_world1: Snow AtOrigin 1 -> 0 at ride start, back to 1 at once
// when re-pressed mid-ride), so for these the reading is the ride's destination.
bool IsGrandElevator(UObject* mv) {
    return ue::GetClassName(mv).rfind("BP_Grand_Elevator", 0) == 0;
}
std::unordered_map<std::string, MoverSeen> g_movers;
std::unordered_map<std::string, double> g_bellEcho;   // [R11-BELL] tail -> replay echo window end
int g_liftTx = 0, g_liftRx = 0, g_liftSkip = 0;
int g_liftOff = -1;

bool LiftOff() {
    if (g_liftOff < 0) {
        g_liftOff = net::FileExists("LIFTSYNC_OFF.txt") ? 1 : 0;
        if (g_liftOff) net::Log("partb: LIFTSYNC_OFF.txt present -- lifts/drawbridges not synced");
    }
    return g_liftOff == 1;
}

template <class F>
void ForEachMover(F&& fn) {
    std::unordered_set<UObject*> seen;
    for (const char* cls : kMoverClasses) {
        for (UObject* mv : ue::FindAllOf(cls)) {
            if (!Live(mv) || !seen.insert(mv).second) continue;
            fn(mv);
        }
    }
}

// [R17-LATESTREAM] A peer puzzle/lift change whose actor is not streamed in here used
// to be dropped for good, and its value was still recorded in g_pzlSeen -- so a hidden
// wall / bridge / cage stayed shut when it streamed in later, and a pressure plate
// that streamed in "not pressed" was reported back as "released" and closed the
// peer's wall.  The latest wanted state is now kept per actor and applied once the
// actor has been streamed in for kLateSettle seconds; our own sampling of that actor
// waits until then.  Kept across our level loads (actor names survive them), dropped
// when the peer restarts.  coop\LATESTREAM_OFF.txt: the old drop-on-miss behaviour.
struct PzlPending {
    int kind = 0;
    int val = 0;
    double at = 0.0;
    double liveSince = 0.0;   // 0 = not streamed in here (yet)
};
std::unordered_map<std::string, PzlPending> g_pzlPending;
int g_pzlLate = 0;
int g_lateOff = -1;
constexpr double kLateSettle = 2.0;

bool LateOff() {
    if (g_lateOff < 0) {
        g_lateOff = net::FileExists("LATESTREAM_OFF.txt") ? 1 : 0;
        if (g_lateOff) net::Log("partb: LATESTREAM_OFF.txt present -- late-stream puzzle sync off");
    }
    return g_lateOff == 1;
}

// kinds whose value is a state worth applying late (3 spawner and 7 bell are
// one-off events: replaying them minutes later would be wrong)
bool PzlStateKind(int kind) {
    return kind == 1 || kind == 2 || kind == 4 || kind == 5 || kind == 6;
}

bool PzlPendingHere(const std::string& tail) {
    return !g_pzlPending.empty() && g_pzlPending.count(tail) != 0;
}

UObject* FindPzlTarget(int kind, const std::string& tail) {
    if (tail.empty()) return nullptr;
    if (kind == 4) {
        UObject* hit = nullptr;
        ForEachMover([&](UObject* mv) {
            if (!hit && net::Tail(mv) == tail) hit = mv;
        });
        return hit;
    }
    const char* cls = kind == 1   ? "BP_PressurePlateOpenDoor_C"
                      : kind == 2 ? "BP_HiddenWall_C"
                      : kind == 3 ? "BP_Spawner_C"
                      : kind == 5 ? "BP_Vlas_Cage_01_C"
                      : kind == 6 ? "BP_MakeBridgeByAttack_C"
                      : kind == 7 ? "BP_BellBridgeActivator_C"
                                  : nullptr;
    if (!cls) return nullptr;
    for (UObject* o : ue::FindAllOf(cls)) {
        if (Live(o) && net::Tail(o) == tail) return o;
    }
    return nullptr;
}

// -1 when the lift cannot say
int MoverTop(UObject* mv) {
    UFunction* fn = ue::FindFunction(mv, "GetLiftStateBool");
    if (!fn) return -1;
    ue::Params p(fn);
    if (!ue::Call(mv, fn, p.data())) return -1;
    return p.Get<bool>("Top") ? 1 : 0;
}

void SampleMovers(const Vec3& myLoc, double now) {
    if (LiftOff()) return;
    ForEachMover([&](UObject* mv) {
        // horizontal only: a grand elevator's actor sits at one end of a shaft that can
        // be 13 000 units tall; rig run 5 also had a pawn 7 300 from the FC lift out of range
        const Vec3 at = net::Loc(mv);
        const double dx = at.X - myLoc.X, dy = at.Y - myLoc.Y;
        if (dx * dx + dy * dy > 10000.0 * 10000.0) return;
        const std::string tail = net::Tail(mv);
        if (tail.empty() || PzlPendingHere(tail)) return;   // [R17-LATESTREAM] peer ride waits
        const bool moving = ue::GetBool(mv, "IsMoving");
        const int top = MoverTop(mv);
        auto ins = g_movers.emplace(tail, MoverSeen{});
        MoverSeen& m = ins.first->second;
        if (ins.second) {                 // first sight: learn, never send
            m.moving = moving;
            if (!moving) m.restTop = top;
            net::Log("partb: lift %s %s first seen (moving=%d top=%d)", ue::GetClassName(mv).c_str(),
                     tail.c_str(), moving ? 1 : 0, top);
            return;
        }
        if (moving && !m.moving && m.restTop < 0) {
            net::Log("partb: lift %s starts but its resting end is unknown (top=%d) -- not sent",
                     tail.c_str(), top);
        }
        if (moving && m.moving && m.rideDest >= 0 && top >= 0 && top != m.rideDest &&
            IsGrandElevator(mv)) {
            // [R12-LIFT] re-pressed mid-ride: the lift turned round
            m.rideDest = top;
            if (now < m.echoUntil && top == m.echoDest) {
                net::Log("partb: lift %s turn-round (dest=%s) is the peer's own -- not sent back",
                         tail.c_str(), top ? "top" : "bottom");
            } else {
                g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 4, top, now});
                ++g_pzlTx;
                ++g_liftTx;
                net::Log("partb: lift %s turned round mid-ride -> %s (sent)", tail.c_str(),
                         top ? "top" : "bottom");
            }
        }
        if (moving && !m.moving && m.restTop >= 0) {
            const int dest = m.restTop ? 0 : 1;
            m.rideDest = dest;
            if (now < m.echoUntil && dest == m.echoDest) {
                net::Log("partb: lift %s ride (dest=%s) is the peer's own -- not sent back",
                         tail.c_str(), dest ? "top" : "bottom");
            } else {
                g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 4, dest, now});
                ++g_pzlTx;
                ++g_liftTx;
                net::Log("partb: lift %s %s starts -> %s (sent)", ue::GetClassName(mv).c_str(),
                         tail.c_str(), dest ? "top" : "bottom");
            }
        }
        m.moving = moving;
        if (!moving) m.rideDest = -1;
        if (!moving && top >= 0) m.restTop = top;
    });
}

void ApplyPeerMover(const std::string& tail, bool wantTop) {
    if (LiftOff()) return;
    UObject* hit = nullptr;
    ForEachMover([&](UObject* mv) {
        if (!hit && net::Tail(mv) == tail) hit = mv;
    });
    if (!hit) {
        std::string counts;
        for (const char* cls : kMoverClasses) {
            counts += net::Fmt(" %s=%d%s", cls, (int)ue::FindAllOf(cls).size(),
                               ue::FindClass(cls) ? "" : "(no class)");
        }
        net::Log("partb: peer lift %s -> %s: not streamed in here;%s", tail.c_str(),
                 wantTop ? "top" : "bottom", counts.c_str());
        return;
    }
    const bool moving = ue::GetBool(hit, "IsMoving");
    const int top = MoverTop(hit);
    // [R12-LIFT] a grand elevator riding the other way: the peer turned it round
    // mid-ride, and TriggerLift() (a toggle) turns ours round too.
    const bool turnRound = moving && top >= 0 && top != (wantTop ? 1 : 0) && IsGrandElevator(hit);
    if (!turnRound && (moving || top == (wantTop ? 1 : 0))) {
        ++g_liftSkip;
        net::Log("partb: peer lift %s -> %s: already %s", tail.c_str(), wantTop ? "top" : "bottom",
                 moving ? "moving" : "there");
        return;
    }
    // [R11-LIFT] grand elevators ignore TriggerMovingActor (rig run 8: the host's
    // TriggerLift ride replayed as TriggerMovingActor(0) and the guest's lift never
    // moved).  Their own button path is TriggerLift(), a toggle -- and we only get
    // here when the lift is resting at the other end, so a toggle reaches wantTop.
    const std::string mcls = ue::GetClassName(hit);
    const bool grand = mcls.rfind("BP_Grand_Elevator", 0) == 0;
    UFunction* fn = grand ? ue::FindFunction(hit, "TriggerLift") : nullptr;
    const char* how = "TriggerLift()";
    bool ok = false;
    if (fn) {
        ue::Params p(fn);
        ok = ue::Call(hit, fn, p.data());
    } else {
        fn = ue::FindFunction(hit, "TriggerMovingActor");
        if (!fn) return;
        ue::Params p(fn);
        p.Set<bool>("TopLevelLever", wantTop);
        ok = ue::Call(hit, fn, p.data());
        how = wantTop ? "TriggerMovingActor(TopLevelLever=1)" : "TriggerMovingActor(TopLevelLever=0)";
    }
    MoverSeen& m = g_movers[tail];
    m.echoUntil = Mono() + 4.0;
    m.echoDest = wantTop ? 1 : 0;
    ++g_pzlRx;
    ++g_liftRx;
    net::Log("partb: replayed %s::%s on %s (was top=%d) ok=%d", mcls.c_str(), how, tail.c_str(), top,
             ok ? 1 : 0);
}

void ApplyPuzzleTo(UObject* o, const std::string& tail, int kind, int val);

// [R17-LATESTREAM] apply the peer states whose actors have streamed in since
void PumpPendingPuzzles(double now) {
    for (auto it = g_pzlPending.begin(); it != g_pzlPending.end();) {
        PzlPending& p = it->second;
        UObject* o = (p.kind == 4 && LiftOff()) ? nullptr : FindPzlTarget(p.kind, it->first);
        if (!o) {
            p.liveSince = 0.0;
            ++it;
            continue;
        }
        if (p.liveSince <= 0.0) {
            p.liveSince = now;
            net::Log("partb: late-stream %s streamed in -- the peer's kind=%d val=%d applies in %.0fs",
                     it->first.c_str(), p.kind, p.val, kLateSettle);
            ++it;
            continue;
        }
        if (now - p.liveSince < kLateSettle) {
            ++it;
            continue;
        }
        const std::string tail = it->first;
        const int kind = p.kind, val = p.val;
        const double waited = now - p.at;
        it = g_pzlPending.erase(it);
        g_pzlSeen[tail] = val;
        ++g_pzlLate;
        net::Log("partb: late-stream apply %s kind=%d val=%d (the peer's change is %.0fs old) [R17-LATESTREAM]",
                 tail.c_str(), kind, val, waited);
        ApplyPuzzleTo(o, tail, kind, val);
    }
}

void SamplePuzzlesAndSpawners() {
    if (!state().peer.present) return;
    UObject* pawn = net::Pawn();
    if (!Live(pawn)) return;
    const Vec3 myLoc = net::Loc(pawn);
    const double now = Mono();
    if (!g_pzlPending.empty()) PumpPendingPuzzles(now);

    // Non-proximity BP_Spawner_C horde packs near local player
    // [R12-SPAWNRANGE] a boss arena's spawner can sit well away from its intro trigger:
    // the HeadBoss spawner was ~4000 uu from the host when the intro spawned it, so the
    // 3500 uu window never saw it and the guest had no boss (r12_arena1).  15000 uu covers
    // an arena.  Kill switch SPAWNRANGE_OFF.txt restores 3500.
    static int rangeOff = -1;
    if (rangeOff < 0) rangeOff = net::FileExists("SPAWNRANGE_OFF.txt") ? 1 : 0;
    const double spawnRange = rangeOff ? 3500.0 : 15000.0;
    for (UObject* sp : ue::FindAllOf("BP_Spawner_C")) {
        if (!Live(sp)) continue;
        if (Dist(myLoc, net::Loc(sp)) > spawnRange) continue;
        const std::string tail = net::Tail(sp);
        if (tail.empty()) continue;
        // Skip proximity spawners (already handled by coop_combat + coop_farenemy)
        if (ue::GetClassName(sp).find("Proximity") != std::string::npos) continue;

        UObject* spawned = nullptr;
        int val = (ue::Get<UObject*>(sp, "SpawnedEnemy", spawned) && Live(spawned)) ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
        } else if (val == 1 && it->second == 0) {
            it->second = 1;
            g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 3, 1, now});
            ++g_pzlTx;
        }
    }

    // S33: Pressure plate doors (BP_PressurePlateOpenDoor_C.Opened -> RaiseWall / CloseWall)
    for (UObject* pp : ue::FindAllOf("BP_PressurePlateOpenDoor_C")) {
        if (!Live(pp) || Dist(myLoc, net::Loc(pp)) > 3500.0) continue;
        const std::string tail = net::Tail(pp);
        if (tail.empty() || PzlPendingHere(tail)) continue;   // [R17-LATESTREAM]
        int val = ue::GetBool(pp, "Opened") ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
            // [R11-PLATE] first seen already pressed (rig run 10: the host landed on the
            // plate as it came into range, so the press was learned, never sent).  The
            // peer ignores a press its plate already shows, so this cannot echo.
            if (val == 1) {
                net::Log("partb: plate %s pressed on first sight (sent)", tail.c_str());
                g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 1, 1, now});
                ++g_pzlTx;
            }
        } else if (val != it->second) {
            net::Log("partb: plate %s %s here (sent)", tail.c_str(), val ? "pressed" : "released");
            it->second = val;
            g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 1, val, now});
            ++g_pzlTx;
        }
    }

    // S31 & World/Dungeon Elevators: lifts and drawbridges (BPI_LiftCall::TriggerMovingActor).
    // [R11-LIFT] The event is the ride's DESTINATION, taken on the IsMoving rising edge
    // (destination = the opposite of the last resting top/bottom state).  The old code
    // sent "IsMoving" and read a property literally named "As" (the real one is e.g.
    // "As BPSO Wooden Elevator"), so the end state never registered, a second ride the
    // same way was never sent, and the peer was driven with TopLevelLever=true every time.
    SampleMovers(myLoc, now);

    // Hidden / Illusory walls (BP_HiddenWall_C & subclasses: AlreadyRevealed -> SolutionTriggered)
    for (UObject* hw : ue::FindAllOf("BP_HiddenWall_C")) {
        if (!Live(hw) || Dist(myLoc, net::Loc(hw)) > 4500.0) continue;
        const std::string tail = net::Tail(hw);
        if (tail.empty() || PzlPendingHere(tail)) continue;   // [R17-LATESTREAM]
        int val = ue::GetBool(hw, "AlreadyRevealed") ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
        } else if (val == 1 && it->second == 0) {
            it->second = 1;
            g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 2, 1, now});
            ++g_pzlTx;
        }
    }

    // Attack-dropped bridges (BP_MakeBridgeByAttack_C.SavedBridge -> SetBridgeLocBeginPlay)
    for (UObject* mb : ue::FindAllOf("BP_MakeBridgeByAttack_C")) {
        if (!Live(mb) || Dist(myLoc, net::Loc(mb)) > 4500.0) continue;
        const std::string tail = net::Tail(mb);
        if (tail.empty() || PzlPendingHere(tail)) continue;   // [R17-LATESTREAM]
        int val = ue::GetBool(mb, "SavedBridge") ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
        } else if (val == 1 && it->second == 0) {
            it->second = 1;
            g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 6, 1, now});
            ++g_pzlTx;
        }
    }

    // Bell bridge activators (BP_BellBridgeActivator_C.BellMoving -> MoveBellToOneSide)
    for (UObject* bb : ue::FindAllOf("BP_BellBridgeActivator_C")) {
        if (!Live(bb)) continue;
        {
            // [R12-BELL] horizontal 10000 like the lifts: a bell can be hit by a shot from
            // range, and rig r12_world1 had a pawn 4 870 away whose ring was never sent
            const Vec3 at = net::Loc(bb);
            const double dx = at.X - myLoc.X, dy = at.Y - myLoc.Y;
            if (dx * dx + dy * dy > 10000.0 * 10000.0) continue;
        }
        const std::string tail = net::Tail(bb);
        if (tail.empty()) continue;
        int val = ue::GetBool(bb, "BellMoving") ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
        } else if (val == 1 && it->second == 0) {
            it->second = 1;
            auto echo = g_bellEcho.find(tail);
            if (echo != g_bellEcho.end() && now < echo->second) {
                net::Log("partb: bell %s swing is the peer's own -- not sent back", tail.c_str());
            } else {
                g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 7, 1, now});
                ++g_pzlTx;
            }
        } else if (val == 0 && it->second == 1) {
            // [R11-BELL] the swing ended: re-arm, so the NEXT ring is sent too (the bell
            // swings to the other side and builds the other bridge).  The old code
            // never re-armed, so only the first ring of a session ever reached the peer.
            it->second = 0;
        }
    }

    // Vlas's cage at Lone Spire (BP_Vlas_Cage_01_C.IsOpen)
    for (UObject* vc : ue::FindAllOf("BP_Vlas_Cage_01_C")) {
        if (!Live(vc) || Dist(myLoc, net::Loc(vc)) > 4500.0) continue;
        const std::string tail = net::Tail(vc);
        if (tail.empty() || PzlPendingHere(tail)) continue;   // [R17-LATESTREAM]
        int val = ue::GetBool(vc, "IsOpen") ? 1 : 0;
        auto it = g_pzlSeen.find(tail);
        if (it == g_pzlSeen.end()) {
            g_pzlSeen[tail] = val;
        } else if (val == 1 && it->second == 0) {
            it->second = 1;
            g_pzlQ.push_back(PzlEvent{g_nextPzlSeq++, tail, 5, 1, now});
            ++g_pzlTx;
        }
    }

    // S74: Night Mode (Host authoritative via BP_DayNight_Interaction_Thestus_C.bInNightMode)
    if (state().local.role == "host") {
        for (UObject* th : ue::FindAllOf("BP_DayNight_Interaction_Thestus_C")) {
            if (!Live(th)) continue;
            int nm = ue::GetBool(th, "bInNightMode") ? 1 : 0;
            if (nm != g_nmState) {
                g_nmState = nm;
                ++g_nmSeq;
                net::Log("partb: host NightMode=%d (seq=%d)", nm, g_nmSeq);
            }
            break;
        }
    }

    // Expire old puzzle events
    while (!g_pzlQ.empty() && now - g_pzlQ.front().at > kTxRepeatSecs) g_pzlQ.pop_front();
    while (g_pzlQ.size() > 12) g_pzlQ.pop_front();
}

void ApplyPeerNightMode(int seq, int wantNight) {
    if (seq <= g_lastPeerNmSeq || state().local.role == "host") return;
    g_lastPeerNmSeq = seq;
    for (UObject* th : ue::FindAllOf("BP_DayNight_Interaction_Thestus_C")) {
        if (!Live(th)) continue;
        int cur = ue::GetBool(th, "bInNightMode") ? 1 : 0;
        if (cur == wantNight) return;
        if (UFunction* fnEn = ue::FindFunction(th, "EnableThestus")) {
            ue::Params pe(fnEn);
            ue::Call(th, fnEn, pe.data());
        }
        if (UFunction* fn = ue::FindFunction(th, "togglenightmode")) {
            ue::Params p(fn);
            if (ue::Call(th, fn, p.data())) {
                int after = ue::GetBool(th, "bInNightMode") ? 1 : 0;
                if (after != wantNight) {
                    ue::SetBool(th, "bInNightMode", wantNight != 0);
                    if (UFunction* fnUpd = ue::FindFunction(th, "UpdateNightModeState")) {
                        ue::Params pu(fnUpd);
                        ue::Call(th, fnUpd, pu.data());
                    }
                    after = ue::GetBool(th, "bInNightMode") ? 1 : 0;
                }
                ++g_nmSynced;
                net::Log("partb: synced NightMode -> %d via togglenightmode() (bInNightMode=%d)", wantNight, after);
            }
        }
        return;
    }
}

void ApplyPuzzleTo(UObject* o, const std::string& tail, int kind, int val) {
    if (!Live(o)) return;
    if (kind == 1) {
        // S33: Replay pressure plate door open/close using the real UFunctions
        const bool wantOpen = (val != 0);
        if (ue::GetBool(o, "Opened") == wantOpen) return;
        ue::SetBool(o, "Opened", wantOpen);
        const char* fnName = wantOpen ? "RaiseWall" : "CloseWall";
        if (UFunction* fn = ue::FindFunction(o, fnName)) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
        }
        ++g_pzlRx;
        net::Log("partb: replayed BP_PressurePlateOpenDoor_C::%s on %s", fnName, tail.c_str());
    } else if (kind == 2 && val == 1) {
        // Hidden / Illusory wall reveal (BP_HiddenWall_C::SolutionTriggered + DisableCollision)
        if (ue::GetBool(o, "AlreadyRevealed")) return;
        if (UFunction* fn = ue::FindFunction(o, "SolutionTriggered")) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
        }
        if (!ue::GetBool(o, "AlreadyRevealed")) {
            ue::SetBool(o, "AlreadyRevealed", true);
            if (UFunction* fnDis = ue::FindFunction(o, "DisableCollision")) {
                ue::Params pd(fnDis);
                ue::Call(o, fnDis, pd.data());
            }
        }
        ++g_pzlRx;
        net::Log("partb: replayed BP_HiddenWall_C::SolutionTriggered on %s", tail.c_str());
    } else if (kind == 4) {
        // [R11-LIFT] val = destination (1 = top, 0 = bottom)
        ApplyPeerMover(tail, val != 0);
    } else if (kind == 6 && val == 1) {
        // Attack-dropped bridge (BP_MakeBridgeByAttack_C::SetBridgeLocBeginPlay)
        if (ue::GetBool(o, "SavedBridge")) return;
        ue::SetBool(o, "SavedBridge", true);
        if (UFunction* fn = ue::FindFunction(o, "SetBridgeLocBeginPlay")) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
        }
        ++g_pzlRx;
        net::Log("partb: replayed BP_MakeBridgeByAttack_C::SetBridgeLocBeginPlay on %s", tail.c_str());
    } else if (kind == 7 && val == 1) {
        // Bell bridge activator (BP_BellBridgeActivator_C::MoveBellToOneSide)
        // already swinging here (rung on both sides at once): a second call would
        // send it back to the side it is leaving
        if (ue::GetBool(o, "BellMoving")) return;
        g_bellEcho[tail] = Mono() + 4.0;
        if (UFunction* fn = ue::FindFunction(o, "MoveBellToOneSide")) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
        }
        ++g_pzlRx;
        net::Log("partb: replayed BP_BellBridgeActivator_C::MoveBellToOneSide on %s", tail.c_str());
    } else if (kind == 5 && val == 1) {
        // Vlas's cage at Lone Spire (BP_Vlas_Cage_01_C.IsOpen)
        if (ue::GetBool(o, "IsOpen")) return;
        ue::SetBool(o, "IsOpen", true);
        if (UFunction* fn = ue::FindFunction(o, "GrishaCageDoorUnlocked__DelegateSignature")) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
        }
        ++g_pzlRx;
        net::Log("partb: synced BP_Vlas_Cage_01_C.IsOpen=true on %s", tail.c_str());
    } else if (kind == 3 && val == 1) {
        UObject* spawned = nullptr;
        if (ue::Get<UObject*>(o, "SpawnedEnemy", spawned) && Live(spawned)) return;
        if (UFunction* fn = ue::FindFunction(o, "CustomSpawnMe")) {
            ue::Params p(fn);
            ue::Call(o, fn, p.data());
            ++g_pzlRx;
            net::Log("partb: replayed BP_Spawner_C::CustomSpawnMe on %s", tail.c_str());
        }
    }
}

void ApplyPeerPuzzle(int seq, const std::string& tail, int kind, int val) {
    if (seq <= g_lastRxPzlSeq || tail.empty()) return;
    g_lastRxPzlSeq = seq;
    if (kind == 4 && LiftOff()) return;

    UObject* o = FindPzlTarget(kind, tail);
    // [R17-LATESTREAM] not streamed in here: keep the state for when it is (one-off
    // events, and the kill switch, keep the old drop with the value recorded)
    if (!o && PzlStateKind(kind) && (kind == 1 || kind == 4 || val == 1) && !LateOff()) {
        PzlPending& p = g_pzlPending[tail];
        p.kind = kind;
        p.val = val;
        p.at = Mono();
        p.liveSince = 0.0;
        net::Log("partb: peer kind=%d val=%d on %s: not streamed in here -- kept until it is "
                 "[R17-LATESTREAM]", kind, val, tail.c_str());
        return;
    }
    g_pzlPending.erase(tail);   // a newer change reached a streamed-in actor
    g_pzlSeen[tail] = val;
    if (!o) {
        if (kind == 4) ApplyPeerMover(tail, val != 0);   // logs the "not streamed in" counts
        return;
    }
    ApplyPuzzleTo(o, tail, kind, val);
}

// ---------------------------------------------------------------------------
// 4. Seal verb & non-hit Shell abilities (S9, S18)
// ---------------------------------------------------------------------------
void SampleLocalAbilities() {
    UObject* pawn = net::Pawn();
    if (!Live(pawn)) return;

    // Install NG+ safety veto hook once (S61)
    if (!g_ngpHooked) {
        if (ue::HookPreSkipName("S_ResetForNewGamePlus", &OnResetForNewGamePlusPre)) {
            g_ngpHooked = true;
            net::Log("partb: hooked S_ResetForNewGamePlus (NG+ co-op veto guard)");
        }
    }
    if (!g_cineHooked) {
        g_cineHooked = ue::HookPreSkipName(
            "BndEvt__BP_CinematicPlayer_TriggerArea_K2Node_ComponentBoundEvent_0_"
            "ComponentBeginOverlapSignature__DelegateSignature", &OnCinematicTriggerPre);
        if (g_cineHooked) net::Log("partb: hooked BP_CinematicPlayer trigger overlap (puppet guard)");
    }

    // S9: Read equipped Seal item def from PlayerController::GetActiveSealItemDef
    UObject* pc = net::PC();
    if (Live(pc)) {
        if (UFunction* fnSeal = ue::FindFunction(pc, "GetActiveSealItemDef")) {
            ue::Params p(fnSeal);
            if (ue::Call(pc, fnSeal, p.data())) {
                UObject* sealDef = p.Get<UObject*>("ReturnValue");
                if (Live(sealDef)) g_sealName = ue::GetName(sealDef);
            }
        }
    }

    // S18: Detect live Harden stone-form directly from GA_Harden_Original_C::bInStoneForm,
    // plus fallback montage heuristics for Parry / Guard / Slayer / Shell abilities.
    std::string activeAbl;
    if (g_hardenLab) activeAbl = "Seal.Harden";
    if (activeAbl.empty()) {
        for (UObject* ga : ue::FindAllOf("GA_Harden_Original_C")) {
            if (!Live(ga)) continue;
            if (ue::GetBool(ga, "bInStoneForm")) {
                activeAbl = "Seal.Harden";
                break;
            }
        }
    }
    if (activeAbl.empty()) {
        const std::string& mp = state().local.montage.path;
        if (mp.find("Harden") != std::string::npos || mp.find("Stone") != std::string::npos) {
            activeAbl = "Seal.Harden";
        } else if (mp.find("Parry") != std::string::npos) {
            activeAbl = "Seal.Parry";
        } else if (mp.find("Guard") != std::string::npos || mp.find("Block") != std::string::npos) {
            activeAbl = "Seal.Guard";
        } else if (mp.find("Slayer") != std::string::npos) {
            activeAbl = "Seal.Slayer";
        } else if (mp.find("ShellAbility") != std::string::npos) {
            activeAbl = "Shell.Ability";
        }
    }

    const int act = activeAbl.empty() ? 0 : 1;
    if (activeAbl != g_ablName || act != g_ablActive) {
        g_ablName = activeAbl;
        g_ablActive = act;
        ++g_ablSeq;
    }
}

void ApplyPeerAbility(int seq, const std::string& abl, int active) {
    if (seq <= g_lastPeerAblSeq) return;
    g_lastPeerAblSeq = seq;
    UObject* pup = puppet::Actor();
    if (!Live(pup)) return;

    // Harden: freeze puppet animation play rate while stone-hardened, ALWAYS restore on release
    const bool wantFreeze = (abl == "Seal.Harden" && active != 0);
    if (wantFreeze != g_hardenFrozen) {
        UObject* mesh = puppet::Mesh();
        if (Live(mesh)) {
            if (UFunction* fn = ue::FindFunction(mesh, "SetPlayRate")) {
                ue::Params p(fn);
                p.Set<float>("Rate", wantFreeze ? 0.0f : 1.0f);
                ue::Call(mesh, fn, p.data());
                g_hardenFrozen = wantFreeze;
                ++g_ablSynced;
                net::Log("partb: puppet Harden %s (SetPlayRate=%.1f)", wantFreeze ? "FREEZE" : "UNFREEZE", wantFreeze ? 0.0f : 1.0f);
            }
        }
    } else if (active) {
        ++g_ablSynced;
    }
}

// ---------------------------------------------------------------------------
// 5. [R16] Mether's Breath, Unfound Path, Shop Stock, Enemy Abilities & Posture
// ---------------------------------------------------------------------------
int  g_mbUnlocked = 0;
int  g_mbGranted = 0;
int  g_mbSynced = 0;

int  g_ufpOpen = 0;
int  g_ufpApplied = 0;
int  g_ufpSynced = 0;

// Shop stock sync (hook BP_ShopHandlerBase_C::UpdateSaveData)
struct ShopEvent {
    int seq = 0;
    std::string shopTail;
    std::string itemPath;
    int qty = 0;
    double at = 0.0;
};
std::deque<ShopEvent> g_shopQ;
int  g_shopSeq = 0;
int  g_lastRxShopSeq = 0;
int  g_shopTx = 0;
int  g_shopRx = 0;
bool g_shopHooked = false;
bool g_inShopApply = false;

// Enemy-affecting abilities & posture break sync
// kind: 1=TimeStop, 2=StoneStun, 3=Stasis(val=td*100), 4=PostureBreak(RiposteReady)
// event kind (eabev): 11=Fragile, 12=Perforation, 13=Poison, 14=Weak, 15=BreakDmg,
//                     16=Confused, 17=Havoc, 18=Execution, 19=Knockback, 20=Deathmark
struct EabState {
    std::string tail;
    int kind = 0;
    int val = 0;
};
struct EabEvent {
    int seq = 0;
    std::string tail;
    int kind = 0;
    int val = 0;
    double at = 0.0;
};
std::vector<EabState> g_eabStates;
// "tail|kind" -> what we applied and to WHICH actor.  The actor is remembered so
// the clear (and the undo on disconnect) restores the exact enemy we froze, even
// when FindEnemyByTail's nearest-of-class fallback would now pick another one.
struct PeerEabApplied {
    int val = 0;
    ue::ObjRef obj;
};
std::unordered_map<std::string, PeerEabApplied> g_peerEabApplied;
double g_lastPeerLineAt = 0.0;   // Mono() of the last OnPeerLine (disconnect watchdog)
double g_labMuteUntil = 0.0;     // lab: `partbtest peer_mute N` drops peer lines here (disconnect drill)
std::deque<EabEvent> g_eabEvQ;
int  g_eabEvSeq = 0;
int  g_lastRxEabEvSeq = 0;
int  g_eabStateSynced = 0;
int  g_eabEvTx = 0;
int  g_eabEvRx = 0;
int  g_postureSynced = 0;
bool g_eabHooked = false;
bool g_inEabApply = false;
// Lab-override active state (for deterministic rig testing via partbtest eab)
std::vector<EabState> g_eabLabOverride;

UObject* FindItemManager() {
    UObject* pawn = net::Pawn();
    if (Live(pawn)) {
        UObject* im = nullptr;
        if (ue::Get<UObject*>(pawn, "ItemManagerComponent", im) && Live(im)) return im;
    }
    UObject* pc = net::PC();
    if (Live(pc)) {
        UObject* im = nullptr;
        if (ue::Get<UObject*>(pc, "ItemManagerComponent", im) && Live(im)) return im;
    }
    for (UObject* im : ue::FindAllOf("SpartaItemManagerComponent")) {
        if (!Live(im)) continue;
        UObject* ow = ue::GetOuter(im);
        if (ow == pawn || ow == pc) return im;
    }
    return nullptr;
}

UObject* FindEnemyByTail(const std::string& tail) {
    if (tail.empty()) return nullptr;
    // 1. Direct tail match
    for (const NpcEntry& e : state().combat.npcLast) {
        if (Live(e.actor) && net::Tail(e.actor) == tail) return e.actor;
    }
    for (UObject* a : ue::FindAllOf("BP_AICharacter_C")) {
        if (Live(a) && net::Tail(a) == tail) return a;
    }
    // 2. Spawn alias match (runtime-spawned enemies have different _21474xxxxx suffixes on A vs B)
    const std::string alias = state().combat.spawnAlias.Get(tail, "");
    if (!alias.empty()) {
        for (const NpcEntry& e : state().combat.npcLast) {
            if (Live(e.actor) && net::Tail(e.actor) == alias) return e.actor;
        }
        for (UObject* a : ue::FindAllOf("BP_AICharacter_C")) {
            if (Live(a) && net::Tail(a) == alias) return a;
        }
    }
    // 3. Fallback: same class prefix (before "_C_") + nearest live enemy to peer puppet / pawn
    const size_t cpos = tail.find("_C_");
    const std::string clsPrefix = (cpos != std::string::npos) ? tail.substr(0, cpos + 2) : tail;
    UObject* ref = puppet::Actor();
    if (!Live(ref)) ref = net::Pawn();
    const Vec3 refLoc = Live(ref) ? net::Loc(ref) : Vec3{0, 0, 0};
    UObject* best = nullptr;
    double bestD = 3000.0;
    for (UObject* a : ue::FindAllOf("BP_AICharacter_C")) {
        if (!Live(a)) continue;
        if (ue::GetClassName(a) != clsPrefix) continue;
        bool dead = false;
        combat::HealthNorm(a, &dead);
        if (dead) continue;
        const Vec3 p = net::Loc(a);
        const double d = std::sqrt((p.X - refLoc.X) * (p.X - refLoc.X) +
                                   (p.Y - refLoc.Y) * (p.Y - refLoc.Y));
        if (d < bestD) { bestD = d; best = a; }
    }
    return best;
}

UObject* EnemyASC(UObject* actor) {
    if (!Live(actor)) return nullptr;
    UObject* asc = nullptr;
    if (ue::Get<UObject*>(actor, "AbilitySystemComponent", asc) && Live(asc)) return asc;
    if (UFunction* fn = ue::FindFunction(actor, "GetAbilitySystemComponent")) {
        ue::Params p(fn);
        if (ue::Call(actor, fn, p.data())) {
            asc = p.Get<UObject*>("ReturnValue");
            if (Live(asc)) return asc;
        }
    }
    return nullptr;
}

bool ApplyGEByPath(UObject* target, const char* gePath) {
    if (!Live(target) || !gePath || !gePath[0]) return false;
    UObject* asc = EnemyASC(target);
    if (!Live(asc)) return false;
    UObject* geCls = net::Find(gePath, true);
    if (!Live(geCls)) return false;
    if (UFunction* fn = ue::FindFunction(asc, "BP_ApplyGameplayEffectToSelf")) {
        ue::Params p(fn);
        p.Set<UObject*>("GameplayEffectClass", geCls);
        p.Set<float>("Level", 1.0f);
        return ue::Call(asc, fn, p.data());
    }
    return false;
}

void SetEnemyTimeDilation(UObject* actor, float td) {
    if (!Live(actor)) return;
    ue::Set<float>(actor, "CustomTimeDilation", td);
    UObject* mesh = nullptr;
    if (ue::Get<UObject*>(actor, "Mesh", mesh) && Live(mesh)) {
        if (UFunction* fn = ue::FindFunction(mesh, "SetPlayRate")) {
            ue::Params p(fn);
            p.Set<float>("Rate", td < 0.05f ? 0.0f : td);
            ue::Call(mesh, fn, p.data());
        }
    }
}

void SetEnemyPostureBreak(UObject* actor, bool broken) {
    if (!Live(actor)) return;
    UObject* hc = nullptr;
    UObject* hs = nullptr;
    if (ue::Get<UObject*>(actor, "HealthComponent", hc) && Live(hc) &&
        ue::Get<UObject*>(hc, "HealthSet", hs) && Live(hs)) {
        int32_t brOff = ue::PropOffset(hs, "BreakResistance");
        int32_t maxOff = ue::PropOffset(hs, "MaxBreakResistance");
        if (brOff >= 0 && maxOff >= 0) {
            float maxVal = 100.0f;
            ue::ReadMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 8, &maxVal, 4);
            const float val = broken ? 0.0f : (maxVal > 1.0f ? maxVal : 100.0f);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + brOff + 8, &val, 4);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + brOff + 12, &val, 4);
        }
    }
    if (broken) {
        ApplyGEByPath(actor, "/Game/Sparta/Core/Effects/Riposte/GE_Riposte.GE_Riposte_C");
        ApplyGEByPath(actor, "/Game/Sparta/Core/Effects/Riposte/GE_Unlock_Riposte.GE_Unlock_Riposte_C");
    }
    for (UObject* hw : ue::FindAllOf("BPC_EnemyHealthWidget_C")) {
        if (!Live(hw) || ue::GetOuter(hw) != actor) continue;
        if (UFunction* fn = ue::FindFunction(hw, broken ? "SpawnRiposteIndicator" : "ClearRiposteIndicator")) {
            ue::Params p(fn);
            ue::Call(hw, fn, p.data());
        }
    }
}

// Hook: BP_ShopHandlerBase_C::UpdateSaveData(SaveObject, TradeItem, TradeQuantity)
// BP_ShopHandlerBase_C::UpdateSaveData(SaveObject, TSoftClassPtr TradeItem,
// int32 TradeQuantity).  Offsets come from reflection, not constants.  Inside
// TradeItem (FSoftObjectPtr) the FWeakObjectPtr comes FIRST (8 bytes), then the
// FSoftObjectPath whose FTopLevelAssetPath is {FName PackageName, FName AssetName}.
// The old hard-coded 0x08 read the weak pointer as the two FNames, so a REAL
// purchase never synced (the lab wrote at the same wrong offset and agreed).
struct ShopParmLayout {
    int32_t pkg = -1;    // FName PackageName
    int32_t asset = -1;  // FName AssetName
    int32_t qty = -1;    // int32 TradeQuantity
    bool ok() const { return pkg >= 0 && asset >= 0 && qty >= 0; }
};
constexpr int32_t kSoftPtrWeakBytes = 8;   // sizeof(FWeakObjectPtr)

ShopParmLayout ShopLayout(UFunction* fn) {
    static UFunction* s_fn = nullptr;
    static ShopParmLayout s_lay;
    if (!fn) return ShopParmLayout{};
    if (fn == s_fn) return s_lay;
    ShopParmLayout lay;
    ue::Params probe(fn);
    const int32_t ti = probe.Offset("TradeItem");
    const int32_t tq = probe.Offset("TradeQuantity");
    if (ti >= 0 && tq >= 0 && tq >= ti + kSoftPtrWeakBytes + 2 * (int32_t)sizeof(ue::FName) &&
        tq + 4 <= probe.size()) {
        lay.pkg = ti + kSoftPtrWeakBytes;
        lay.asset = lay.pkg + (int32_t)sizeof(ue::FName);
        lay.qty = tq;
    }
    s_fn = fn;
    s_lay = lay;
    net::Log("[R16-SHOPSYNC] UpdateSaveData layout: TradeItem=%d TradeQuantity=%d -> pkg@%d asset@%d qty@%d%s",
             ti, tq, lay.pkg, lay.asset, lay.qty, lay.ok() ? "" : " (UNUSABLE: shop sync off)");
    return lay;
}

// Fill UpdateSaveData's TradeItem (by path) and TradeQuantity in a Params block.
bool FillShopTrade(ue::Params& p, const std::string& itemPath, int32_t qty) {
    const ShopParmLayout lay = ShopLayout(p.function());
    if (!lay.ok()) return false;
    const size_t dot = itemPath.find('.');
    if (dot == std::string::npos) return false;
    const ue::FName pkgName = ue::MakeName(itemPath.substr(0, dot).c_str());
    const ue::FName astName = ue::MakeName(itemPath.substr(dot + 1).c_str());
    uint8_t* base = static_cast<uint8_t*>(p.data());
    ue::WriteMem(base + lay.pkg, &pkgName, sizeof(pkgName));
    ue::WriteMem(base + lay.asset, &astName, sizeof(astName));
    ue::WriteMem(base + lay.qty, &qty, 4);
    return true;
}

bool OnShopUpdateSaveDataPre(UObject* self, UFunction* fn, void* parms) {
    if (g_inShopApply || !Live(self) || !fn || !parms) return false;
    static int s_shopOff = -1;
    if (s_shopOff < 0) s_shopOff = net::FileExists("SHOPSYNC_OFF.txt") ? 1 : 0;
    if (s_shopOff) return false;
    if (ue::GetClassName(self).find("ShopHandler") == std::string::npos) return false;

    const ShopParmLayout lay = ShopLayout(fn);
    if (!lay.ok()) return false;
    int32_t qty = 0;
    ue::ReadMem(reinterpret_cast<uint8_t*>(parms) + lay.qty, &qty, 4);
    if (qty == 0) return false;

    ue::FName pkgName{}, assetName{};
    ue::ReadMem(reinterpret_cast<uint8_t*>(parms) + lay.pkg, &pkgName, sizeof(pkgName));
    ue::ReadMem(reinterpret_cast<uint8_t*>(parms) + lay.asset, &assetName, sizeof(assetName));
    const std::string pkg = ue::ToString(pkgName);
    const std::string ast = ue::ToString(assetName);
    if (pkg.empty() || pkg == "None" || ast.empty() || ast == "None") return false;
    const std::string itemPath = pkg + "." + ast;

    ShopEvent ev;
    ev.seq = ++g_shopSeq;
    ev.shopTail = net::Tail(self);
    ev.itemPath = itemPath;
    ev.qty = qty;
    ev.at = Mono();
    g_shopQ.push_back(ev);
    if (g_shopQ.size() > 16) g_shopQ.pop_front();
    ++g_shopTx;
    net::Log("[R16-SHOPSYNC] local purchase shop=%s item=%s qty=%d -> peer",
             ev.shopTail.c_str(), ev.itemPath.c_str(), ev.qty);
    return false;
}

// A peer purchase received while this side cannot apply it yet (its shop handler
// is not streamed in, or the save object is not ready).  Kept until it applies --
// the peer only repeats an event for kTxRepeatSecs, so dropping it lost the stock
// change for good.  Survives Reset(): the shop may live in another area.
struct PendingShop {
    int seq = 0;
    std::string shopTail;
    std::string itemPath;
    int qty = 0;
};
std::deque<PendingShop> g_shopPending;
double g_shopPendingTryAt = 0.0;
constexpr size_t kShopPendingMax = 32;

enum class ShopApply { Applied, NotReady, Failed };

ShopApply TryApplyShopEvent(const PendingShop& ev) {
    const std::string& shopTail = ev.shopTail;
    const std::string& itemPath = ev.itemPath;
    const int qty = ev.qty;

    UObject* shop = nullptr;
    for (UObject* s : ue::FindAllOf("BP_ShopHandlerBase_C")) {
        if (Live(s) && net::Tail(s) == shopTail) { shop = s; break; }
    }
    if (!Live(shop)) return ShopApply::NotReady;

    UObject* saveObj = nullptr;
    if (UFunction* fnGet = ue::FindFunction(shop, "GetShopSaveData")) {
        ue::Params p(fnGet);
        if (ue::Call(shop, fnGet, p.data())) saveObj = p.Get<UObject*>("ReturnValue");
    }
    if (!Live(saveObj)) return ShopApply::NotReady;

    UFunction* fnUpd = ue::FindFunction(shop, "UpdateSaveData");
    if (!fnUpd) return ShopApply::Failed;

    ue::Params p(fnUpd);
    p.Set<UObject*>("SaveObject", saveObj);
    if (!FillShopTrade(p, itemPath, qty)) return ShopApply::Failed;

    g_inShopApply = true;
    const bool ok = ue::Call(shop, fnUpd, p.data());
    if (UFunction* fnLoad = ue::FindFunction(shop, "LoadItemsMap")) {
        ue::Params lp(fnLoad);
        ue::Call(shop, fnLoad, lp.data());
    }
    g_inShopApply = false;
    if (ok) {
        ++g_shopRx;
        net::Log("[R16-SHOPSYNC] synced purchase shop=%s item=%s qty=%d (seq %d)",
                 shopTail.c_str(), itemPath.c_str(), qty, ev.seq);
        return ShopApply::Applied;
    }
    return ShopApply::Failed;
}

void FlushPendingShop() {
    for (auto it = g_shopPending.begin(); it != g_shopPending.end(); ) {
        const ShopApply r = TryApplyShopEvent(*it);
        if (r == ShopApply::NotReady) { ++it; continue; }
        if (r == ShopApply::Failed) {
            net::Log("[R16-SHOPSYNC] dropped peer purchase seq %d shop=%s item=%s (apply failed)",
                     it->seq, it->shopTail.c_str(), it->itemPath.c_str());
        }
        it = g_shopPending.erase(it);
    }
}

void ApplyPeerShopEvent(int seq, const std::string& shopTail, const std::string& itemPath, int qty) {
    // The peer's g_shopSeq only restarts with its process (PeerRestarted resets
    // this), so a seq at or below the last one is always a resend.
    if (seq <= g_lastRxShopSeq) return;
    g_lastRxShopSeq = seq;
    static int s_shopOff = -1;
    if (s_shopOff < 0) s_shopOff = net::FileExists("SHOPSYNC_OFF.txt") ? 1 : 0;
    if (s_shopOff || shopTail.empty() || itemPath.empty() || qty == 0) return;

    PendingShop ev;
    ev.seq = seq;
    ev.shopTail = shopTail;
    ev.itemPath = itemPath;
    ev.qty = qty;
    const ShopApply r = TryApplyShopEvent(ev);
    if (r == ShopApply::NotReady) {
        if (g_shopPending.size() >= kShopPendingMax) g_shopPending.pop_front();
        g_shopPending.push_back(ev);
        net::Log("[R16-SHOPSYNC] peer purchase seq %d shop=%s queued (shop not loaded here yet, %d pending)",
                 seq, shopTail.c_str(), (int)g_shopPending.size());
    } else if (r == ShopApply::Failed) {
        net::Log("[R16-SHOPSYNC] peer purchase seq %d shop=%s item=%s could not be applied",
                 seq, shopTail.c_str(), itemPath.c_str());
    }
}

void EnqueueEabEvent(UObject* victim, int kind, int val) {
    if (g_inEabApply || !Live(victim)) return;
    EabEvent ev;
    ev.seq = ++g_eabEvSeq;
    ev.tail = net::Tail(victim);
    ev.kind = kind;
    ev.val = val;
    ev.at = Mono();
    g_eabEvQ.push_back(ev);
    if (g_eabEvQ.size() > 16) g_eabEvQ.pop_front();
    ++g_eabEvTx;
    net::Log("[R16-ENEMYABL] local status/mark kind=%d val=%d on %s -> peer",
             kind, val, ev.tail.c_str());
}

bool OnInflictEffectPre(UObject* self, UFunction* fn, void*) {
    if (g_inEabApply || !Live(self) || !fn) return false;
    static int s_eabOff = -1;
    if (s_eabOff < 0) s_eabOff = net::FileExists("ENEMYABL_OFF.txt") ? 1 : 0;
    if (s_eabOff) return false;
    UObject* victim = nullptr;
    if (!ue::Get<UObject*>(self, "Victim", victim) || !Live(victim)) return false;
    const std::string fname = ue::GetName(reinterpret_cast<UObject*>(fn));
    int kind = 0;
    if (fname == "InflictFragile") kind = 11;
    else if (fname == "InflictPerforation") kind = 12;
    else if (fname == "InflictPoison") kind = 13;
    else if (fname == "InflictWeak") kind = 14;
    else if (fname == "InflictBreakDamage") kind = 15;
    if (kind > 0) EnqueueEabEvent(victim, kind, 1);
    return false;
}

void SampleMethersBreathAndUnfound() {
    // 1. Mether's Breath (ID_FastTravel_C)
    static int s_mbOff = -1;
    if (s_mbOff < 0) s_mbOff = net::FileExists("METHERSBREATH_OFF.txt") ? 1 : 0;
    if (!s_mbOff && !g_mbUnlocked) {
        UObject* im = FindItemManager();
        UObject* ftCls = net::Find("/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C", false);
        if (Live(im) && Live(ftCls)) {
            if (UFunction* fn = ue::FindFunction(im, "GetItemStacksByClass")) {
                ue::Params p(fn);
                p.Set<UObject*>("ItemDef", ftCls);
                if (ue::Call(im, fn, p.data()) && p.Get<int32_t>("ReturnValue") > 0) {
                    g_mbUnlocked = 1;
                    net::Log("[R16-METHERSBREATH] detected local ID_FastTravel_C -> peer");
                }
            }
        }
    }

    // 2. Unfound Path final staircase (BPC_HubEventComponent_C / BP_SpartaLevelScript_HubTower_C)
    static int s_ufpOff = -1;
    if (s_ufpOff < 0) s_ufpOff = net::FileExists("UNFOUND_OFF.txt") ? 1 : 0;
    if (!s_ufpOff && !g_ufpOpen) {
        UObject* hec = ue::FindFirstOf("BPC_HubEventComponent_C");
        if (Live(hec)) {
            int32_t bc = 0;
            if (ue::Get<int32_t>(hec, "OvumStairsEventBroadcasted", bc) && bc > 0) {
                g_ufpOpen = 1;
                net::Log("[R16-UNFOUND] detected local OvumStairsEventBroadcasted=%d -> peer", (int)bc);
            }
        }
        if (!g_ufpOpen) {
            for (UObject* ht : ue::FindAllOf("BP_SpartaLevelScript_HubTower_C")) {
                if (Live(ht) && ue::GetBool(ht, "FinalStairsShouldOpen")) {
                    g_ufpOpen = 1;
                    net::Log("[R16-UNFOUND] detected local FinalStairsShouldOpen=1 -> peer");
                    break;
                }
            }
        }
    }
}

void ApplyPeerMethersBreath(int peerMb) {
    if (peerMb <= 0 || g_mbUnlocked || g_mbGranted) return;
    static int s_mbOff = -1;
    if (s_mbOff < 0) s_mbOff = net::FileExists("METHERSBREATH_OFF.txt") ? 1 : 0;
    if (s_mbOff) return;

    UObject* im = FindItemManager();
    UObject* ftCls = net::Find("/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C", true);
    if (!Live(im) || !Live(ftCls)) return;

    // Reset() re-arms g_mbUnlocked on every level load, and the local detector can
    // miss the item while its class is still unloaded.  Ask the inventory itself
    // before granting, so an owned key item is never stacked again.  If the
    // inventory cannot be asked, do nothing now and retry on the next peer line.
    {
        UFunction* fnStacks = ue::FindFunction(im, "GetItemStacksByClass");
        if (!fnStacks) return;
        ue::Params sp(fnStacks);
        sp.Set<UObject*>("ItemDef", ftCls);
        if (!ue::Call(im, fnStacks, sp.data())) return;
        if (sp.Get<int32_t>("ReturnValue") > 0) {
            g_mbUnlocked = 1;
            return;
        }
    }

    bool added = false;
    if (UFunction* fn = ue::FindFunction(im, "AddItemByClass")) {
        ue::Params p(fn);
        p.Set<UObject*>("ItemDef", ftCls);
        p.Set<int32_t>("StackCount", 1);
        added = ue::Call(im, fn, p.data());
    }
    const bool geOk = ApplyGEByPath(net::Pawn(), "/Game/Sparta/Core/Player/Upgrades/Effects/GE_Unlock_FastTravel.GE_Unlock_FastTravel_C");
    for (UObject* s : ue::FindAllOf("BP_GloomSiphon_C")) {
        if (!Live(s)) continue;
        if (UFunction* fn = ue::FindFunction(s, "MethersBreathVFXHandler")) {
            ue::Params p(fn);
            p.Set<bool>("HasItem", true);
            ue::Call(s, fn, p.data());
        }
    }
    if (added || geOk) {
        g_mbGranted = 1;
        g_mbUnlocked = 1;
        ++g_mbSynced;
        net::Log("[R16-METHERSBREATH] granted ID_FastTravel_C (item=%d ge=%d)", added ? 1 : 0, geOk ? 1 : 0);
    }
}

void ApplyPeerUnfoundPath(int peerUfp) {
    if (peerUfp <= 0 || g_ufpApplied) return;
    static int s_ufpOff = -1;
    if (s_ufpOff < 0) s_ufpOff = net::FileExists("UNFOUND_OFF.txt") ? 1 : 0;
    if (s_ufpOff) return;

    bool did = false;
    for (UObject* st : ue::FindAllOf("BP_FinalLvlStaircase_C")) {
        if (!Live(st)) continue;
        if (UFunction* fn = ue::FindFunction(st, "OpenStaircase")) { ue::Params p(fn); did |= ue::Call(st, fn, p.data()); }
        if (UFunction* fn = ue::FindFunction(st, "DisableCollision")) { ue::Params p(fn); ue::Call(st, fn, p.data()); }
        if (UFunction* fn = ue::FindFunction(st, "ActivateCorruptedOvumRoomDataLayer")) { ue::Params p(fn); ue::Call(st, fn, p.data()); }
    }
    UObject* hec = ue::FindFirstOf("BPC_HubEventComponent_C");
    if (Live(hec)) {
        ue::Set<int32_t>(hec, "OvumStairsEventBroadcasted", 1);
        if (UFunction* fn = ue::FindFunction(hec, "SaveHubData")) { ue::Params p(fn); ue::Call(hec, fn, p.data()); }
        did = true;
    }
    if (did) {
        g_ufpApplied = 1;
        g_ufpOpen = 1;
        ++g_ufpSynced;
        net::Log("[R16-UNFOUND] synced Final Staircase open + OvumStairsEventBroadcasted=1");
    }
}

void SampleEnemyAbilitiesAndPosture() {
    if (!g_shopHooked) {
        g_shopHooked = true;
        ue::HookPreSkipName("UpdateSaveData", &OnShopUpdateSaveDataPre);
    }
    if (!g_eabHooked) {
        g_eabHooked = true;
        ue::HookPreSkipName("InflictFragile", &OnInflictEffectPre);
        ue::HookPreSkipName("InflictPerforation", &OnInflictEffectPre);
        ue::HookPreSkipName("InflictPoison", &OnInflictEffectPre);
        ue::HookPreSkipName("InflictWeak", &OnInflictEffectPre);
        ue::HookPreSkipName("InflictBreakDamage", &OnInflictEffectPre);
    }

    const double now = Mono();
    while (!g_shopQ.empty() && now - g_shopQ.front().at > kTxRepeatSecs) g_shopQ.pop_front();
    while (!g_eabEvQ.empty() && now - g_eabEvQ.front().at > kTxRepeatSecs) g_eabEvQ.pop_front();

    g_eabStates = g_eabLabOverride;

    static int s_eabOff = -1;
    if (s_eabOff < 0) s_eabOff = net::FileExists("ENEMYABL_OFF.txt") ? 1 : 0;
    if (!s_eabOff) {
        // 1. Smert Time Stop (BP_Smert_TimeStop_AI_C)
        for (UObject* ts : ue::FindAllOf("BP_Smert_TimeStop_AI_C")) {
            if (!Live(ts) || ue::GetBool(ts, "bDeactivated")) continue;
            UObject* ai = nullptr;
            if (ue::Get<UObject*>(ts, "OwnerAI", ai) && Live(ai)) {
                g_eabStates.push_back(EabState{net::Tail(ai), 1, 1});
            }
        }
        // 2. Harros Stone Stun (GA_StoneStun_Handler_C)
        for (UObject* ss : ue::FindAllOf("GA_StoneStun_Handler_C")) {
            if (!Live(ss) || !ue::GetBool(ss, "Active")) continue;
            UObject* av = nullptr;
            if (UFunction* fn = ue::FindFunction(ss, "GetAvatarActorFromActorInfo")) {
                ue::Params p(fn);
                if (ue::Call(ss, fn, p.data())) av = p.Get<UObject*>("ReturnValue");
            }
            if (Live(av) && av != net::Pawn()) {
                g_eabStates.push_back(EabState{net::Tail(av), 2, 1});
            }
        }
        // 3. Stasis (GA_StasisHandler_C)
        for (UObject* st : ue::FindAllOf("GA_StasisHandler_C")) {
            if (!Live(st) || !ue::GetBool(st, "bActive")) continue;
            UObject* av = nullptr;
            if (UFunction* fn = ue::FindFunction(st, "GetAvatarActorFromActorInfo")) {
                ue::Params p(fn);
                if (ue::Call(st, fn, p.data())) av = p.Get<UObject*>("ReturnValue");
            }
            float td = 0.25f;
            ue::Get<float>(st, "TimeDilation", td);
            if (Live(av) && av != net::Pawn()) {
                g_eabStates.push_back(EabState{net::Tail(av), 3, (int)(td * 100.0f)});
            }
        }
    }

    // 4. Posture Break / Riposte-Ready on owned enemies
    static int s_postOff = -1;
    if (s_postOff < 0) s_postOff = net::FileExists("POSTURESYNC_OFF.txt") ? 1 : 0;
    if (!s_postOff) {
        for (const NpcEntry& e : state().combat.npcLast) {
            UObject* a = e.actor;
            if (!Live(a)) continue;
            const std::string t = net::Tail(a);
            if (!state().combat.ownedTails.Has(t)) continue;
            UObject* hc = nullptr;
            UObject* hs = nullptr;
            bool broken = false;
            if (ue::Get<UObject*>(a, "HealthComponent", hc) && Live(hc) &&
                ue::Get<UObject*>(hc, "HealthSet", hs) && Live(hs)) {
                int32_t brOff = ue::PropOffset(hs, "BreakResistance");
                int32_t maxOff = ue::PropOffset(hs, "MaxBreakResistance");
                if (brOff >= 0 && maxOff >= 0) {
                    float curBr = 1.0f, maxBr = 0.0f;
                    ue::ReadMem(reinterpret_cast<uint8_t*>(hs) + brOff + 12, &curBr, 4);
                    ue::ReadMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 8, &maxBr, 4);
                    if (maxBr > 1.0f && curBr <= 0.01f) broken = true;
                }
            }
            if (broken) g_eabStates.push_back(EabState{t, 4, 1});
        }
    }
}

// Undo one applied peer state on the actor it was applied to.
void UndoPeerEab(const std::string& key, const PeerEabApplied& e, const char* why) {
    UObject* a = e.obj.Get();
    if (!Live(a)) return;
    const size_t bar = key.find('|');
    const std::string tail = (bar != std::string::npos) ? key.substr(0, bar) : key;
    const int kind = (bar != std::string::npos) ? std::atoi(key.c_str() + bar + 1) : 0;
    g_inEabApply = true;
    if (kind == 1 || kind == 2 || kind == 3) {
        SetEnemyTimeDilation(a, 1.0f);
        net::Log("[R16-ENEMYABL] cleared kind=%d on %s (td=1.0, %s)", kind, tail.c_str(), why);
    } else if (kind == 4) {
        SetEnemyPostureBreak(a, false);
        net::Log("[R16-POSTURE] cleared PostureBreak on %s (%s)", tail.c_str(), why);
    }
    g_inEabApply = false;
}

// Restore every enemy we froze / posture-broke for the peer.  Called when the
// peer restarts, goes silent (disconnect), or the world resets: without it an
// enemy kept CustomTimeDilation 0.001 forever once the bookkeeping was dropped.
void UndoAllPeerEab(const char* why) {
    for (const auto& kv : g_peerEabApplied) UndoPeerEab(kv.first, kv.second, why);
    g_peerEabApplied.clear();
}

void ApplyPeerEabStates(const std::vector<EabState>& peerList) {
    static int s_eabOff = -1;
    if (s_eabOff < 0) s_eabOff = net::FileExists("ENEMYABL_OFF.txt") ? 1 : 0;
    static int s_postOff = -1;
    if (s_postOff < 0) s_postOff = net::FileExists("POSTURESYNC_OFF.txt") ? 1 : 0;

    std::unordered_set<std::string> nowKeys;
    for (const EabState& s : peerList) {
        if (s.tail.empty()) continue;
        if (s.kind == 4 && s_postOff) continue;
        if (s.kind != 4 && s_eabOff) continue;
        const std::string key = s.tail + "|" + std::to_string(s.kind);
        nowKeys.insert(key);
        auto it = g_peerEabApplied.find(key);
        if (it != g_peerEabApplied.end() && it->second.val == s.val) continue;

        // Keep the actor this key is already bound to; resolve only when unbound.
        UObject* a = (it != g_peerEabApplied.end()) ? it->second.obj.Get() : nullptr;
        if (!Live(a)) {
            a = FindEnemyByTail(s.tail);
            if (!Live(a)) continue;
            // The nearest-of-class fallback must not grab an enemy another peer
            // tail already owns for the same kind (two frozen peers -> one enemy).
            bool taken = false;
            const std::string suffix = "|" + std::to_string(s.kind);
            for (const auto& kv : g_peerEabApplied) {
                if (kv.first == key) continue;
                if (kv.first.size() < suffix.size() ||
                    kv.first.compare(kv.first.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
                if (kv.second.obj.Get() == a) { taken = true; break; }
            }
            if (taken) continue;
        }
        g_inEabApply = true;
        if (s.kind == 1) {
            SetEnemyTimeDilation(a, 0.001f);
            ApplyGEByPath(a, "/Game/Sparta/Core/Shells/Smert/GE_Smert_TimeStop_Active.GE_Smert_TimeStop_Active_C");
            ++g_eabStateSynced;
            net::Log("[R16-ENEMYABL] applied TimeStop on %s", s.tail.c_str());
        } else if (s.kind == 2) {
            SetEnemyTimeDilation(a, 0.001f);
            ApplyGEByPath(a, "/Game/Sparta/Core/Effects/StoneStun/GE_StoneStun_Stack.GE_StoneStun_Stack_C");
            ++g_eabStateSynced;
            net::Log("[R16-ENEMYABL] applied StoneStun on %s", s.tail.c_str());
        } else if (s.kind == 3) {
            const float td = (s.val > 0 && s.val < 100) ? (s.val / 100.0f) : 0.25f;
            SetEnemyTimeDilation(a, td);
            ++g_eabStateSynced;
            net::Log("[R16-ENEMYABL] applied Stasis (td=%.2f) on %s", td, s.tail.c_str());
        } else if (s.kind == 4) {
            SetEnemyPostureBreak(a, true);
            ++g_postureSynced;
            net::Log("[R16-POSTURE] synced PostureBreak + RiposteIndicator on %s", s.tail.c_str());
        }
        g_inEabApply = false;
        PeerEabApplied& slot = g_peerEabApplied[key];
        slot.val = s.val;
        slot.obj = a;
    }

    // Clear any previously applied states that are no longer in peerList, on the
    // exact actor they were applied to.
    for (auto it = g_peerEabApplied.begin(); it != g_peerEabApplied.end(); ) {
        if (nowKeys.count(it->first)) { ++it; continue; }
        UndoPeerEab(it->first, it->second, "peer ended");
        it = g_peerEabApplied.erase(it);
    }
}

void ApplyPeerEabEvent(int seq, const std::string& tail, int kind, int val) {
    if (seq <= g_lastRxEabEvSeq) return;
    g_lastRxEabEvSeq = seq;
    static int s_eabOff = -1;
    if (s_eabOff < 0) s_eabOff = net::FileExists("ENEMYABL_OFF.txt") ? 1 : 0;
    if (s_eabOff || tail.empty()) return;

    UObject* a = FindEnemyByTail(tail);
    if (!Live(a)) return;
    const char* ge = nullptr;
    switch (kind) {
        case 11: ge = "/Game/Sparta/Core/Effects/StatusEffects/Fragile/GE_Fragile.GE_Fragile_C"; break;
        case 12: ge = "/Game/Sparta/Core/Effects/StatusEffects/Perforation/GE_Perforation.GE_Perforation_C"; break;
        case 13: ge = "/Game/Sparta/Core/Effects/StatusEffects/Poison/GE_Poison.GE_Poison_C"; break;
        case 14: ge = "/Game/Sparta/Core/Effects/StatusEffects/Weak/GE_Weak.GE_Weak_C"; break;
        case 15: ge = "/Game/Sparta/Core/Effects/Break/GE_BreakDamage.GE_BreakDamage_C"; break;
        default: break;
    }
    g_inEabApply = true;
    const bool ok = ge ? ApplyGEByPath(a, ge) : false;
    g_inEabApply = false;
    ++g_eabEvRx;
    net::Log("[R16-ENEMYABL] synced mark/status kind=%d val=%d on %s (geOk=%d)",
             kind, val, tail.c_str(), ok ? 1 : 0);
}

}  // namespace

bool IsHardenFrozen() { return g_hardenFrozen; }

void Tick2() {
    if (!state().toggles.partB) return;
    SampleBossArena();
    SampleDungeonVariants();
    SamplePuzzlesAndSpawners();
    SampleLocalAbilities();
    SampleMethersBreathAndUnfound();
    SampleEnemyAbilitiesAndPosture();

    const double now = Mono();
    // Peer went silent (disconnect / crash / left): restore enemies, Harden freeze, and hidden boss.
    if (g_lastPeerLineAt > 0.0 && now - g_lastPeerLineAt > 3.0) {
        if (!g_peerEabApplied.empty()) UndoAllPeerEab("peer silent");
        if (g_hardenFrozen) ClearHardenFreezeImpl("peer silent");
        if ((g_lastAppliedQuirk & 1) != 0) UndoBossQuirk("peer silent");
    }
    if (!g_shopPending.empty() && now >= g_shopPendingTryAt) {
        g_shopPendingTryAt = now + 1.0;
        FlushPendingShop();
    }
}

void ClearHardenFreeze() {
    ClearHardenFreezeImpl("puppet reset");
}

void PeerRestarted() {
    g_pzlPending.clear();   // [R17-LATESTREAM] the peer's world starts over
    g_lastPeerBsaSeq = 0;
    g_lastPeerNmSeq = 0;
    g_lastRxPzlSeq = 0;
    g_lastPeerAblSeq = 0;
    g_lastPeerNgpSeq = 0;
    g_lastRxShopSeq = 0;
    g_lastRxEabEvSeq = 0;
    UndoAllPeerEab("peer restarted");
    ClearHardenFreezeImpl("peer restarted");
    UndoBossQuirk("peer restarted");
}

void Reset() {
    g_bsaBossTail.clear();
    g_bsaQuirk = 0;
    UndoBossQuirk("world reset");
    g_dngList.clear();
    g_dngApplied.clear();
    g_pzlSeen.clear();
    g_movers.clear();
    g_bellEcho.clear();
    g_pzlQ.clear();
    g_ablName.clear();
    g_ablActive = 0;
    ClearHardenFreezeImpl("world reset");
    g_nmState = -1;
    g_mbUnlocked = 0;
    g_mbGranted = 0;
    g_ufpOpen = 0;
    g_ufpApplied = 0;
    g_shopQ.clear();
    // Peer-side monotonic seqs (g_lastPeerBsaSeq / g_lastRxPzlSeq / g_lastPeerAblSeq /
    // g_lastPeerNmSeq / g_lastRxShopSeq / g_lastRxEabEvSeq) survive local world Reset:
    // the peer's seq counters survive ITS world changes, so zeroing ours on a level load
    // made still-repeating events apply a second time.  PeerRestarted resets them.
    g_eabStates.clear();
    g_eabLabOverride.clear();
    UndoAllPeerEab("world reset");
    g_eabEvQ.clear();
}

void Serialize(std::string* out) {
    if (!out || !state().toggles.partB) return;
    if (!g_bsaBossTail.empty()) {
        *out += net::Fmt(",\"bsa\":[%d,\"%s\",%.0f,%.0f,%.0f,%d]",
                         g_bsaSeq, EscapeStr(g_bsaBossTail).c_str(),
                         g_bsaPos.X, g_bsaPos.Y, g_bsaPos.Z, g_bsaQuirk);
    }
    if (!g_dngList.empty()) {
        *out += ",\"dng\":[";
        for (size_t i = 0; i < g_dngList.size(); ++i) {
            if (i) *out += ',';
            *out += net::Fmt("[\"%s\",\"%s\"]",
                             EscapeStr(g_dngList[i].selectorTail).c_str(),
                             EscapeStr(g_dngList[i].eventPath).c_str());
        }
        *out += "]";
    }
    if (!g_pzlQ.empty()) {
        *out += ",\"pzl\":[";
        bool first = true;
        for (const PzlEvent& e : g_pzlQ) {
            if (!first) *out += ','; first = false;
            *out += net::Fmt("[%d,\"%s\",%d,%d]", e.seq, EscapeStr(e.tail).c_str(), e.kind, e.val);
        }
        *out += "]";
    }
    if (g_ablSeq > 0 || !g_sealName.empty()) {
        *out += net::Fmt(",\"abl\":[%d,\"%s\",%d,\"%s\"]", g_ablSeq, EscapeStr(g_ablName).c_str(), g_ablActive, EscapeStr(g_sealName).c_str());
    }
    if (g_ngpSeq > 0) {
        *out += net::Fmt(",\"ngp\":%d", g_ngpSeq);
    }
    if (g_nmSeq > 0 && g_nmState >= 0) {
        *out += net::Fmt(",\"nm\":[%d,%d]", g_nmSeq, g_nmState);
    }
    if (g_mbUnlocked > 0) {
        *out += ",\"mb\":1";
    }
    if (g_ufpOpen > 0) {
        *out += ",\"ufp\":1";
    }
    if (!g_shopQ.empty()) {
        *out += ",\"shp\":[";
        bool first = true;
        for (const ShopEvent& e : g_shopQ) {
            if (!first) *out += ','; first = false;
            *out += net::Fmt("[%d,\"%s\",\"%s\",%d]", e.seq,
                             EscapeStr(e.shopTail).c_str(), EscapeStr(e.itemPath).c_str(), e.qty);
        }
        *out += "]";
    }
    if (!g_eabStates.empty()) {
        *out += ",\"eab\":[";
        for (size_t i = 0; i < g_eabStates.size(); ++i) {
            if (i) *out += ',';
            *out += net::Fmt("[\"%s\",%d,%d]", EscapeStr(g_eabStates[i].tail).c_str(),
                             g_eabStates[i].kind, g_eabStates[i].val);
        }
        *out += "]";
    }
    if (!g_eabEvQ.empty()) {
        *out += ",\"eabev\":[";
        bool first = true;
        for (const EabEvent& e : g_eabEvQ) {
            if (!first) *out += ','; first = false;
            *out += net::Fmt("[%d,\"%s\",%d,%d]", e.seq, EscapeStr(e.tail).c_str(), e.kind, e.val);
        }
        *out += "]";
    }
}

void OnPeerLine(const std::string& line) {
    if (!state().toggles.partB) return;
    if (g_labMuteUntil > 0.0) {
        if (Mono() < g_labMuteUntil) return;
        g_labMuteUntil = 0.0;
        net::Log("partbtest peer_mute: peer lines resumed");
    }
    g_lastPeerLineAt = Mono();
    std::string sec;
    double ngpVal = 0.0;
    if (net::KvNum(line, "ngp", &ngpVal)) {
        int seq = (int)ngpVal;
        if (seq > g_lastPeerNgpSeq) {
            g_lastPeerNgpSeq = seq;
            net::Log("partb: WARNING partner triggered New Game Plus (seq=%d) -- local save untouched", seq);
        }
    }
    double mbVal = 0.0;
    if (net::KvNum(line, "mb", &mbVal) && mbVal > 0.5) {
        ApplyPeerMethersBreath(1);
    }
    double ufpVal = 0.0;
    if (net::KvNum(line, "ufp", &ufpVal) && ufpVal > 0.5) {
        ApplyPeerUnfoundPath(1);
    }
    if (net::Section(line, "bsa", &sec) && sec.size() > 4) {
        auto t = SplitTuple(sec);
        if (t.size() >= 6) {
            ApplyPeerBossArena(std::atoi(t[0].c_str()), t[1],
                               std::strtod(t[2].c_str(), nullptr),
                               std::strtod(t[3].c_str(), nullptr),
                               std::strtod(t[4].c_str(), nullptr),
                               std::atoi(t[5].c_str()));
        }
    }
    if (net::Section(line, "dng", &sec) && sec.size() > 4) {
        size_t pos = 1;
        while (pos < sec.size()) {
            size_t o = sec.find('[', pos), c = sec.find(']', o == std::string::npos ? pos : o);
            if (o == std::string::npos || c == std::string::npos) break;
            auto t = SplitTuple(sec.substr(o, c - o + 1));
            if (t.size() >= 2) ApplyPeerDungeonVariant(t[0], t[1]);
            pos = c + 1;
        }
    }
    if (net::Section(line, "pzl", &sec) && sec.size() > 4) {
        size_t pos = 1;
        while (pos < sec.size()) {
            size_t o = sec.find('[', pos), c = sec.find(']', o == std::string::npos ? pos : o);
            if (o == std::string::npos || c == std::string::npos) break;
            auto t = SplitTuple(sec.substr(o, c - o + 1));
            if (t.size() >= 4) {
                ApplyPeerPuzzle(std::atoi(t[0].c_str()), t[1], std::atoi(t[2].c_str()), std::atoi(t[3].c_str()));
            }
            pos = c + 1;
        }
    }
    if (net::Section(line, "shp", &sec) && sec.size() > 4) {
        size_t pos = 1;
        while (pos < sec.size()) {
            size_t o = sec.find('[', pos), c = sec.find(']', o == std::string::npos ? pos : o);
            if (o == std::string::npos || c == std::string::npos) break;
            auto t = SplitTuple(sec.substr(o, c - o + 1));
            if (t.size() >= 4) {
                ApplyPeerShopEvent(std::atoi(t[0].c_str()), t[1], t[2], std::atoi(t[3].c_str()));
            }
            pos = c + 1;
        }
    }
    {
        std::vector<EabState> peerEab;
        if (net::Section(line, "eab", &sec) && sec.size() > 4) {
            size_t pos = 1;
            while (pos < sec.size()) {
                size_t o = sec.find('[', pos), c = sec.find(']', o == std::string::npos ? pos : o);
                if (o == std::string::npos || c == std::string::npos) break;
                auto t = SplitTuple(sec.substr(o, c - o + 1));
                if (t.size() >= 3) {
                    peerEab.push_back(EabState{t[0], std::atoi(t[1].c_str()), std::atoi(t[2].c_str())});
                }
                pos = c + 1;
            }
        }
        if (!peerEab.empty() || !g_peerEabApplied.empty()) ApplyPeerEabStates(peerEab);
    }
    if (net::Section(line, "eabev", &sec) && sec.size() > 4) {
        size_t pos = 1;
        while (pos < sec.size()) {
            size_t o = sec.find('[', pos), c = sec.find(']', o == std::string::npos ? pos : o);
            if (o == std::string::npos || c == std::string::npos) break;
            auto t = SplitTuple(sec.substr(o, c - o + 1));
            if (t.size() >= 4) {
                ApplyPeerEabEvent(std::atoi(t[0].c_str()), t[1], std::atoi(t[2].c_str()), std::atoi(t[3].c_str()));
            }
            pos = c + 1;
        }
    }
    if (net::Section(line, "abl", &sec) && sec.size() > 4) {
        auto t = SplitTuple(sec);
        if (t.size() >= 3) {
            ApplyPeerAbility(std::atoi(t[0].c_str()), t[1], std::atoi(t[2].c_str()));
        }
    }
    if (net::Section(line, "nm", &sec) && sec.size() > 2) {
        auto t = SplitTuple(sec);
        if (t.size() >= 2) {
            ApplyPeerNightMode(std::atoi(t[0].c_str()), std::atoi(t[1].c_str()));
        }
    }
}

std::string Status() {
    return net::Fmt("partb=%s pulls:%d quirks:%d dng:%d pzl:%d/%d abl:%d seal:%s ngp:%d/%d/%d nm:%d/%d lift:%d/%d/%d mb:%d/%d ufp:%d/%d shp:%d/%d eab:%d/%d/%d pst:%d late:%d/%d\n",
                    state().toggles.partB ? "on" : "off",
                    g_bossPulls, g_bossQuirksSynced, g_dngSynced,
                    g_pzlTx, g_pzlRx, g_ablSynced,
                    g_sealName.empty() ? "-" : g_sealName.c_str(),
                    g_ngpSeq, g_lastPeerNgpSeq, g_ngpVetoed,
                    g_nmState, g_nmSynced, g_liftTx, g_liftRx, g_liftSkip,
                    g_mbUnlocked, g_mbSynced, g_ufpOpen, g_ufpSynced,
                    g_shopTx, g_shopRx,
                    g_eabStateSynced, g_eabEvTx, g_eabEvRx, g_postureSynced,
                    static_cast<int>(g_pzlPending.size()), g_pzlLate);
}

bool OnCommand(const std::string& cmd, const std::string& rest) {
    if (cmd != "partbtest") return false;
    std::string sub = rest;
    while (!sub.empty() && (unsigned char)sub.front() <= ' ') sub.erase(sub.begin());
    while (!sub.empty() && (unsigned char)sub.back() <= ' ') sub.pop_back();

    auto ovumInvCount = []() -> int {
        UObject* pc = net::PC();
        if (!Live(pc)) return -1;
        UObject* im = nullptr;
        for (UObject* c : ue::FindAllOf("SpartaItemManagerComponent")) {
            if (Live(c) && ue::GetOuter(c) == pc) { im = c; break; }
        }
        if (!Live(im)) {
            auto all = ue::FindAllOf("SpartaItemManagerComponent");
            for (UObject* c : all) { if (Live(c)) { im = c; break; } }
        }
        if (!Live(im)) return -1;
        UObject* def = net::Find("/Game/Sparta/Items/Pickups/Core/ID_Ovum.ID_Ovum_C", true);
        if (!Live(def)) return -2;
        if (UFunction* fn = ue::FindFunction(im, "GetTotalItemCountByDefinition")) {
            ue::Params p(fn);
            p.Set<UObject*>("ItemDef", def);
            if (ue::Call(im, fn, p.data())) return (int)p.Get<int32_t>("ReturnValue");
        }
        return -3;
    };

    if (sub == "dump" || sub.empty()) {
        auto ths = ue::FindAllOf("BP_DayNight_Interaction_Thestus_C");
        auto ovs = ue::FindAllOf("BPSO_Ovum_C");
        auto fbms = ue::FindAllOf("BPSO_FC_FinalBossManager_C");
        auto vcs = ue::FindAllOf("BP_Vlas_Cage_01_C");
        auto sels = ue::FindAllOf("BP_LevelInstanceSelector_C");
        int loadedSels = 0;
        for (UObject* s : sels) if (Live(s) && ue::GetBool(s, "bIsLevelLoaded")) ++loadedSels;
        int nmVal = -1;
        for (UObject* t : ths) if (Live(t)) { nmVal = ue::GetBool(t, "bInNightMode") ? 1 : 0; break; }
        int32_t fbmCores = -1;
        for (UObject* f : fbms) {
            if (Live(f) && net::FullName(f).find("PersistentLevel.") != std::string::npos) {
                ue::Get<int32_t>(f, "ClensedCores", fbmCores);
                break;
            }
        }
        int32_t egonDon = -1;
        int32_t gorfRel = -1, vlasRel = -1, thestusRel = -1, genessaRel = -1;
        int32_t brigVal = -1, wormVal = -1;
        UObject* ql = ue::FindFirstOf("BPC_QuestLogComponent_C");
        if (Live(ql)) {
            ue::Get<int32_t>(ql, "BlisterBoiDonations", egonDon);
            ue::MapWalkStrInt(ql, "NPCRelationships", [&](const char* k, int32_t v) {
                if (std::strcmp(k, "Gorf") == 0) gorfRel = v;
                else if (std::strcmp(k, "Vlas") == 0) vlasRel = v;
                else if (std::strcmp(k, "Thestus") == 0) thestusRel = v;
                else if (std::strcmp(k, "Sester Genessa") == 0) genessaRel = v;
                return true;
            });
            ue::MapWalkStrInt(ql, "ImmortalBrigSpoils", [&](const char* k, int32_t v) {
                if (std::strcmp(k, "RIG_BRIG") == 0) brigVal = v;
                return true;
            });
            ue::MapWalkStrInt(ql, "WormfishGold", [&](const char* k, int32_t v) {
                if (std::strcmp(k, "RIG_WORM") == 0) wormVal = v;
                return true;
            });
        }
        net::Log("partbtest dump: thestus=%d(nm=%d) ovumSO=%d ovumInv=%d fbm=%d(cores=%d) vlasCage=%d sels=%d(loaded=%d) egonDon=%d rel(gorf=%d,vlas=%d,thestus=%d,gen=%d) brig=%d worm=%d",
                 (int)ths.size(), nmVal, (int)ovs.size(), ovumInvCount(), (int)fbms.size(), (int)fbmCores,
                 (int)vcs.size(), (int)sels.size(), loadedSels, (int)egonDon,
                 (int)gorfRel, (int)vlasRel, (int)thestusRel, (int)genessaRel, (int)brigVal, (int)wormVal);
        return true;
    }

    if (sub == "thestus_load") {
        const char* thPath = "/Game/Sparta/Core/Interaction/BP_DayNight_Interaction_Thestus.BP_DayNight_Interaction_Thestus_C";
        UObject* cls = net::Find(thPath, true);
        net::Log("partbtest thestus_load: loaded=%d", Live(cls) ? 1 : 0);
        return true;
    }

    if (sub == "thestus_spawn") {
        const char* thPath = "/Game/Sparta/Core/Interaction/BP_DayNight_Interaction_Thestus.BP_DayNight_Interaction_Thestus_C";
        UObject* cls = net::Find(thPath, true);
        UObject* world = net::World();
        UObject* pawn = net::Pawn();
        ue::UClass* gsCls = ue::FindClass("GameplayStatics");
        UObject* gsCdo = gsCls ? ue::GetCDO(gsCls) : nullptr;
        UFunction* fnBegin = Live(gsCdo) ? ue::FindFunction(gsCdo, "BeginDeferredActorSpawnFromClass") : nullptr;
        UFunction* fnFin   = Live(gsCdo) ? ue::FindFunction(gsCdo, "FinishSpawningActor") : nullptr;
        if (Live(cls) && Live(world) && Live(pawn) && fnBegin && fnFin) {
            Vec3 loc = net::Loc(pawn);
            ue::FTransform xf{};
            xf.Rotation.W = 1.0;
            xf.Translation = ue::FVector{loc.X + 220.0, loc.Y, loc.Z};
            xf.Scale3D = ue::FVector{1.0, 1.0, 1.0};
            ue::Params pb(fnBegin);
            pb.Set<UObject*>("WorldContextObject", world);
            pb.Set<UObject*>("ActorClass", cls);
            pb.Set<ue::FTransform>("SpawnTransform", xf);
            pb.Set<uint8_t>("CollisionHandlingOverride", 1);
            if (ue::Call(gsCdo, fnBegin, pb.data())) {
                UObject* spawned = pb.Get<UObject*>("ReturnValue");
                if (Live(spawned)) {
                    ue::SetBool(spawned, "StartUnlocked", true);
                    ue::Params pf(fnFin);
                    pf.Set<UObject*>("Actor", spawned);
                    pf.Set<ue::FTransform>("SpawnTransform", xf);
                    ue::Call(gsCdo, fnFin, pf.data());
                }
            }
        }
        auto ths = ue::FindAllOf("BP_DayNight_Interaction_Thestus_C");
        net::Log("partbtest thestus_spawn: count=%d", (int)ths.size());
        return true;
    }

    // [R13-DNGLAB] partbtest sels -- every live dungeon selector, its load state and the
    // event (layout) it loaded, so the rig can compare host and guest line by line.
    if (sub == "sels") {
        int n = 0;
        for (UObject* sel : ue::FindAllOf("BP_LevelInstanceSelector_C")) {
            if (!Live(sel)) continue;
            ++n;
            UObject* ev = nullptr;
            std::string evPath = "-";
            if (ue::Get<UObject*>(sel, "LastEventLoaded", ev) && Live(ev)) evPath = ue::GetName(ev);
            const Vec3 p = net::Loc(sel);
            net::Log("partbtest sels: %s cls=%s loaded=%d event=%s at (%.0f %.0f %.0f)",
                     net::Tail(sel).c_str(), ue::GetClassName(sel).c_str(),
                     ue::GetBool(sel, "bIsLevelLoaded") ? 1 : 0, evPath.c_str(), p.X, p.Y, p.Z);
        }
        net::Log("partbtest sels: %d live selector(s), synced=%d", n, g_dngSynced);
        return true;
    }
    if (sub == "thestus") {
        auto ths = ue::FindAllOf("BP_DayNight_Interaction_Thestus_C");
        if (ths.empty()) {
            net::Log("partbtest thestus: 0 BP_DayNight_Interaction_Thestus_C live");
            return true;
        }
        UObject* th = ths[0];
        if (!Live(th)) { net::Log("partbtest thestus: invalid"); return true; }
        int before = ue::GetBool(th, "bInNightMode") ? 1 : 0;
        if (UFunction* fnEn = ue::FindFunction(th, "EnableThestus")) {
            ue::Params p(fnEn);
            ue::Call(th, fnEn, p.data());
        }
        bool ok = false;
        if (UFunction* fn = ue::FindFunction(th, "togglenightmode")) {
            ue::Params p(fn);
            ok = ue::Call(th, fn, p.data());
        }
        int after = ue::GetBool(th, "bInNightMode") ? 1 : 0;
        if (after == before) {
            ue::SetBool(th, "bInNightMode", before == 0);
            if (UFunction* fnUpd = ue::FindFunction(th, "UpdateNightModeState")) {
                ue::Params pu(fnUpd);
                ue::Call(th, fnUpd, pu.data());
            }
            after = ue::GetBool(th, "bInNightMode") ? 1 : 0;
        }
        net::Log("partbtest thestus: togglenightmode ok=%d bInNightMode %d->%d", ok ? 1 : 0, before, after);
        return true;
    }

    if (sub == "headtree_hide" || sub == "headtree_show") {
        const bool hide = (sub == "headtree_hide");
        for (UObject* ai : ue::FindAllOf("BPC_BossAI_C")) {
            if (!Live(ai)) continue;
            UObject* owner = ue::GetOuter(ai);
            if (!Live(owner)) continue;
            ue::SetBool(ai, "bIsAggroed", true);
            if (UFunction* fn = ue::FindFunction(owner, "SetActorHiddenInGame")) {
                ue::Params p(fn);
                p.Set<bool>("bNewHidden", hide);
                ue::Call(owner, fn, p.data());
            }
            net::Log("partbtest %s: boss=%s bHidden=%d", sub.c_str(), net::Tail(owner).c_str(),
                     ue::GetBool(owner, "bHidden") ? 1 : 0);
            return true;
        }
        net::Log("partbtest %s: no live BPC_BossAI_C", sub.c_str());
        return true;
    }

    if (sub == "tomb") {
        UObject* pawn = net::Pawn();
        const Vec3 me = Live(pawn) ? net::Loc(pawn) : Vec3{};
        UObject* best = nullptr;
        double bestD = 1e30;
        for (UObject* s : ue::FindAllOf("BP_LevelInstanceSelector_C")) {
            if (!Live(s)) continue;
            double d = Dist(me, net::Loc(s));
            if (d < bestD) { bestD = d; best = s; }
        }
        if (!Live(best)) { net::Log("partbtest tomb: no BP_LevelInstanceSelector_C"); return true; }
        const char* evPath = "/Game/Sparta/Core/World/Levels/Events/Event_TombLayout_01_Event_01_VampireCrypt.Event_TombLayout_01_Event_01_VampireCrypt";
        UObject* ev = net::Find(evPath, true);
        if (!Live(ev)) { net::Log("partbtest tomb: failed to load %s", evPath); return true; }
        bool ok = false;
        if (UFunction* fn = ue::FindFunction(best, "LoadLevel")) {
            ue::Params p(fn);
            p.Set<UObject*>("SelectedEvent", ev);
            ok = ue::Call(best, fn, p.data());
        }
        UObject* lastEv = nullptr;
        ue::Get<UObject*>(best, "LastEventLoaded", lastEv);
        if (!Live(lastEv)) ue::Set<UObject*>(best, "LastEventLoaded", ev);
        if (!ue::GetBool(best, "bIsLevelLoaded")) ue::SetBool(best, "bIsLevelLoaded", true);
        net::Log("partbtest tomb: LoadLevel(%s) on %s (d=%.0f) ok=%d loaded=%d lastEv=%d",
                 evPath, net::Tail(best).c_str(), bestD, ok ? 1 : 0,
                 ue::GetBool(best, "bIsLevelLoaded") ? 1 : 0, Live(lastEv) ? 1 : 0);
        return true;
    }

    if (sub == "ovum_reset") {
        int n = 0;
        for (UObject* o : ue::FindAllOf("BPSO_Ovum_C")) {
            if (!Live(o)) continue;
            std::string fn = net::FullName(o);
            if (fn.find("PersistentLevel.") == std::string::npos) continue;
            ue::SetBool(o, "OvumCollected", false);
            net::Log("partbtest ovum_reset: set OvumCollected=false on %s", fn.c_str());
            ++n;
            break;
        }
        if (n == 0) net::Log("partbtest ovum_reset: 0 PersistentLevel BPSO_Ovum_C");
        return true;
    }

    if (sub == "ovum") {
        int inv = ovumInvCount();
        for (UObject* o : ue::FindAllOf("BPSO_Ovum_C")) {
            if (!Live(o)) continue;
            std::string fn = net::FullName(o);
            if (fn.find("PersistentLevel.") == std::string::npos) continue;
            bool col = ue::GetBool(o, "OvumCollected");
            if (col) continue;
            ue::SetBool(o, "OvumCollected", true);
            net::Log("partbtest ovum: flipped OvumCollected=true on %s (localInv=%d)", fn.c_str(), inv);
            return true;
        }
        net::Log("partbtest ovum: no uncollected PersistentLevel BPSO_Ovum_C found (localInv=%d)", inv);
        return true;
    }

    if (sub == "finalboss") {
        for (UObject* f : ue::FindAllOf("BPSO_FC_FinalBossManager_C")) {
            if (!Live(f)) continue;
            std::string fn = net::FullName(f);
            if (fn.find("PersistentLevel.") == std::string::npos) continue;
            int32_t cur = 0;
            ue::Get<int32_t>(f, "ClensedCores", cur);
            ue::Set<int32_t>(f, "ClensedCores", cur + 1);
            net::Log("partbtest finalboss: ClensedCores %d->%d on %s", (int)cur, (int)(cur + 1),
                     fn.c_str());
            return true;
        }
        net::Log("partbtest finalboss: 0 PersistentLevel BPSO_FC_FinalBossManager_C live");
        return true;
    }

    if (sub == "finalboss_status") {
        int cIdx = 0;
        for (UObject* c : ue::FindAllOf("BPSO_FC_CorruptionCore_C")) {
            if (!Live(c)) continue;
            net::Log("partbtest fb_status: core[%d] Cleansed=%d (%s)", cIdx++,
                     ue::GetBool(c, "Cleansed") ? 1 : 0, net::Tail(c).c_str());
        }
        for (UObject* f : ue::FindAllOf("BPSO_FC_FinalBossManager_C")) {
            if (!Live(f)) continue;
            int32_t cc = 0, tot = 0;
            ue::Get<int32_t>(f, "ClensedCores", cc);
            ue::Get<int32_t>(f, "TotalCoresNeeded", tot);
            net::Log("partbtest fb_status: fbm ClensedCores=%d/%d AllCleansed=%d EndStranding=%d (%s)",
                     (int)cc, (int)tot,
                     ue::GetBool(f, "AllCorruptionCoresClensed") ? 1 : 0,
                     ue::GetBool(f, "EndStrandingCompleted") ? 1 : 0,
                     net::Tail(f).c_str());
        }
        for (UObject* tr : ue::FindAllOf("BPSO_FC_TarRoots_C")) {
            if (!Live(tr)) continue;
            net::Log("partbtest fb_status: tarroots T1=%d T2=%d T3=%d Center=%d",
                     ue::GetBool(tr, "T1Cleansed") ? 1 : 0,
                     ue::GetBool(tr, "T2Cleansed") ? 1 : 0,
                     ue::GetBool(tr, "T3Clensed") ? 1 : 0,
                     ue::GetBool(tr, "CenterClensed") ? 1 : 0);
        }
        int fbCount = 0;
        for (UObject* fb : ue::FindAllOf("BP_FinalBoss_C")) {
            if (!Live(fb)) continue;
            bool dead = false;
            const double hp = combat::HealthNorm(fb, &dead);
            const Vec3 p = net::Loc(fb);
            net::Log("partbtest fb_status: BP_FinalBoss_C[%d] %s hp=%.3f dead=%d at (%.0f %.0f %.0f)",
                     fbCount++, net::Tail(fb).c_str(), hp, dead ? 1 : 0, p.X, p.Y, p.Z);
        }
        if (fbCount == 0) net::Log("partbtest fb_status: 0 BP_FinalBoss_C live");
        return true;
    }

    if (sub == "cleanse_cores") {
        int nCores = 0;
        for (UObject* core : ue::FindAllOf("BP_FC_CorruptionCore_C")) {
            if (!Live(core)) continue;
            uint8_t id = 0;
            ue::Get<uint8_t>(core, "FinalCoreIndetifier", id);
            bool okTrig = false;
            if (UFunction* fn = ue::FindFunction(core, "TriggerClense")) {
                ue::Params p(fn);
                okTrig = ue::Call(core, fn, p.data());
            }
            UObject* so = nullptr;
            if (ue::Get<UObject*>(core, "As_BPSO_FC_Corruption_Core", so) && Live(so)) {
                ue::SetBool(so, "Cleansed", true);
            }
            net::Log("partbtest cleanse_cores: core[%d] id=%d TriggerClense=%d soCleansed=%d (%s)",
                     nCores++, (int)id, okTrig ? 1 : 0,
                     (Live(so) && ue::GetBool(so, "Cleansed")) ? 1 : 0,
                     net::Tail(core).c_str());
        }
        for (UObject* so : ue::FindAllOf("BPSO_FC_CorruptionCore_C")) {
            if (!Live(so)) continue;
            ue::SetBool(so, "Cleansed", true);
        }
        for (UObject* tr : ue::FindAllOf("BPSO_FC_TarRoots_C")) {
            if (!Live(tr)) continue;
            ue::SetBool(tr, "T1Cleansed", true);
            ue::SetBool(tr, "T2Cleansed", true);
            ue::SetBool(tr, "T3Clensed", true);
            ue::SetBool(tr, "CenterClensed", true);
        }
        for (UObject* fbm : ue::FindAllOf("BP_LevelScript_FinalBossManager_C")) {
            if (!Live(fbm)) continue;
            UObject* so = nullptr;
            if (ue::Get<UObject*>(fbm, "As_BPSO_FC_Final_Boss_Manager", so) && Live(so)) {
                ue::Set<int32_t>(so, "ClensedCores", 3);
                ue::SetBool(so, "AllCorruptionCoresClensed", true);
            }
            bool okFinal = false, okSave = false, okDestroy = false;
            if (UFunction* fn = ue::FindFunction(fbm, "FinalCoreCollected")) {
                ue::Params p(fn);
                okFinal = ue::Call(fbm, fn, p.data());
            }
            if (UFunction* fn = ue::FindFunction(fbm, "DestroyAllCorruption")) {
                ue::Params p(fn);
                okDestroy = ue::Call(fbm, fn, p.data());
            }
            if (UFunction* fn = ue::FindFunction(fbm, "SaveStateHandler")) {
                ue::Params p(fn);
                okSave = ue::Call(fbm, fn, p.data());
            }
            net::Log("partbtest cleanse_cores: fbm FinalCoreCollected=%d DestroyAllCorruption=%d SaveStateHandler=%d",
                     okFinal ? 1 : 0, okDestroy ? 1 : 0, okSave ? 1 : 0);
        }
        return true;
    }

    if (sub == "bosslive_scan" || sub.rfind("bosslive_tp ", 0) == 0 ||
        sub.rfind("bosslive_flip ", 0) == 0) {
        struct BossLiveTarget {
            const char* tag;
            const char* bpso;
            const char* field;
        };
        static const BossLiveTarget kTargets[] = {
            {"bossgate",   "BPSO_BossGate_C",             "Unlocked"},
            {"targate",    "BPSO_TarGate_C",              "GateClensed"},
            {"beacon",     "BPSO_LandingArea_Boss_C",     "BeaconRisen?"},
            {"evilstatue", "BPSO_EvilStatue_C",           "Cleansed"},
            {"grishacage", "BPSO_GrishaCage_C",           "CageOpened"},
            {"shepherd",   "BPSO_ShepherdSheepGate_C",    "GateOpened"},
            {"chalice",    "BPSO_SlayerDungeonChalice_C", "SealBroken"},
            {"gate",       "BPSO_Gate_C",                 "GateOpened"},
        };
        auto getOwner = [](UObject* so) -> UObject* {
            if (!Live(so)) return nullptr;
            UFunction* fn = ue::FindFunction(so, "GetOwningActor");
            if (!fn) return nullptr;
            ue::Params p(fn);
            if (!ue::Call(so, fn, p.data())) return nullptr;
            UObject* a = p.Get<UObject*>("ReturnValue");
            return Live(a) ? a : nullptr;
        };

        if (sub == "bosslive_scan") {
            const Vec3 me = Live(net::Pawn()) ? net::Loc(net::Pawn()) : Vec3{};
            for (const auto& t : kTargets) {
                int total = 0, nFalse = 0;
                for (UObject* so : ue::FindAllOf(t.bpso)) {
                    if (!Live(so)) continue;
                    UObject* ow = getOwner(so);
                    if (!ow) continue;
                    total++;
                    const bool val = ue::GetBool(so, t.field);
                    if (!val) {
                        nFalse++;
                        if (nFalse <= 4) {
                            const Vec3 loc = net::Loc(ow);
                            const double dist = std::sqrt((loc.X - me.X) * (loc.X - me.X) +
                                                          (loc.Y - me.Y) * (loc.Y - me.Y) +
                                                          (loc.Z - me.Z) * (loc.Z - me.Z));
                            net::Log("partbtest bosslive_scan: [%s] %s (%s) %s=0 at (%.0f %.0f %.0f) dist=%.0f",
                                     t.tag, ue::GetClassName(ow).c_str(), net::Tail(ow).c_str(),
                                     t.field, loc.X, loc.Y, loc.Z, dist);
                        }
                    }
                }
                net::Log("partbtest bosslive_scan: summary [%s] total=%d false=%d", t.tag, total, nFalse);
            }
            return true;
        }

        const bool isTp = (sub.rfind("bosslive_tp ", 0) == 0);
        const std::string wantTag = sub.substr(isTp ? 12 : 14);
        const BossLiveTarget* sel = nullptr;
        for (const auto& t : kTargets) {
            if (wantTag == t.tag) { sel = &t; break; }
        }
        if (!sel) {
            net::Log("partbtest bosslive: unknown tag '%s'", wantTag.c_str());
            return true;
        }

        const Vec3 me = Live(net::Pawn()) ? net::Loc(net::Pawn()) : Vec3{};
        UObject* bestSo = nullptr;
        UObject* bestOw = nullptr;
        double bestDist = 1e18;
        for (UObject* so : ue::FindAllOf(sel->bpso)) {
            if (!Live(so)) continue;
            if (ue::GetBool(so, sel->field)) continue;
            UObject* ow = getOwner(so);
            if (!ow) continue;
            const Vec3 loc = net::Loc(ow);
            const double d = std::sqrt((loc.X - me.X) * (loc.X - me.X) +
                                       (loc.Y - me.Y) * (loc.Y - me.Y) +
                                       (loc.Z - me.Z) * (loc.Z - me.Z));
            if (d < bestDist) {
                bestDist = d;
                bestSo = so;
                bestOw = ow;
            }
        }
        if (!bestSo || !bestOw) {
            net::Log("partbtest bosslive: no false [%s] found", sel->tag);
            return true;
        }
        const Vec3 loc = net::Loc(bestOw);
        if (isTp) {
            UObject* pawn = net::Pawn();
            if (Live(pawn)) {
                // Place player 500 uu back on -X (or slight offset for guest) and face the actor
                Vec3 dst = {loc.X - 500.0, loc.Y + (state().local.role == "host" ? -90.0 : 90.0), loc.Z + 120.0};
                if (UFunction* fnTp = ue::FindFunction(pawn, "K2_SetActorLocation")) {
                    ue::Params p(fnTp);
                    p.Set<Vec3>("NewLocation", dst);
                    p.Set<bool>("bSweep", false);
                    p.Set<bool>("bTeleport", true);
                    ue::Call(pawn, fnTp, p.data());
                }
                const double dx = loc.X - dst.X, dy = loc.Y - dst.Y, dz = (loc.Z + 80.0) - dst.Z;
                const double yaw = std::atan2(dy, dx) * (180.0 / 3.14159265358979323846);
                const double horiz = std::sqrt(dx * dx + dy * dy);
                const double pitch = std::atan2(dz, horiz) * (180.0 / 3.14159265358979323846);
                UObject* pc = net::PC();
                if (Live(pc)) {
                    if (UFunction* fnRot = ue::FindFunction(pc, "SetControlRotation")) {
                        struct Rot3 { double Pitch, Yaw, Roll; };
                        ue::Params p(fnRot);
                        p.Set<Rot3>("NewRotation", Rot3{pitch, yaw, 0.0});
                        ue::Call(pc, fnRot, p.data());
                    }
                }
            }
            net::Log("partbtest bosslive_tp [%s]: %s (%s) at (%.0f %.0f %.0f)",
                     sel->tag, ue::GetClassName(bestOw).c_str(), net::Tail(bestOw).c_str(),
                     loc.X, loc.Y, loc.Z);
            return true;
        }

        // bosslive_flip: flip save bool + trigger local visual on Host A (mimicking real unlock/cleanse)
        if (!ue::SetBool(bestSo, sel->field, true) && wantTag == "beacon") {
            const uint8_t one = 1;
            ue::WriteMem(reinterpret_cast<uint8_t*>(bestSo) + 0x00B8, &one, 1);
        }
        if (wantTag == "bossgate") {
            if (UFunction* f = ue::FindFunction(bestOw, "UpdateVisuals")) { ue::Params p(f); p.Set<bool>("Unlocked", true); ue::Call(bestOw, f, p.data()); }
            if (UFunction* f = ue::FindFunction(bestOw, "UpdateCollisions")) { ue::Params p(f); p.Set<bool>("Unlocked", true); ue::Call(bestOw, f, p.data()); }
            if (UFunction* f = ue::FindFunction(bestOw, "ClearCorruption")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
            if (UFunction* f = ue::FindFunction(bestOw, "CleanseTarGates")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "targate") {
            if (UFunction* f = ue::FindFunction(bestOw, "CleanseCorruptionActor")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "beacon") {
            if (UFunction* f = ue::FindFunction(bestOw, "InitRisenBeacon")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
            if (UFunction* f = ue::FindFunction(bestOw, "UpdateState")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "evilstatue") {
            if (UFunction* f = ue::FindFunction(bestOw, "CleansedBeginPlayCleanup")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "grishacage") {
            if (UFunction* f = ue::FindFunction(bestOw, "HandleCageOpen__Load_")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "shepherd") {
            if (UFunction* f = ue::FindFunction(bestOw, "StartDoorOpen")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "chalice") {
            if (UFunction* f = ue::FindFunction(bestOw, "ClearChains")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
            if (UFunction* f = ue::FindFunction(bestOw, "UnlockChalice")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        } else if (wantTag == "gate") {
            if (UFunction* f = ue::FindFunction(bestOw, "MoveLiftUP")) { ue::Params p(f); ue::Call(bestOw, f, p.data()); }
        }
        net::Log("partbtest bosslive_flip [%s]: flipped %s.%s=1 on %s (%s)",
                 sel->tag, sel->bpso, sel->field, ue::GetClassName(bestOw).c_str(), net::Tail(bestOw).c_str());
        return true;
    }

    if (sub == "quest13") {
        UObject* ql = ue::FindFirstOf("BPC_QuestLogComponent_C");
        if (!Live(ql)) { net::Log("partbtest quest13: no BPC_QuestLogComponent_C"); return true; }
        // 1. Egon BlisterBoiDonations
        int32_t curDon = 0;
        ue::Get<int32_t>(ql, "BlisterBoiDonations", curDon);
        ue::Set<int32_t>(ql, "BlisterBoiDonations", curDon + 250);
        // 2. NPC Relationships across core quest NPCs
        ue::MapInsertStrInt(ql, "NPCRelationships", "Gorf", 3);
        ue::MapInsertStrInt(ql, "NPCRelationships", "Vlas", 2);
        ue::MapInsertStrInt(ql, "NPCRelationships", "Thestus", 2);
        ue::MapInsertStrInt(ql, "NPCRelationships", "Sester Genessa", 4);
        // 3. Extra quest maps (ImmortalBrigSpoils & WormfishGold)
        ue::MapInsertStrInt(ql, "ImmortalBrigSpoils", "RIG_BRIG", 7);
        ue::MapInsertStrInt(ql, "WormfishGold", "RIG_WORM", 42);
        net::Log("partbtest quest13: set BlisterBoiDonations=%d, rel(Gorf=3,Vlas=2,Thestus=2,Genessa=4), brig=7, worm=42",
                 (int)(curDon + 250));
        return true;
    }

    if (sub == "mb" || sub == "mb_grant") {
        UObject* im = FindItemManager();
        UObject* ftCls = net::Find("/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C", true);
        int stacks = -1;
        if (Live(im) && Live(ftCls)) {
            if (sub == "mb_grant") {
                if (UFunction* fn = ue::FindFunction(im, "AddItemByClass")) {
                    ue::Params p(fn);
                    p.Set<UObject*>("ItemDef", ftCls);
                    p.Set<int32_t>("StackCount", 1);
                    ue::Call(im, fn, p.data());
                }
                ApplyGEByPath(net::Pawn(), "/Game/Sparta/Core/Player/Upgrades/Effects/GE_Unlock_FastTravel.GE_Unlock_FastTravel_C");
            }
            if (UFunction* fn = ue::FindFunction(im, "GetItemStacksByClass")) {
                ue::Params p(fn);
                p.Set<UObject*>("ItemDef", ftCls);
                if (ue::Call(im, fn, p.data())) stacks = p.Get<int32_t>("ReturnValue");
            }
        }
        net::Log("partbtest %s: ID_FastTravel_C stacks=%d g_mbUnlocked=%d g_mbSynced=%d",
                 sub.c_str(), stacks, g_mbUnlocked, g_mbSynced);
        return true;
    }

    if (sub == "ufp" || sub == "ufp_open") {
        UObject* hec = ue::FindFirstOf("BPC_HubEventComponent_C");
        int32_t bc = -1;
        if (Live(hec)) {
            if (sub == "ufp_open") {
                ue::Set<int32_t>(hec, "OvumStairsEventBroadcasted", 1);
                for (UObject* st : ue::FindAllOf("BP_FinalLvlStaircase_C")) {
                    if (!Live(st)) continue;
                    if (UFunction* fn = ue::FindFunction(st, "OpenStaircase")) { ue::Params p(fn); ue::Call(st, fn, p.data()); }
                    if (UFunction* fn = ue::FindFunction(st, "DisableCollision")) { ue::Params p(fn); ue::Call(st, fn, p.data()); }
                }
            }
            ue::Get<int32_t>(hec, "OvumStairsEventBroadcasted", bc);
        }
        net::Log("partbtest %s: OvumStairsEventBroadcasted=%d g_ufpOpen=%d g_ufpSynced=%d stairs=%d",
                 sub.c_str(), (int)bc, g_ufpOpen, g_ufpSynced, (int)ue::FindAllOf("BP_FinalLvlStaircase_C").size());
        return true;
    }

    if (sub == "harden_on" || sub == "harden_off") {
        const bool on = (sub == "harden_on");
        g_hardenLab = on;
        for (UObject* ga : ue::FindAllOf("GA_Harden_Original_C")) {
            if (!Live(ga)) continue;
            ue::Set<bool>(ga, "bInStoneForm", on);
        }
        g_ablName = on ? "Seal.Harden" : "";
        g_ablActive = on ? 1 : 0;
        ++g_ablSeq;
        UObject* pawn = net::Pawn();
        if (Live(pawn)) {
            UObject* mesh = nullptr;
            if (ue::Get<UObject*>(pawn, "Mesh", mesh) && Live(mesh)) {
                if (UFunction* fn = ue::FindFunction(mesh, "SetPlayRate")) {
                    ue::Params p(fn);
                    p.Set<float>("Rate", on ? 0.0f : 1.0f);
                    ue::Call(mesh, fn, p.data());
                }
            }
        }
        net::Log("partbtest %s: g_ablName=%s g_ablActive=%d g_ablSeq=%d",
                 sub.c_str(), g_ablName.c_str(), g_ablActive, g_ablSeq);
        return true;
    }

    if (sub == "map" || sub == "map_reveal") {
        int total = 0, vis = 0, rev = 0, comp = 0;
        UObject* unrev = nullptr;
        for (UObject* mo : ue::FindAllOf("BPSO_WordMapObjective_C")) {
            if (!Live(mo)) continue;
            ++total;
            bool v = ue::GetBool(mo, "Visible");
            bool r = ue::GetBool(mo, "Revealed");
            bool c = ue::GetBool(mo, "Completed");
            if (v) ++vis;
            if (r) ++rev;
            if (c) ++comp;
            if (!r && !unrev) unrev = mo;
        }
        if (sub == "map_reveal" && Live(unrev)) {
            ue::Set<bool>(unrev, "Visible", true);
            ue::Set<bool>(unrev, "Revealed", true);
            ue::Set<bool>(unrev, "Completed", true);
            UObject* compObj = ue::GetOuter(unrev);
            if (Live(compObj)) {
                if (UFunction* fn = ue::FindFunction(compObj, "RevealObjective")) { ue::Params p(fn); ue::Call(compObj, fn, p.data()); }
                if (UFunction* fn = ue::FindFunction(compObj, "CompleteObjective")) { ue::Params p(fn); ue::Call(compObj, fn, p.data()); }
            }
            net::Log("partbtest map_reveal: flipped %s -> Visible=1 Revealed=1 Completed=1", net::Tail(unrev).c_str());
        } else {
            net::Log("partbtest map: total=%d vis=%d rev=%d comp=%d", total, vis, rev, comp);
        }
        return true;
    }

    if (sub == "shop" || sub == "shop_buy") {
        int nShops = 0, nStolen = 0, nWithSave = 0;
        UObject* firstShop = nullptr;   // first handler that HAS save data (others cannot take UpdateSaveData)
        for (UObject* s : ue::FindAllOf("BP_ShopHandlerBase_C")) {
            if (!Live(s)) continue;
            ++nShops;
            UObject* sd = nullptr;
            if (UFunction* fnGet = ue::FindFunction(s, "GetShopSaveData")) {
                ue::Params p(fnGet);
                if (ue::Call(s, fnGet, p.data())) sd = p.Get<UObject*>("ReturnValue");
            }
            if (Live(sd)) {
                ++nWithSave;
                if (!firstShop) firstShop = s;
            }
        }
        for (UObject* sd : ue::FindAllOf("BPSO_ShopData_C")) {
            if (Live(sd) && ue::GetBool(sd, "StolenItems")) ++nStolen;
        }
        if (sub == "shop_buy" && Live(firstShop)) {
            UObject* sd = nullptr;
            if (UFunction* fnGet = ue::FindFunction(firstShop, "GetShopSaveData")) {
                ue::Params p(fnGet);
                if (ue::Call(firstShop, fnGet, p.data())) sd = p.Get<UObject*>("ReturnValue");
            }
            UFunction* fnUpd = ue::FindFunction(firstShop, "UpdateSaveData");
            int fill = -1, call = -1;
            if (Live(sd) && fnUpd) {
                // Trigger a real UpdateSaveData call so the hook fires & syncs to peer
                ue::Params p(fnUpd);
                p.Set<UObject*>("SaveObject", sd);
                fill = FillShopTrade(p, "/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C", 1) ? 1 : 0;
                if (fill) call = ue::Call(firstShop, fnUpd, p.data()) ? 1 : 0;
                ue::Set<bool>(sd, "StolenItems", true);
            }
            net::Log("partbtest shop_buy: shop=%s sd=%d fn=%d fill=%d call=%d tx=%d",
                     net::Tail(firstShop).c_str(), Live(sd) ? 1 : 0, fnUpd ? 1 : 0, fill, call, g_shopTx);
        } else {
            net::Log("partbtest shop: handlers=%d withSave=%d first=%s stolen=%d tx=%d rx=%d", nShops, nWithSave,
                     Live(firstShop) ? net::Tail(firstShop).c_str() : "-", nStolen, g_shopTx, g_shopRx);
        }
        return true;
    }

    if (sub.rfind("eab ", 0) == 0 || sub == "eab") {
        std::string arg = sub.size() > 4 ? sub.substr(4) : "status";
        UObject* nearest = nullptr;
        double bestD = 1e18;
        UObject* pawn = net::Pawn();
        const Vec3 myLoc = Live(pawn) ? net::Loc(pawn) : Vec3{0, 0, 0};
        for (const NpcEntry& e : state().combat.npcLast) {
            if (!Live(e.actor)) continue;
            const double d = std::sqrt((e.pos.X - myLoc.X) * (e.pos.X - myLoc.X) +
                                       (e.pos.Y - myLoc.Y) * (e.pos.Y - myLoc.Y));
            if (d < bestD) { bestD = d; nearest = e.actor; }
        }
        if (!Live(nearest)) {
            for (UObject* a : ue::FindAllOf("BP_AICharacter_C")) {
                if (!Live(a)) continue;
                bool dead = false;
                combat::HealthNorm(a, &dead);
                if (dead) continue;
                const Vec3 p = net::Loc(a);
                const double d = std::sqrt((p.X - myLoc.X) * (p.X - myLoc.X) +
                                           (p.Y - myLoc.Y) * (p.Y - myLoc.Y));
                if (d < bestD && d < 8000.0) { bestD = d; nearest = a; }
            }
        }
        if (arg == "clear") {
            for (const EabState& s : g_eabLabOverride) {
                if (UObject* a = FindEnemyByTail(s.tail)) {
                    if (s.kind == 1 || s.kind == 2 || s.kind == 3) SetEnemyTimeDilation(a, 1.0f);
                    else if (s.kind == 4) SetEnemyPostureBreak(a, false);
                }
            }
            g_eabLabOverride.clear();
            net::Log("partbtest eab clear: restored");
        } else if (Live(nearest)) {
            const std::string t = net::Tail(nearest);
            if (arg == "timestop") {
                SetEnemyTimeDilation(nearest, 0.001f);
                g_eabLabOverride.push_back(EabState{t, 1, 1});
                net::Log("partbtest eab timestop on %s", t.c_str());
            } else if (arg == "stun") {
                SetEnemyTimeDilation(nearest, 0.001f);
                g_eabLabOverride.push_back(EabState{t, 2, 1});
                net::Log("partbtest eab stun on %s", t.c_str());
            } else if (arg == "stasis") {
                SetEnemyTimeDilation(nearest, 0.25f);
                g_eabLabOverride.push_back(EabState{t, 3, 25});
                net::Log("partbtest eab stasis on %s", t.c_str());
            } else if (arg == "posture") {
                SetEnemyPostureBreak(nearest, true);
                g_eabLabOverride.push_back(EabState{t, 4, 1});
                net::Log("partbtest eab posture on %s", t.c_str());
            } else if (arg == "mark") {
                ApplyGEByPath(nearest, "/Game/Sparta/Core/Effects/StatusEffects/Fragile/GE_Fragile.GE_Fragile_C");
                EnqueueEabEvent(nearest, 11, 1);
                net::Log("partbtest eab mark(Fragile) on %s", t.c_str());
            } else {
                float td = 1.0f;
                ue::Get<float>(nearest, "CustomTimeDilation", td);
                net::Log("partbtest eab status: nearest=%s td=%.3f synced=%d ev=%d/%d pst=%d",
                         t.c_str(), td, g_eabStateSynced, g_eabEvTx, g_eabEvRx, g_postureSynced);
            }
        } else {
            net::Log("partbtest eab: no nearby enemy (synced=%d ev=%d/%d pst=%d)",
                     g_eabStateSynced, g_eabEvTx, g_eabEvRx, g_postureSynced);
        }
        return true;
    }

    // Disconnect drill: ignore the peer's lines for N seconds, exactly as if the
    // link dropped (the eab watchdog must restore frozen enemies within ~3 s).
    if (sub.rfind("peer_mute", 0) == 0) {
        double secs = 6.0;
        if (sub.size() > 9) secs = std::atof(sub.c_str() + 9);
        if (!(secs > 0.0)) secs = 6.0;
        g_labMuteUntil = Mono() + secs;
        net::Log("partbtest peer_mute: dropping peer lines for %.1f s (applied eab=%d)",
                 secs, (int)g_peerEabApplied.size());
        return true;
    }
    // Mether's Breath re-grant drill: forget the local flags (what Reset() does on
    // a level load) and run the peer grant path; stacks must not grow when owned.
    if (sub == "mb_apply") {
        auto stacksNow = []() -> int {
            UObject* im = FindItemManager();
            UObject* ftCls = net::Find("/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C", true);
            if (!Live(im) || !Live(ftCls)) return -1;
            UFunction* fn = ue::FindFunction(im, "GetItemStacksByClass");
            if (!fn) return -1;
            ue::Params p(fn);
            p.Set<UObject*>("ItemDef", ftCls);
            return ue::Call(im, fn, p.data()) ? p.Get<int32_t>("ReturnValue") : -1;
        };
        const int before = stacksNow();
        g_mbUnlocked = 0;
        g_mbGranted = 0;
        ApplyPeerMethersBreath(1);
        const int after = stacksNow();
        net::Log("partbtest mb_apply: stacks %d -> %d (unlocked=%d granted=%d) %s",
                 before, after, g_mbUnlocked, g_mbGranted,
                 (before > 0 && after == before) ? "PASS no re-grant" :
                 (before == 0 && after == 1) ? "PASS granted once" : "CHECK");
        return true;
    }
    // World-reset drill for the portal sampler: run beacon_scale::Reset() as a
    // world change does; a following far `tp` must NOT be sent as a portal.
    if (sub.rfind("portal_reset", 0) == 0) {
        beacon_scale::Reset();
        double x = 0, y = 0, z = 0;
        const bool tp = std::sscanf(sub.c_str() + 12, "%lf %lf %lf", &x, &y, &z) == 3;
        UObject* pawn = net::Pawn();
        if (tp && Live(pawn)) puppet::StartTp(pawn, x, y, z);
        net::Log("partbtest portal_reset: beacon_scale::Reset() done (jump baseline cleared)%s",
                 tp ? ", teleporting in the same tick" : "");
        return true;
    }
    // Pending-queue drill.  `shop_inject missing`: a peer purchase for a shop
    // this side does not have must be QUEUED (the old code consumed the seq and
    // dropped it).  `shop_inject`: a purchase that was queued for a shop that
    // is now loaded must be applied by the 1 Hz flush in Tick2.
    if (sub == "shop_inject" || sub == "shop_inject missing") {
        const bool missing = (sub == "shop_inject missing");
        std::string tail = "BP_ShopHandler_Lab_C_missing";
        if (!missing) {
            tail.clear();
            for (UObject* s : ue::FindAllOf("BP_ShopHandlerBase_C")) {
                if (!Live(s)) continue;
                UObject* sd = nullptr;
                if (UFunction* fnGet = ue::FindFunction(s, "GetShopSaveData")) {
                    ue::Params p(fnGet);
                    if (ue::Call(s, fnGet, p.data())) sd = p.Get<UObject*>("ReturnValue");
                }
                if (Live(sd)) { tail = net::Tail(s); break; }
            }
            if (tail.empty()) {
                net::Log("partbtest shop_inject: no shop handler with save data here");
                return true;
            }
        }
        const std::string item = "/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C";
        if (missing) {
            ApplyPeerShopEvent(g_lastRxShopSeq + 1, tail, item, 1);   // real receive path
        } else {
            PendingShop ev;                                            // as if queued earlier
            ev.seq = g_lastRxShopSeq + 1;
            g_lastRxShopSeq = ev.seq;
            ev.shopTail = tail;
            ev.itemPath = item;
            ev.qty = 1;
            g_shopPending.push_back(ev);
            g_shopPendingTryAt = 0.0;
        }
        net::Log("partbtest shop_inject%s: seq %d shop=%s -> %d pending", missing ? " missing" : "",
                 g_lastRxShopSeq, tail.c_str(), (int)g_shopPending.size());
        return true;
    }
    if (sub == "shop_pending") {
        net::Log("partbtest shop_pending: %d pending, rx=%d tx=%d lastRxSeq=%d",
                 (int)g_shopPending.size(), g_shopRx, g_shopTx, g_lastRxShopSeq);
        return true;
    }

    net::Log("partbtest: unknown subcmd '%s'", sub.c_str());
    return true;
}

}  // namespace partb
}  // namespace coop
