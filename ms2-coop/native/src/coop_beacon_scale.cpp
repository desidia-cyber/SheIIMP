// coop_beacon_scale.cpp -- [R10-BEACON] Campfire/Beacon co-op sync, Cutscene
// replay + skip voting, and Co-op Difficulty Scaling (Enemy HP% + TicketSubsystem).
//
// Wire sections:
//   ,"bc":[seq,"beaconTail",state,flags]     (state: 0=none, 1=resting, 2=cleansed, 3=fasttravel)
//   ,"cin":[seq,"cineTail",active,skipVote]  (BP_CinematicPlayer_C sync + skip vote)
// Kill switch: BEACON_SCALE_OFF.txt (Toggles::beaconScale, default ON).

#include "ms2_ue.h"
#include "coop_state.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace coop {
namespace beacon_scale {

namespace {

using ue::UObject;
using ue::UFunction;

constexpr double kCoopHpScale = 1.50; // 150% enemy HP in co-op (restored to 100% when solo)

bool Live(UObject* o) { return o != nullptr && ue::IsValid(o); }

// --- Beacon state ---
int g_bcSeq = 0;
std::string g_bcTail;
int g_bcState = 0; // 0=idle, 1=resting, 2=cleansed, 3=fasttravel
int g_lastPeerBcSeq = 0;
int g_bcCleansedSynced = 0;
int g_bcFollowCount = 0;
Vec3 g_prevPawnLoc;
bool g_hasPrevPawnLoc = false;
// The pawn the previous sample was taken from.  A different pawn (level load,
// save load, respawn) restarts the jump baseline instead of reading the change
// of map as a portal / fast-travel jump that would teleport the partner.
ue::ObjRef g_prevPawn;

// --- Cutscene state ---
int g_cinSeq = 0;
std::string g_cinTail;
int g_cinActive = 0;
int g_cinSkipVote = 0;
int g_lastPeerCinSeq = 0;
int g_cinReplayed = 0;
int g_cinSkipped = 0;
// [R10-SKIPVOTE] a skip vote is the player PRESSING skip (WBP_SkipInput.bIsPressed), latched
// for the rest of that cinematic -- never the prompt merely being visible.  The prompt is
// visible from the first frame on both clients, so the old rule skipped every shared
// cinematic at once (rig 2026-11-27: CIN_DwarfBoss_01 skipped at t=0, the boss intro broke).
// coop\SKIPVOTE_OFF.txt: no co-op skip vote at all (each player's own skip stays local).
std::string g_cinVoteTail;      // the cinematic our latched vote belongs to
int g_peerCinActive = 0;        // the peer's last "cin" (re-checked every tick, not only on receipt)
int g_peerCinSkip = 0;
std::string g_peerCinTail;
std::string g_cinSkippedTail;   // skip only once per cinematic
int g_skipVoteOff = -1;

// --- Difficulty scaling state ---
struct ScaledEnemy {
    double origMaxHp = 0.0;
    bool   scaled = false;
};
std::unordered_map<UObject*, ScaledEnemy> g_scaled;
bool g_ticketsBoosted = false;
int  g_scaledCount = 0;

std::string EscapeStr(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '"' || c == '\\' || (unsigned char)c < 0x20) continue;
        out.push_back(c);
    }
    return out;
}

UObject* FindBeaconByTail(const std::string& tail) {
    if (tail.empty()) return nullptr;
    for (UObject* b : ue::FindAllOf("BP_LandingAreaBase_C")) {
        if (Live(b) && net::Tail(b) == tail) return b;
    }
    return nullptr;
}

UObject* FindCinematicByTail(const std::string& tail) {
    if (tail.empty()) return nullptr;
    for (UObject* c : ue::FindAllOf("BP_CinematicPlayer_C")) {
        if (Live(c) && net::Tail(c) == tail) return c;
    }
    return nullptr;
}

// [R11-FT] A long jump is a fast travel only when it is not a death respawn.  Rig
// 2026-11-30: the host died next to a lift, the co-op respawn put it on a checkpoint
// 4 km away, and the old rule (any >2500 uu jump landing near a beacon) pulled the
// guest there too.  The game's own fast-travel ability notify (GA_Traversal_FastTravel*
// .OnFastTravelNotify) is hooked as the positive signal and logged.
double g_ftNotifyAt = -1.0e9;
double g_lastDeathSeenAt = -1.0e9;
unsigned g_lastDeathSerial = 0;
bool g_ftHooked = false;

// [R16-PORTAL] Bone portals (BP_STH_Entrance_Gate_C / GA_Traversal_BoneGate_Far_C),
// STH dungeon/well teleports, end-of-dungeon teleporters, and one-way drops/dives.
// Whenever a player completes a non-death portal/teleport jump (>2500 uu without a
// nearby beacon, or >600 uu right after a portal/dive notify), broadcast raw (x,y,z)
// on "ptp" so the partner follows via puppet::StartTp.  Kill switch: PORTALSYNC_OFF.txt.
double g_portalNotifyAt = -1.0e9;
bool   g_portalHooked = false;
int    g_portalSeq = 0;
int    g_lastPeerPortalSeq = 0;
Vec3   g_portalDst = {0, 0, 0};
double g_portalUntil = 0.0;
double g_portalEchoUntil = 0.0;
int    g_portalTx = 0;
int    g_portalFollow = 0;

