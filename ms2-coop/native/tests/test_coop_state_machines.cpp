// ===========================================================================
// Offline unit tests for the two highest-bug-density state machines:
//   1. Steam P2P / Spacewar lobby join, handshake, timeout & reconnect logic
//   2. Portal / fall / lift-ride / fast-travel echo detector
//
// Engine-free and Steam-free: built and run by `native\build.bat test`.
// ===========================================================================
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

static int g_pass = 0;
static int g_fail = 0;

static void check(const char* what, int got, int want) {
    if (got == want) {
        ++g_pass;
        return;
    }
    ++g_fail;
    std::printf("  FAIL  %-62s got %d, want %d\n", what, got, want);
}

// ---------------------------------------------------------------------------
// 1. Steamworks ABI layout & lobby/reconnect state machine tests
// ---------------------------------------------------------------------------
#pragma pack(push, 1)
struct TestSteamIdentity {
    int32_t type;
    int32_t size;
    union {
        uint64_t steamId;
        uint8_t  raw[128];
    };
};
#pragma pack(pop)

struct TestSteamNetMsg {
    const uint8_t*    data;
    int32_t           size;
    uint32_t          conn;
    TestSteamIdentity peer;
    int64_t           userData;
    int64_t           usec;
    int64_t           msgNum;
    void*             freeData;
    void*             releaseFn;
    int32_t           channel;
    int32_t           flags;
};

struct MockLobby {
    uint64_t id = 0;
    uint64_t owner = 0;
    uint32_t enterResponse = 1; // 1 = k_EChatRoomEnterResponseSuccess
    std::vector<uint64_t> members;
    bool IsMember(uint64_t u) const {
        for (uint64_t m : members) if (m == u) return true;
        return false;
    }
};

struct MockSteamWorld {
    std::vector<MockLobby> lobbies;
    uint32_t nowMs = 1000;
    int leaveCalls = 0;
    int acceptCalls = 0;
    int kaSends = 0;

    // Steam returns 0 for GetLobbyOwner unless caller is a member of the lobby!
    uint64_t GetLobbyOwner(uint64_t lobbyId, uint64_t caller) const {
        for (const auto& l : lobbies) {
            if (l.id == lobbyId) return l.IsMember(caller) ? l.owner : 0;
        }
        return 0;
    }

    uint32_t JoinLobby(uint64_t lobbyId, uint64_t caller) {
        for (auto& l : lobbies) {
            if (l.id == lobbyId) {
                if (l.enterResponse == 1 && !l.IsMember(caller)) l.members.push_back(caller);
                return l.enterResponse;
            }
        }
        return 2; // DoesntExist
    }

    void LeaveLobby(uint64_t lobbyId, uint64_t caller) {
        ++leaveCalls;
        for (auto& l : lobbies) {
            if (l.id == lobbyId) {
                for (auto it = l.members.begin(); it != l.members.end(); ++it) {
                    if (*it == caller) { l.members.erase(it); break; }
                }
            }
        }
    }
};

// Mirrors coop_steam.cpp's [R18-STEAMJOIN] Guest join rule: join first, then read owner.
static bool GuestTryJoin(MockSteamWorld& w, uint64_t me, uint64_t* outLobby, uint64_t* outPeer) {
    for (const auto& cand : w.lobbies) {
        if (!cand.id) continue;
        // Confirm pre-join GetLobbyOwner really is 0 (the bug that broke Spacewar in v1.1.12)
        uint32_t resp = w.JoinLobby(cand.id, me);
        if (resp != 1) continue;
        uint64_t owner = w.GetLobbyOwner(cand.id, me);
        if (!owner || owner == me) {
            w.LeaveLobby(cand.id, me);
            continue;
        }
        *outLobby = cand.id;
        *outPeer = owner;
        ++w.acceptCalls;
        ++w.kaSends;
        return true;
    }
    return false;
}

static void test_steam_abi_and_join() {
    std::printf("steam ABI layout and [R18-STEAMJOIN] lobby join\n");
    check("SteamIdentity is 136 bytes", (int)sizeof(TestSteamIdentity), 136);
    check("SteamNetMsg::data @ 0", (int)offsetof(TestSteamNetMsg, data), 0);
    check("SteamNetMsg::size @ 8", (int)offsetof(TestSteamNetMsg, size), 8);
    check("SteamNetMsg::peer @ 16", (int)offsetof(TestSteamNetMsg, peer), 16);
    check("SteamNetMsg::channel @ 192 (0xC0)", (int)offsetof(TestSteamNetMsg, channel), 192);
    check("SteamNetMsg::flags @ 196 (0xC4)", (int)offsetof(TestSteamNetMsg, flags), 196);

    MockSteamWorld w;
    const uint64_t host = 76561198000000001ULL;
    const uint64_t guest = 76561198000000002ULL;
    // Lobby 1: refused; Lobby 2: self-owned; Lobby 3: real Host lobby
    w.lobbies.push_back(MockLobby{101, host, 4 /*Full*/, {host}});
    w.lobbies.push_back(MockLobby{102, guest, 1, {guest}});
    w.lobbies.push_back(MockLobby{103, host, 1, {host}});

    check("pre-join GetLobbyOwner returns 0 for non-member",
          (int)(w.GetLobbyOwner(103, guest) == 0), 1);

    uint64_t lobby = 0, peer = 0;
    check("guest skips refused & self lobbies and joins real host lobby",
          GuestTryJoin(w, guest, &lobby, &peer) ? 1 : 0, 1);
    check("guest joined lobby 103", (int)lobby, 103);
    check("guest linked to host", (int)(peer == host), 1);
    check("guest left self-owned lobby 102", w.leaveCalls, 1);
    check("guest sent initial KA", w.kaSends, 1);

    // Simulate Host recreating lobby after Guest disconnects/times out:
    // Guest leaves dead lobby 103 and re-searches to find new lobby 204.
    w.LeaveLobby(lobby, guest);
    lobby = 0; peer = 0;
    w.lobbies.clear();
    w.lobbies.push_back(MockLobby{204, host, 1, {host}});
    check("guest reconnects to recreated host lobby 204",
          GuestTryJoin(w, guest, &lobby, &peer) ? 1 : 0, 1);
    check("guest now in lobby 204", (int)lobby, 204);
}