// [R18-PORTALFIX] User log 2026-12-06: the detector read every 0.5 s sample of a fast lift
// ride (BP_HubLift, ~2500-4000 uu per sample) and of a plain fall (2000 uu per sample at
// terminal speed) as a portal/drop, so the partner was teleported to each mid-air point,
// fell, and its own fall pulled the first player back -- down to z -158964 through an
// unstreamed dungeon.  Now:
//   * a jump only counts when velocity does not explain it and we are not riding a
//     moving base (a lift);
//   * a jump is sent only once we have stood at the new spot for 1 s (the game's dungeon
//     selector bounced the host there and back within a second);
//   * a fall is sent once, on landing, when the whole drop was > 1200 uu;
//   * after following the partner we send nothing until we have landed.
// Kill switch PORTALFIX_OFF.txt = the old per-sample rules.
bool   g_portalPend = false;
Vec3   g_portalPendDst = {0, 0, 0};
double g_portalPendAt = 0.0;
double g_portalPendD = 0.0;
double g_portalPendDz = 0.0;
int    g_portalPendNotify = 0;
bool   g_fallActive = false;
double g_fallStartZ = 0.0;
bool   g_followFalling = false;   // we were just pulled: no sends until we land
double g_prevSampleAt = 0.0;
double g_prevRunMove = 0.0;   // last sample's move when not falling (lift/cart run detection)
int    g_prevMoveMode = -1;   // last sample's MovementMode (a tp hold flips to walking for one tick)
ue::ObjRef g_prevBaseOwner;
Vec3   g_prevBaseLoc = {0, 0, 0};
int    g_portalSkipCont = 0;
int    g_portalSkipRide = 0;
int    g_portalSkipBounce = 0;

UObject* PawnMoveComp(UObject* pawn) {
    UObject* cm = nullptr;
    if (!ue::Get<UObject*>(pawn, "CharacterMovement", cm) || !Live(cm)) return nullptr;
    return cm;
}
// EMovementMode: 1 walking, 2 navwalking, 3 falling, 4 swimming, 5 flying, 6 custom
int PawnMoveMode(UObject* pawn) {
    UObject* cm = PawnMoveComp(pawn);
    uint8_t v = 0;
    if (!cm || !ue::Get<uint8_t>(cm, "MovementMode", v)) return -1;
    return static_cast<int>(v);
}
double PawnSpeed(UObject* pawn) {
    UObject* cm = PawnMoveComp(pawn);
    ue::FVector v;
    if (!cm || !ue::Get<ue::FVector>(cm, "Velocity", v)) return 0.0;
    return std::sqrt(v.X * v.X + v.Y * v.Y + v.Z * v.Z);
}
// The component the pawn stands on (ACharacter::GetMovementBase).  The component, not
// its actor: BP_HubLift_C's cabin moves inside an actor that stays put (rig portal_fix1).
UObject* PawnBase(UObject* pawn, Vec3* loc) {
    UFunction* f = ue::FindFunction(pawn, "GetMovementBase");
    if (!f) return nullptr;
    ue::Params p(f);
    if (!ue::Call(pawn, f, p.data())) return nullptr;
    UObject* comp = p.Get<UObject*>("ReturnValue");
    if (!Live(comp)) return nullptr;
    UFunction* g = ue::FindFunction(comp, "K2_GetComponentLocation");
    if (!g) return nullptr;
    ue::Params q(g);
    if (!ue::Call(comp, g, q.data())) return nullptr;
    const ue::FVector v = q.Get<ue::FVector>("ReturnValue");
    *loc = Vec3{v.X, v.Y, v.Z};
    return comp;
}

bool OnPortalNotifyPre(UObject* self, UFunction*, void*) {
    if (!self) return false;
    const std::string cls = ue::GetClassName(self);
    if (cls.find("Teleport") != std::string::npos ||
        cls.find("STH_") != std::string::npos ||
        cls.find("BoneGate") != std::string::npos ||
        cls.find("Dive") != std::string::npos ||
        cls.find("TombZone") != std::string::npos ||
        cls.find("DungeonTransition") != std::string::npos) {
        g_portalNotifyAt = net::Now();
        net::Log("[R16-PORTAL] notify (%s)", cls.c_str());
    }
    return false;
}

bool OnFastTravelNotifyPre(UObject* self, UFunction*, void*) {
    if (self && ue::GetClassName(self).find("FastTravel") != std::string::npos) {
        g_ftNotifyAt = net::Now();
        net::Log("beacon: fast-travel notify (%s)", ue::GetClassName(self).c_str());
    }
    return false;   // never veto
}

// [R12-BEACONLIT] What lighting a beacon actually changes.  Rig r12_beacon2: the guest's
// real hold (BPC_IH_Hold_LandingArea_Menu -> HoldInteractionCompleted) lit checkpoint
// 1927193312 -- landing-area notify, cleansed-beacons achievement, prompt turned to
// "Rest at beacon" -- while bIsEnabled and bIsActive stayed 0 on both clients, so the
// old bIsActive rule never sent state 2.  The game's own answer is IsCleansed() /
// GetIsUnlocked() (save-object backed): watch those on the beacon we stand at and send
// state 2 for 3 s when either turns true.  Kill switch: BEACONLIT_OFF.txt.
int BeaconBool(UObject* b, const char* fn) {
    if (!Live(b)) return -1;
    UFunction* f = ue::FindFunction(b, fn);
    if (!f) return -1;
    ue::Params p(f);
    if (!ue::Call(b, f, p.data())) return -1;
    return p.Get<bool>("ReturnValue") ? 1 : 0;
}
std::string g_litWatchTail;
int g_litWatchCleansed = -1;
int g_litWatchUnlocked = -1;
double g_litUntil = 0.0;
std::string g_litTail;
int g_bcLitSent = 0;
int g_bcUnlockSynced = 0;

void SampleLocalBeacon() {
    if (!g_ftHooked) {
        g_ftHooked = ue::HookPreSkipName("OnFastTravelNotify", &OnFastTravelNotifyPre);
        if (g_ftHooked) net::Log("beacon: hooked OnFastTravelNotify");
    }
    if (!g_portalHooked) {
        g_portalHooked = true;
        ue::HookPreSkipName("OnTeleportCompleted", &OnPortalNotifyPre);
        ue::HookPreSkipName("OnTeleportComplete", &OnPortalNotifyPre);
        ue::HookPreSkipName("OnTraversalEnd", &OnPortalNotifyPre);
        ue::HookPreSkipName("OnTraversalCompleted", &OnPortalNotifyPre);
        ue::HookPreSkipName("Teleport_Player", &OnPortalNotifyPre);
    }
    {
        const DeathState& ds = state().death;
        if (ds.pending || ds.selfAlive == 0 || ds.serial != g_lastDeathSerial) g_lastDeathSeenAt = net::Now();
        g_lastDeathSerial = ds.serial;
    }
    UObject* pawn = net::Pawn();
    if (!Live(pawn)) return;
    const Vec3 myLoc = net::Loc(pawn);
    if (g_prevPawn.Get() != pawn) {
        g_prevPawn = pawn;
        g_hasPrevPawnLoc = false;
    }
    const Vec3 prevLoc = g_prevPawnLoc;
    const bool hadPrev = g_hasPrevPawnLoc;
    const double jumpDist = hadPrev ? Dist(myLoc, prevLoc) : 0.0;
    static int s_fixOff = -1;
    if (s_fixOff < 0) s_fixOff = net::FileExists("PORTALFIX_OFF.txt") ? 1 : 0;
    // [R18-PORTALFIX] is this jump a teleport, or movement the game explains?
    const double sampleNow = net::Now();
    double dt = sampleNow - g_prevSampleAt;
    if (!(dt > 0.05) || dt > 5.0) dt = 0.5;
    g_prevSampleAt = sampleNow;
    const int moveMode = PawnMoveMode(pawn);
    const bool falling = moveMode == 3;
    const auto standingMode = [](int m) { return m == 1 || m == 2 || m == 4; };
    // standing now AND last sample: a tp hold that just released reads walking for one tick
    // and then falls, so one standing sample does not mean "landed" (rig portal_fix4)
    const bool standing = standingMode(moveMode) && standingMode(g_prevMoveMode);
    g_prevMoveMode = moveMode;
    Vec3 baseLoc = {0, 0, 0};
    UObject* baseOwner = PawnBase(pawn, &baseLoc);
    bool riding = false;
    double baseMoved = -1.0;
    if (baseOwner && g_prevBaseOwner.Get() == baseOwner && jumpDist > 0.0) {
        baseMoved = Dist(baseLoc, g_prevBaseLoc);
        riding = baseMoved > 0.5 * jumpDist;   // the floor moved with us
    }
    // Rig 2026-12-06 (portal_fix3): BP_HubLift_C moves the pawn directly. Velocity reads 0
    // and GetMovementBase is null, so the checks above miss it. A ride is a run of big
    // moves, one per sample; a teleport is one jump that starts from normal movement.
    const bool runMove = hadPrev && !falling && jumpDist > 1500.0;
    if (runMove && g_prevRunMove > 1500.0) riding = true;
    g_prevRunMove = (hadPrev && !falling) ? jumpDist : 0.0;
    g_prevBaseOwner = baseOwner;
    g_prevBaseLoc = baseLoc;
    // velocity covers the move (with slack for a sample that ran late) -> not a teleport
    const bool continuous = PawnSpeed(pawn) * dt * 1.6 >= jumpDist;
    const bool teleported = s_fixOff ? (jumpDist > 2500.0)
                                     : (jumpDist > 2500.0 && !riding && !continuous);
    if (!s_fixOff && jumpDist > 2500.0 && !teleported) {
        if (riding) ++g_portalSkipRide;
        else ++g_portalSkipCont;
    }
    const bool jumpedFar = teleported;
    g_prevPawnLoc = myLoc;
    g_hasPrevPawnLoc = true;

    UObject* activeBeacon = nullptr;
    int newState = 0;
    UObject* nearestBeacon = nullptr;
    double nearestDist = 1200.0;
    for (UObject* b : ue::FindAllOf("BP_LandingAreaBase_C")) {
        if (!Live(b)) continue;
        const double d = Dist(myLoc, net::Loc(b));
        if (d < nearestDist) { nearestDist = d; nearestBeacon = b; }
        UObject* menu = nullptr;
        if (ue::Get<UObject*>(b, "WBP_Menu", menu) && Live(menu)) {
            activeBeacon = b;
            newState = 1; // resting at beacon menu
            break;
        }
        if (ue::GetBool(b, "bIsActive")) {
            if (d < 500.0) {
                activeBeacon = b;
                newState = 2; // cleansed / active nearby
            }
        }
    }
    // Host fast-traveled to a beacon (>2500 uu jump landing within 1200 uu of a beacon)
    // [R11-FT] state 3 is held for 3 s: the line only carries the CURRENT state, so a
    // one-sample state 3 was lost whenever that datagram was, and the guest stayed behind.
    static double s_ftUntil = 0.0;
    static std::string s_ftTail;
    const double nowW = static_cast<double>(net::Wall());
    const bool afterDeath = net::Now() - g_lastDeathSeenAt < 20.0;
    // [R13-GUESTFT] either player's fast travel pulls the partner (it was host-only, so a
    // guest fast travel split the pair).  The follower's own jump lands within 1500 uu of
    // the beacon, so its echo never teleports the traveller back.  GUESTFT_OFF.txt = old.
    static int s_guestFtOff = -1;
    if (s_guestFtOff < 0) s_guestFtOff = net::FileExists("GUESTFT_OFF.txt") ? 1 : 0;
    const bool ftSender = state().local.role == "host" || !s_guestFtOff;
    if (jumpedFar && Live(nearestBeacon) && ftSender && afterDeath) {
        net::Log("beacon: long jump to %s right after a death -- a respawn, not a fast travel",
                 net::Tail(nearestBeacon).c_str());
    }
    if (jumpedFar && Live(nearestBeacon) && ftSender && !afterDeath && nowW >= g_portalEchoUntil && !g_followFalling) {
        net::Log("beacon: fast-travel notify %.0fs ago",
                 net::Now() - g_ftNotifyAt < 1.0e8 ? net::Now() - g_ftNotifyAt : -1.0);
        s_ftUntil = nowW + 3.0;
        s_ftTail = net::Tail(nearestBeacon);
        net::Log("beacon: %s fast-travel landing at %s", state().local.role.c_str(), s_ftTail.c_str());
    }
    if (nowW < s_ftUntil && !s_ftTail.empty()) {
        if (UObject* ft = FindBeaconByTail(s_ftTail)) {
            activeBeacon = ft;
            newState = 3;
        }
    }

    // [R16-PORTAL] Bone portals, STH teleports, dungeon teleporters, one-way dives/drops
    static int s_portalOff = -1;
    if (s_portalOff < 0) s_portalOff = net::FileExists("PORTALSYNC_OFF.txt") ? 1 : 0;
    if (!s_portalOff && !s_fixOff) {
        // [R18-PORTALFIX] the new rules (see the block comment at g_portalPend)
        const bool recentPortal = (net::Now() - g_portalNotifyAt) < 2.5;
        // a follower is held flying (mode 5) for the tp hold and then falls: stay quiet until
        // it is standing again, or its own landing echoes the drop back (rig portal_fix4)
        if (g_followFalling && standing && nowW >= g_portalEchoUntil) g_followFalling = false;
        const bool maySend = ftSender && !afterDeath && nowW >= g_portalEchoUntil && !g_followFalling;
        // falls: measure the whole drop, send once on landing
        // A teleport mid-fall (or a pull) starts a new drop: never measure across it.
        const bool jumpNotMoved = jumpDist > 2500.0 && !continuous && !riding;
        bool landedDrop = false;
        double drop = 0.0;
        if (falling && (!g_fallActive || jumpNotMoved)) {
            g_fallActive = true;
            g_fallStartZ = (jumpNotMoved || !hadPrev) ? myLoc.Z : std::max(prevLoc.Z, myLoc.Z);
        } else if (falling && g_fallActive) {
            g_fallStartZ = std::max(g_fallStartZ, myLoc.Z);   // a jump arc rises first
        }
        if (!falling && g_fallActive && moveMode >= 0) {
            g_fallActive = false;
            drop = g_fallStartZ - myLoc.Z;
            landedDrop = drop > 1200.0 && !jumpNotMoved;
            if (landedDrop) {
                net::Log("[R16-PORTAL] %s one-way drop landed (drop=%.0f) at (%.0f %.0f %.0f) -- "
                         "sent if we are still standing there in 1 s [R18-PORTALFIX]",
                         state().local.role.c_str(), drop, myLoc.X, myLoc.Y, myLoc.Z);
            }
        }
        // jumps: a teleport we did not ride or run; jumps and landed drops are both sent
        // only after 1 s at the new spot (a lethal landing or a bounce back is never sent)
        const bool notifiedJump = recentPortal && jumpDist > 600.0 && !riding && !continuous;
        if (maySend && !Live(nearestBeacon) && (jumpedFar || notifiedJump || landedDrop)) {
            if (g_portalPend) ++g_portalSkipBounce;   // jumped again before the last one settled
            net::Log("[R16-PORTAL] jump d=%.0f held for 1 s (mode=%d speed*dt=%.0f base=%s baseMove=%.0f "
                     "drop=%d)", landedDrop ? drop : jumpDist, moveMode, PawnSpeed(pawn) * dt,
                     baseOwner ? ue::GetName(baseOwner).c_str() : "-", baseMoved, landedDrop ? 1 : 0);
            g_portalPend = true;
            g_portalPendDst = myLoc;
            g_portalPendAt = sampleNow;
            g_portalPendD = landedDrop ? drop : jumpDist;
            g_portalPendDz = landedDrop ? -drop : myLoc.Z - prevLoc.Z;
            g_portalPendNotify = recentPortal ? 1 : 0;
        } else if (g_portalPend) {
            if (riding && maySend) {
                g_portalPend = false;   // the "jump" was the first step of a ride
                net::Log("[R16-PORTAL] jump to (%.0f %.0f %.0f) was a ride (lift/cart), not sent "
                         "[R18-PORTALFIX]", g_portalPendDst.X, g_portalPendDst.Y, g_portalPendDst.Z);
            } else if (!maySend || Dist(myLoc, g_portalPendDst) > 1500.0) {
                g_portalPend = false;   // moved on (a bounce back, a death, a pull): not a destination
                ++g_portalSkipBounce;
                net::Log("[R16-PORTAL] jump to (%.0f %.0f %.0f) not kept -- we left it within 1 s "
                         "[R18-PORTALFIX]", g_portalPendDst.X, g_portalPendDst.Y, g_portalPendDst.Z);
            } else if (sampleNow - g_portalPendAt >= 1.0 && standing) {   // standing, not held in the air
                g_portalPend = false;
                g_portalDst = myLoc;
                g_portalUntil = nowW + 4.0;
                ++g_portalSeq;
                ++g_portalTx;
                net::Log("[R16-PORTAL] %s portal/drop jump (d=%.0f dz=%.0f notify=%d) -> (%.0f %.0f %.0f)",
                         state().local.role.c_str(), g_portalPendD, g_portalPendDz, g_portalPendNotify,
                         myLoc.X, myLoc.Y, myLoc.Z);
            }
        }
    } else if (!s_portalOff && ftSender && !afterDeath && nowW >= g_portalEchoUntil) {
        const bool recentPortal = (net::Now() - g_portalNotifyAt) < 2.5;
        const bool oneWayDrop = (prevLoc.Z - myLoc.Z) > 1200.0 && jumpDist > 1200.0;
        const bool nonBeaconJump = jumpedFar && !Live(nearestBeacon);
        const bool notifiedJump = recentPortal && jumpDist > 600.0 && !Live(nearestBeacon);
        if (nonBeaconJump || notifiedJump || oneWayDrop) {
            g_portalDst = myLoc;
            g_portalUntil = nowW + 4.0;   // Wall() is whole seconds: 3.0 gave only 2-3 s of repeats
            ++g_portalSeq;
            ++g_portalTx;
            net::Log("[R16-PORTAL] %s portal/drop jump (d=%.0f dz=%.0f notify=%d) -> (%.0f %.0f %.0f)",
                     state().local.role.c_str(), jumpDist, myLoc.Z - prevLoc.Z,
                     recentPortal ? 1 : 0, myLoc.X, myLoc.Y, myLoc.Z);
        }
    }

    // [R12-BEACONLIT] lit transition on the beacon we stand at (within 600 uu)
    static int s_litOff = -1;
    if (s_litOff < 0) s_litOff = net::FileExists("BEACONLIT_OFF.txt") ? 1 : 0;
    if (!s_litOff) {
        UObject* watch = (Live(nearestBeacon) && nearestDist < 600.0) ? nearestBeacon : nullptr;
        const std::string wt = watch ? net::Tail(watch) : "";
        if (wt != g_litWatchTail) {
            g_litWatchTail = wt;
            g_litWatchCleansed = watch ? BeaconBool(watch, "IsCleansed") : -1;
            g_litWatchUnlocked = watch ? BeaconBool(watch, "GetIsUnlocked") : -1;
            if (watch) {
                net::Log("beacon: at %s cleansed=%d unlocked=%d", wt.c_str(), g_litWatchCleansed,
                         g_litWatchUnlocked);
            }
        } else if (watch) {
            const int c = BeaconBool(watch, "IsCleansed");
            const int u = BeaconBool(watch, "GetIsUnlocked");
            if ((c == 1 && g_litWatchCleansed == 0) || (u == 1 && g_litWatchUnlocked == 0)) {
                g_litUntil = nowW + 3.0;
                g_litTail = wt;
                ++g_bcLitSent;
                net::Log("beacon: lit locally %s (cleansed %d->%d unlocked %d->%d) -> peer",
                         wt.c_str(), g_litWatchCleansed, c, g_litWatchUnlocked, u);
            }
            if (c >= 0) g_litWatchCleansed = c;
            if (u >= 0) g_litWatchUnlocked = u;
        }
        if (nowW < g_litUntil && !g_litTail.empty() && newState != 1 && newState != 3) {
            if (UObject* lb = FindBeaconByTail(g_litTail)) {
                activeBeacon = lb;
                newState = 2;
            }
        }
    }

    const std::string tail = activeBeacon ? net::Tail(activeBeacon) : "";
    if (tail != g_bcTail || newState != g_bcState) {
        g_bcTail = tail;
        g_bcState = newState;
        ++g_bcSeq;
    }
}