static void test_steam_host_wait_and_cooldown() {
    std::printf("steam host >20s wait and hung-member cooldown\n");
    const uint64_t host = 1, guestA = 2, hungGuest = 3;
    uint32_t now = 1000;
    uint32_t lastRx = now;
    uint64_t peerId = 0;
    std::unordered_map<uint64_t, uint32_t> droppedUntil;

    auto coolingDown = [&](uint64_t id) {
        auto it = droppedUntil.find(id);
        if (it == droppedUntil.end()) return false;
        if ((int32_t)(now - it->second) >= 0) { droppedUntil.erase(it); return false; }
        return true;
    };

    // Host waits 45 seconds before Guest joins: lastRx MUST be reset on accept.
    now += 45000;
    peerId = guestA;
    lastRx = now;
    check("host does not immediately time out guest after 45s wait",
          (int)((now - lastRx) > 20000), 0);

    // Silence timeout uses 5s cooldown; BYE/fail uses 60s cooldown.
    now += 21000;
    check("host detects >20s silence", (int)((now - lastRx) > 20000), 1);
    droppedUntil[peerId] = now + 5000;
    peerId = 0;
    check("timed-out guest is in short cooldown immediately", coolingDown(guestA) ? 1 : 0, 1);
    now += 5000;
    check("timed-out guest clears cooldown after 5s (no 60s blackout)", coolingDown(guestA) ? 1 : 0, 0);

    // Hung member dropped by session-failed callback stays on 60s cooldown.
    droppedUntil[hungGuest] = now + 60000;
    now += 20000;
    check("hung member still blocked at 20s (no flap)", coolingDown(hungGuest) ? 1 : 0, 1);
    now += 40000;
    check("hung member unblocked after 60s", coolingDown(hungGuest) ? 1 : 0, 0);
}

// ---------------------------------------------------------------------------
// 2. Portal / Fall / Lift-Ride / Echo detector state machine tests
// ---------------------------------------------------------------------------
struct PortalDetector {
    bool hasPrev = false;
    double prevX = 0, prevY = 0, prevZ = 0;
    double prevRunMove = 0;
    int prevMoveMode = -1;
    bool fallActive = false;
    double fallStartZ = 0;
    bool followFalling = false;
    double echoUntil = 0;
    bool pend = false;
    double pendX = 0, pendY = 0, pendZ = 0;
    double pendAt = 0;
    int sends = 0;
    int skipRide = 0;
    int skipCont = 0;
    int skipBounce = 0;

    void Reset() {
        hasPrev = false;
        prevRunMove = 0;
        prevMoveMode = -1;
        fallActive = false;
        followFalling = false;
        echoUntil = 0;
        pend = false;
    }

    void OnFollowStart(double nowW) {
        echoUntil = nowW + 6.0;
        followFalling = true;
        pend = false;
        fallActive = false;
    }