void SampleLocalCutscene() {
    if (g_skipVoteOff < 0) {
        g_skipVoteOff = net::FileExists("SKIPVOTE_OFF.txt") ? 1 : 0;
        if (g_skipVoteOff) net::Log("cutscene: SKIPVOTE_OFF.txt present -- no co-op skip vote");
    }
    UObject* activeCin = nullptr;
    bool pressed = false;
    for (UObject* c : ue::FindAllOf("BP_CinematicPlayer_C")) {
        if (!Live(c)) continue;
        UObject* seqActor = nullptr;
        if (ue::Get<UObject*>(c, "CutsceneActor", seqActor) && Live(seqActor)) {
            activeCin = c;
            UObject* skipW = nullptr;
            if (ue::Get<UObject*>(c, "WBP_SkipInput", skipW) && Live(skipW)) {
                pressed = ue::GetBool(skipW, "bIsPressed");
            }
            break;
        }
    }
    const std::string tail = activeCin ? net::Tail(activeCin) : "";
    const int active = activeCin ? 1 : 0;
    // [R10-SKIPVOTE] latch: once pressed during this cinematic, the vote stays
    if (tail != g_cinVoteTail) g_cinVoteTail.clear();
    if (pressed && !tail.empty() && !g_skipVoteOff) {
        if (g_cinVoteTail != tail) net::Log("cutscene: local skip vote (skip pressed) on %s", tail.c_str());
        g_cinVoteTail = tail;
    }
    const int skipVote = (!tail.empty() && g_cinVoteTail == tail) ? 1 : 0;
    if (tail != g_cinTail || active != g_cinActive || skipVote != g_cinSkipVote) {
        g_cinTail = tail;
        g_cinActive = active;
        g_cinSkipVote = skipVote;
        ++g_cinSeq;
    }
    if (tail.empty()) g_cinSkippedTail.clear();

    // both votes in, same cinematic, not yet skipped -> skip together, once
    if (!g_skipVoteOff && skipVote == 1 && g_peerCinActive == 1 && g_peerCinSkip == 1 &&
        g_peerCinTail == tail && g_cinSkippedTail != tail) {
        if (UFunction* fn = ue::FindFunction(activeCin, "EndCutsceneBySkip")) {
            ue::Params p(fn);
            ue::Call(activeCin, fn, p.data());
            ++g_cinSkipped;
            g_cinSkippedTail = tail;
            net::Log("cutscene: both players pressed skip -> EndCutsceneBySkip() on %s", tail.c_str());
        }
    }
}

// [R17-LATESTREAM] A beacon the peer lit while it was not streamed in here used to be
// dropped (the "bc" lane carries only the latest event, applied once), so it stayed
// unlit for us.  It is now kept and lit once it has been streamed in for 2 s.  Kept
// across our level loads, dropped when the peer restarts.  Kill switch:
// coop\LATESTREAM_OFF.txt.
std::unordered_map<std::string, double> g_bcLatePending;   // tail -> streamed-in since (0 = not yet)
int g_bcLateLit = 0;
int g_bcLateOff = -1;

void LightBeaconHere(UObject* b, const std::string& tail);
void FollowPeerFastTravel(UObject* b, const std::string& tail);

void PumpLateBeacons() {
    if (g_bcLatePending.empty()) return;
    const double now = net::Now();
    for (auto it = g_bcLatePending.begin(); it != g_bcLatePending.end();) {
        UObject* b = FindBeaconByTail(it->first);
        if (!Live(b)) {
            it->second = 0.0;
            ++it;
            continue;
        }
        if (it->second <= 0.0) {
            it->second = now;
            net::Log("beacon: late-stream %s streamed in -- lighting it in 2s", it->first.c_str());
            ++it;
            continue;
        }
        if (now - it->second < 2.0) {
            ++it;
            continue;
        }
        const std::string tail = it->first;
        it = g_bcLatePending.erase(it);
        ++g_bcLateLit;
        net::Log("beacon: late-stream apply: the peer lit %s [R17-LATESTREAM]", tail.c_str());
        LightBeaconHere(b, tail);
    }
}