    void Sample(double nowW, double dt, double x, double y, double z,
                int moveMode, double speed, bool nearBeacon) {
        const double dx = x - prevX, dy = y - prevY, dz = z - prevZ;
        const double jumpDist = hasPrev ? std::sqrt(dx * dx + dy * dy + dz * dz) : 0.0;
        const bool falling = (moveMode == 3);
        auto standingMode = [](int m) { return m == 1 || m == 2 || m == 4; };
        const bool standing = standingMode(moveMode) && standingMode(prevMoveMode);
        prevMoveMode = moveMode;

        bool riding = false;
        const bool runMove = hasPrev && !falling && jumpDist > 1500.0;
        if (runMove && prevRunMove > 1500.0) riding = true;
        prevRunMove = (hasPrev && !falling) ? jumpDist : 0.0;

        const bool continuous = speed * dt * 1.6 >= jumpDist;
        const bool teleported = (jumpDist > 2500.0 && !riding && !continuous);
        if (jumpDist > 2500.0 && !teleported) {
            if (riding) ++skipRide;
            else ++skipCont;
        }

        if (followFalling && standing && nowW >= echoUntil) followFalling = false;
        const bool maySend = (nowW >= echoUntil) && !followFalling;

        bool landedDrop = false;
        if (falling && (!fallActive || teleported)) {
            fallActive = true;
            fallStartZ = (teleported || !hasPrev) ? z : (prevZ > z ? prevZ : z);
        } else if (falling && fallActive) {
            if (z > fallStartZ) fallStartZ = z;
        }
        if (!falling && fallActive && moveMode >= 0) {
            fallActive = false;
            const double drop = fallStartZ - z;
            landedDrop = (drop > 1200.0) && !teleported;
        }

        if (maySend && !nearBeacon && (teleported || landedDrop)) {
            if (pend) ++skipBounce;
            pend = true;
            pendX = x; pendY = y; pendZ = z;
            pendAt = nowW;
        } else if (pend) {
            const double pdx = x - pendX, pdy = y - pendY, pdz = z - pendZ;
            const double pd = std::sqrt(pdx * pdx + pdy * pdy + pdz * pdz);
            if (riding && maySend) {
                pend = false;
            } else if (!maySend || pd > 1500.0) {
                pend = false;
                ++skipBounce;
            } else if (standing && (nowW - pendAt) >= 1.0) {
                pend = false;
                ++sends;
            }
        }
        prevX = x; prevY = y; prevZ = z;
        hasPrev = true;
    }
};

static void test_portal_detector() {
    std::printf("portal / fall / lift-ride / echo detector\n");

    // 1. Hub lift ride: 0 velocity, mode=1, repeated 2600 uu vertical steps -> 0 sends
    {
        PortalDetector d;
        double t = 10.0, z = 0.0;
        d.Sample(t, 0.5, 0, 0, z, 1, 0.0, false);
        for (int i = 0; i < 6; ++i) {
            t += 0.5; z += 2600.0;
            d.Sample(t, 0.5, 0, 0, z, 1, 0.0, false);
        }
        t += 0.5; d.Sample(t, 0.5, 0, 0, z, 1, 0.0, false);
        t += 0.5; d.Sample(t, 0.5, 0, 0, z, 1, 0.0, false);
        t += 0.5; d.Sample(t, 0.5, 0, 0, z, 1, 0.0, false);
        check("hub lift ride sends 0 portal jumps", d.sends, 0);
        check("hub lift ride skips >= 5 samples as ride", d.skipRide >= 5 ? 1 : 0, 1);
    }

    // 2. Real 4000 uu fall: 0 sends mid-air, 1 send after 1s standing at bottom
    {
        PortalDetector d;
        double t = 10.0;
        d.Sample(t, 0.5, 0, 0, 4000, 1, 0.0, false);
        d.Sample(t + 0.5, 0.5, 0, 0, 3000, 3, 2000.0, false);
        d.Sample(t + 1.0, 0.5, 0, 0, 1500, 3, 3000.0, false);
        check("mid-air fall sends 0 jumps", d.sends, 0);
        d.Sample(t + 1.5, 0.5, 0, 0, 0, 1, 0.0, false); // landed -> pend armed
        check("landing tick arms pend without immediate send", d.sends, 0);
        d.Sample(t + 2.0, 0.5, 0, 0, 0, 1, 0.0, false);
        d.Sample(t + 2.5, 0.5, 0, 0, 0, 1, 0.0, false); // >= 1.0s standing -> send
        check("4000 uu fall sends exactly 1 jump on landing", d.sends, 1);
    }

    // 3. Follower echo suppression (fast travel / portal follow -> no bounce-back)
    {
        PortalDetector d;
        double t = 20.0;
        d.Sample(t, 0.5, 0, 0, 0, 1, 0.0, false);
        d.OnFollowStart(t);
        // Follower teleported 10000 uu away, falls, lands
        d.Sample(t + 0.5, 0.5, 10000, 0, 500, 5, 0.0, false);
        d.Sample(t + 1.0, 0.5, 10000, 0, 200, 3, 600.0, false);
        d.Sample(t + 1.5, 0.5, 10000, 0, 0, 1, 0.0, false);
        d.Sample(t + 7.0, 0.5, 10000, 0, 0, 1, 0.0, false);
        d.Sample(t + 8.5, 0.5, 10000, 0, 0, 1, 0.0, false);
        check("follower landing never echoes jump back", d.sends, 0);
    }

    // 4. Level load Reset(): clears prev position so new map spawn is not a portal jump
    {
        PortalDetector d;
        d.Sample(10.0, 0.5, 50000, -100000, -40000, 1, 0.0, false);
        d.Reset();
        d.Sample(15.0, 0.5, 0, 0, 0, 1, 0.0, false);
        d.Sample(16.0, 0.5, 0, 0, 0, 1, 0.0, false);
        d.Sample(17.0, 0.5, 0, 0, 0, 1, 0.0, false);
        check("level load Reset prevents cross-map phantom portal jump", d.sends, 0);
    }
}

int main() {
    test_steam_abi_and_join();
    test_steam_host_wait_and_cooldown();
    test_portal_detector();
    std::printf("\nstate_machines: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