void ApplyPeerBeacon(int seq, const std::string& tail, int st) {
    if (seq <= g_lastPeerBcSeq) return;
    g_lastPeerBcSeq = seq;
    if (tail.empty()) return;

    UObject* b = FindBeaconByTail(tail);
    if (!Live(b)) {
        if (g_bcLateOff < 0) g_bcLateOff = net::FileExists("LATESTREAM_OFF.txt") ? 1 : 0;
        if (st == 2 && g_bcLateOff == 0 && g_bcLatePending.emplace(tail, 0.0).second) {
            net::Log("beacon: peer lit %s: not streamed in here -- kept until it is "
                     "[R17-LATESTREAM]", tail.c_str());
        }
        return;
    }

    if (st == 2) {
        g_bcLatePending.erase(tail);
        LightBeaconHere(b, tail);
    } else if (st == 3 && (state().local.role == "guest" || !net::FileExists("GUESTFT_OFF.txt"))) {
        FollowPeerFastTravel(b, tail);
    }
}

void LightBeaconHere(UObject* b, const std::string& tail) {
    {
        // Peer lit this beacon -> light it here with the game's own functions, each only
        // when the game says it is not done yet [R12-BEACONLIT] (bIsEnabled is not the
        // lit flag: it stayed 0 on a beacon the guest had just lit).
        const int unlocked = BeaconBool(b, "GetIsUnlocked");
        if (unlocked == 0) {
            if (UFunction* fn = ue::FindFunction(b, "SetUnlocked")) {
                ue::Params p(fn);
                p.Set<bool>("TriggerNotify", true);
                ue::Call(b, fn, p.data());
                ++g_bcUnlockSynced;
                net::Log("beacon: synced SetUnlocked(true) on %s -> unlocked=%d", tail.c_str(),
                         BeaconBool(b, "GetIsUnlocked"));
            }
        }
        const int cleansed = BeaconBool(b, "IsCleansed");
        if (cleansed == 0) {
            if (UFunction* fn = ue::FindFunction(b, "Cleanse")) {
                ue::Params p(fn);
                ue::Call(b, fn, p.data());
                ++g_bcCleansedSynced;
                net::Log("beacon: synced Cleanse() on %s -> cleansed=%d", tail.c_str(),
                         BeaconBool(b, "IsCleansed"));
            }
        }
        if (unlocked != 0 && cleansed != 0) {
            net::Log("beacon: peer lit %s -- already lit here (unlocked=%d cleansed=%d)", tail.c_str(),
                     unlocked, cleansed);
        }
    }
}

void FollowPeerFastTravel(UObject* b, const std::string& tail) {
    {
        // Peer fast-traveled to this beacon -> follow it [R13-GUESTFT: both directions]
        UObject* pawn = net::Pawn();
        const DeathState& ds = state().death;
        if (Live(pawn) && (ds.pending || ds.selfAlive == 0)) {
            net::Log("beacon: peer fast-travel to %s while we are dead -- no follow", tail.c_str());
        } else if (Live(pawn)) {
            const Vec3 dst = net::Loc(b);
            if (Dist(net::Loc(pawn), dst) > 1500.0) {
                // [R11-FT] the `tp` primitive, not a bare K2_TeleportTo: it hovers the pawn
                // until the far ground has streamed in (a bare teleport to an unstreamed
                // beacon drops the guest through the world).
                // Guard both fast-travel and portal echo until we have landed at the beacon.
                g_portalEchoUntil = static_cast<double>(net::Wall()) + 6.0;
                g_followFalling = true;
                g_portalPend = false;
                g_fallActive = false;
                puppet::StartTp(pawn, dst.X, dst.Y, dst.Z + 120.0);
                ++g_bcFollowCount;
                net::Log("beacon: followed peer fast-travel to %s (%.0f %.0f %.0f)", tail.c_str(),
                         dst.X, dst.Y, dst.Z);
            }
        }
    }
}

void ApplyPeerPortal(int seq, double x, double y, double z) {
    if (seq <= g_lastPeerPortalSeq) return;
    static int s_portalOff = -1;
    if (s_portalOff < 0) s_portalOff = net::FileExists("PORTALSYNC_OFF.txt") ? 1 : 0;
    if (s_portalOff) { g_lastPeerPortalSeq = seq; return; }
    UObject* pawn = net::Pawn();
    // No pawn yet (loading): leave the seq unconsumed so a repeat inside the
    // peer's send window still applies.  Dead / dying: consume it (no follow).
    if (!Live(pawn)) return;
    g_lastPeerPortalSeq = seq;
    const DeathState& ds = state().death;
    if (ds.pending || ds.selfAlive == 0) return;
    const Vec3 cur = net::Loc(pawn);
    const Vec3 dst = {x, y, z};
    const double d = Dist(cur, dst);
    const double dz = std::fabs(cur.Z - dst.Z);
    if (d > 1500.0 || (d > 600.0 && dz > 400.0)) {
        g_portalEchoUntil = static_cast<double>(net::Wall()) + 4.0;
        g_followFalling = true;    // [R18-PORTALFIX] our own landing is not a new drop
        g_portalPend = false;
        g_fallActive = false;
        puppet::StartTp(pawn, dst.X, dst.Y, dst.Z + 120.0);
        ++g_portalFollow;
        net::Log("[R16-PORTAL] followed peer portal/drop to (%.0f %.0f %.0f) from d=%.0f",
                 dst.X, dst.Y, dst.Z, d);
    }
}

void ApplyPeerCutscene(int seq, const std::string& tail, int active, int peerSkip) {
    if (seq <= g_lastPeerCinSeq) return;
    g_lastPeerCinSeq = seq;
    // Cutscene playback start/stop is owned by coop_dialog.cpp ("ci"); this module only
    // keeps the peer's skip vote -- SampleLocalCutscene decides at 2 Hz [R10-SKIPVOTE].
    g_peerCinTail = tail;
    g_peerCinActive = active;
    g_peerCinSkip = peerSkip;
}

// Scale enemy MaxHealth/Health by kCoopHpScale when peer is present; restore when solo
void TickDifficultyScaling() {
    const bool steamIdleOrConn = !steam::IsActive() || steam::State() == steam::kStateConnected;
    const bool peerFresh = state().peer.present && (net::Wall() - state().peer.wallAt <= 6);
    const bool coopActive = peerFresh && steamIdleOrConn && state().puppet.phase == Phase::Sync;
    UObject* pawn = net::Pawn();
    UObject* pup = puppet::Actor();

    // Prune dead/freed pointers
    for (auto it = g_scaled.begin(); it != g_scaled.end(); ) {
        if (!Live(it->first)) it = g_scaled.erase(it);
        else ++it;
    }

    if (coopActive) {
        for (const NpcEntry& e : state().combat.npcLast) {
            UObject* actor = e.actor;
            if (!Live(actor) || actor == pawn || actor == pup) continue;
            auto it = g_scaled.find(actor);
            if (it != g_scaled.end() && it->second.scaled) continue;

            UObject* hc = nullptr;
            if (!ue::Get<UObject*>(actor, "HealthComponent", hc) || !Live(hc)) continue;
            UObject* hs = nullptr;
            if (!ue::Get<UObject*>(hc, "HealthSet", hs) || !Live(hs)) continue;

            // Only scale undamaged enemies (within 99% HP) so we don't heal mid-fight
            bool dead = false;
            const double norm = combat::HealthNorm(actor, &dead);
            if (dead || norm < 0.99) continue;

            // FGameplayAttributeData: float BaseValue (+0x08), float CurrentValue (+0x0C)
            int32_t maxOff = ue::PropOffset(hs, "MaxHealth");
            int32_t hpOff  = ue::PropOffset(hs, "Health");
            if (maxOff < 0 || hpOff < 0) continue;

            float baseMax = 0.0f;
            if (!ue::ReadMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 8, &baseMax, 4) || baseMax <= 1.0f) continue;

            const float newMax = (float)(baseMax * kCoopHpScale);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 8, &newMax, 4);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 12, &newMax, 4);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + hpOff + 8, &newMax, 4);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + hpOff + 12, &newMax, 4);

            g_scaled[actor] = ScaledEnemy{(double)baseMax, true};
            ++g_scaledCount;
        }
        g_ticketsBoosted = true;
    } else if (!g_scaled.empty()) {
        // Restore original MaxHealth when returning to solo
        for (auto& kv : g_scaled) {
            UObject* actor = kv.first;
            if (!Live(actor) || !kv.second.scaled) continue;
            UObject* hc = nullptr;
            UObject* hs = nullptr;
            if (!ue::Get<UObject*>(actor, "HealthComponent", hc) || !Live(hc)) continue;
            if (!ue::Get<UObject*>(hc, "HealthSet", hs) || !Live(hs)) continue;
            int32_t maxOff = ue::PropOffset(hs, "MaxHealth");
            int32_t hpOff  = ue::PropOffset(hs, "Health");
            if (maxOff < 0 || hpOff < 0) continue;
            const float orig = (float)kv.second.origMaxHp;
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 8, &orig, 4);
            ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + maxOff + 12, &orig, 4);
            float curHp = 0.0f;
            if (ue::ReadMem(reinterpret_cast<uint8_t*>(hs) + hpOff + 12, &curHp, 4) && curHp > orig) {
                ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + hpOff + 8, &orig, 4);
                ue::WriteMem(reinterpret_cast<uint8_t*>(hs) + hpOff + 12, &orig, 4);
            }
            kv.second.scaled = false;
        }
        g_scaled.clear();
        g_ticketsBoosted = false;
    }
}

}  // namespace

void Tick2() {
    if (!state().toggles.beaconScale) return;
    SampleLocalBeacon();
    PumpLateBeacons();   // [R17-LATESTREAM]
    SampleLocalCutscene();
    TickDifficultyScaling();
}

void PeerRestarted() {
    g_bcLatePending.clear();   // [R17-LATESTREAM]
    g_lastPeerBcSeq = 0;
    g_lastPeerCinSeq = 0;
    g_lastPeerPortalSeq = 0;
}

void Reset() {
    g_bcTail.clear();
    g_bcState = 0;
    // g_lastPeerBcSeq / g_lastPeerPortalSeq / g_lastPeerCinSeq are NOT reset here:
    // the peer's seq counters survive its world changes, so zeroing ours on a local
    // level load re-applies still-lingering events.  PeerRestarted resets them.
    g_portalUntil = 0.0;
    g_portalEchoUntil = 0.0;
    // A new world means a new baseline: never compare positions across maps.
    g_hasPrevPawnLoc = false;
    g_prevPawn = nullptr;
    g_portalPend = false;      // [R18-PORTALFIX]
    g_fallActive = false;
    g_followFalling = false;
    g_prevBaseOwner = nullptr;
    g_prevRunMove = 0.0;
    g_prevMoveMode = -1;
    g_cinTail.clear();
    g_cinActive = 0;
    g_cinSkipVote = 0;
    g_cinVoteTail.clear();
    g_peerCinTail.clear();
    g_peerCinActive = 0;
    g_peerCinSkip = 0;
    g_cinSkippedTail.clear();
    g_scaled.clear();
    g_ticketsBoosted = false;
}

void Serialize(std::string* out) {
    if (!out || !state().toggles.beaconScale) return;
    if (g_bcState != 0 && !g_bcTail.empty()) {
        *out += net::Fmt(",\"bc\":[%d,\"%s\",%d]", g_bcSeq, EscapeStr(g_bcTail).c_str(), g_bcState);
    }
    if (g_portalSeq > 0 && static_cast<double>(net::Wall()) < g_portalUntil) {
        *out += net::Fmt(",\"ptp\":[%d,%.0f,%.0f,%.0f]", g_portalSeq, g_portalDst.X, g_portalDst.Y, g_portalDst.Z);
    }
    if (g_cinActive != 0 && !g_cinTail.empty()) {
        *out += net::Fmt(",\"cin\":[%d,\"%s\",%d,%d]", g_cinSeq, EscapeStr(g_cinTail).c_str(), g_cinActive, g_cinSkipVote);
    }
}

void OnPeerLine(const std::string& line) {
    if (!state().toggles.beaconScale) return;
    std::string sec;
    if (net::Section(line, "bc", &sec) && sec.size() > 4) {
        std::vector<std::string> tok;
        bool inQ = false; std::string cur;
        for (char c : sec) {
            if (c == '"') { inQ = !inQ; continue; }
            if (!inQ && c == ',') { tok.push_back(cur); cur.clear(); continue; }
            if (!inQ && (c == '[' || c == ']' || c == ' ')) continue;
            cur.push_back(c);
        }
        if (!cur.empty()) tok.push_back(cur);
        if (tok.size() >= 3) ApplyPeerBeacon(std::atoi(tok[0].c_str()), tok[1], std::atoi(tok[2].c_str()));
    }
    if (net::Section(line, "ptp", &sec) && sec.size() > 4) {
        std::vector<std::string> tok;
        bool inQ = false; std::string cur;
        for (char c : sec) {
            if (c == '"') { inQ = !inQ; continue; }
            if (!inQ && c == ',') { tok.push_back(cur); cur.clear(); continue; }
            if (!inQ && (c == '[' || c == ']' || c == ' ')) continue;
            cur.push_back(c);
        }
        if (!cur.empty()) tok.push_back(cur);
        if (tok.size() >= 4) {
            ApplyPeerPortal(std::atoi(tok[0].c_str()), std::strtod(tok[1].c_str(), nullptr),
                            std::strtod(tok[2].c_str(), nullptr), std::strtod(tok[3].c_str(), nullptr));
        }
    }
    if (net::Section(line, "cin", &sec) && sec.size() > 4) {
        std::vector<std::string> tok;
        bool inQ = false; std::string cur;
        for (char c : sec) {
            if (c == '"') { inQ = !inQ; continue; }
            if (!inQ && c == ',') { tok.push_back(cur); cur.clear(); continue; }
            if (!inQ && (c == '[' || c == ']' || c == ' ')) continue;
            cur.push_back(c);
        }
        if (!cur.empty()) tok.push_back(cur);
        if (tok.size() >= 4) ApplyPeerCutscene(std::atoi(tok[0].c_str()), tok[1], std::atoi(tok[2].c_str()), std::atoi(tok[3].c_str()));
    }
}

std::string Status() {
    return net::Fmt("bscale=%s bc:%d/%d lit:%d unl:%d ptp:%d/%d pskip:%d/%d/%d cin:%d/%d scaled:%d active:%d tkt:%d late:%d/%d\n",
                    state().toggles.beaconScale ? "on" : "off",
                    g_bcCleansedSynced, g_bcFollowCount, g_bcLitSent, g_bcUnlockSynced,
                    g_portalTx, g_portalFollow, g_portalSkipRide, g_portalSkipCont, g_portalSkipBounce,
                    g_cinReplayed, g_cinSkipped,
                    g_scaledCount, (int)g_scaled.size(), g_ticketsBoosted ? 1 : 0,
                    (int)g_bcLatePending.size(), g_bcLateLit);
}

}  // namespace beacon_scale
}  // namespace coop
