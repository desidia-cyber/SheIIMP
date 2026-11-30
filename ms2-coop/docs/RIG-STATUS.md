# Rig status — what has been seen working on the two-client rig

The one place to check before saying a feature "works". Update it in the same commit as the
fix or the test run that changes a row.

- **Rig:** `G:\Games\_MS2-new-a` (host) and `_MS2-new-b` (guest), one PC, LAN UDP, test save
  `Savegame #5` (all shells, full map). Run logs live in `local\lab\<stamp>-<tag>\`.
- **Evidence** names the run folder. "Counter" means a `sync-*.txt` counter was non-zero
  (the lane fired and applied); "log" means a specific line was read in `native-*.log`;
  "shot" means a screenshot was checked.
- Last full update: 2026-11-30 (v1.1.3).

Status values:

| Status | Meaning |
|---|---|
| **Verified** | Seen syncing in both directions (or in the only direction that exists) on the rig |
| **Partial** | Seen working, but only one direction, only a forced/lab path, or with a known defect |
| **Code only** | Code exists, never seen firing on the rig |
| **Not synced** | No sync code; each player has their own copy |

## Players

| Feature | Status | Evidence / gaps |
|---|---|---|
| Puppet position, locomotion, facing | Verified | Every run (`ready=1 peerready=1`, `puppetpos`) |
| Shell body, weapons, look | Verified | `peerbody`/`peerwpn`/`lookapplied` match in sync files; R8 shells report |
| Ranged shots, transformations, clones | Verified | Counter `fx prj/xform/cln` A→B: `r10_ranged_xform_clone_v2` |
| Lute play, slide/skydive rotation | Verified | Counter `fx lute/srot`: `bugfix_verify2` |
| Photomode freeze | Verified | Counter `fx pm`: `r10_4feat_v2` |
| Harden / ability lane | Partial | Counter `partb abl` in 2 runs (`bugfix_verify2`); Seal state only by eye |
| Wall squeeze pose | Code only on this rig | `wall` counters never non-zero since R10; last proven in R8 (`r8wall-real1`, old rig) |
| Grabs / finishers | Partial | Counter `fx grb` in 2 runs (`bugfix_verify2`); not checked by screenshot |
| Attached Niagara VFX | Code only | `fx vfx` never non-zero in any run |

## Combat and enemies

| Feature | Status | Evidence / gaps |
|---|---|---|
| Hits on enemies (HitHook) | Verified | Counter `hithook rx/applied/react` in 16+ runs, last `audit_restart_final` |
| 2P hitstun on the partner's enemy | Verified | `r10_hitstun` series |
| Enemy ownership / mirror | Verified | Counter `enemy taken` in 58 runs; enemy sync fix in v1.1.2 |
| Enemy drops and currency | Verified | Counter `drops rolled/sent/got`, last `audit_npcboss` |
| Difficulty scaling 150% / 100% | Verified | Counter `bscale scaled` in 57 runs |
| Enemy-affecting abilities (marks, stuns, time stop) | Not synced | — |

## Bosses

| Feature | Status | Evidence / gaps |
|---|---|---|
| Boss spawn, mirror, death, shared drops | Verified (lab spawn) | All 34 boss/miniboss classes spawned with `bossspawn` on both, killed on host, mirrored death on guest: `r10_34boss_6quest`, `r10_34boss_v2`, `r10_34boss_openarena` |
| Boss phase 2 / 3 | Verified (forced) | Guest log `APPLIED phase 2` on 10 classes and `phase 3` on 4 (HeadBoss, Hexapod, LadyOfTheWoods, Monolith) in `r10_34boss_openarena`; phases were forced by lowering HP, and 2 applies failed in that run |
| Guest hits on the host's boss | Verified | `BOSSDMG_OFF.txt` fix, `r10_bossfight_*` |
| Boss HP bar on the guest | Partial | Lags the host by more than 10 s (nhp lane) |
| Real arena flow: walk-in trigger, fog wall pull, intro cinematic, boss beacon | Partial | Fog-wall pull counter `partb pulls` in 13 runs; the bosses above were spawned in the open world, not fought in their arenas. Intro cinematic fault (exe+0x5472dd2) is still swallowed |

## World

| Feature | Status | Evidence / gaps |
|---|---|---|
| Doors (hub, double door) | Verified | `door_on`, `door_on_camp`, `DOORLOAD_OFF` fix |
| Locked dungeon door, key tombstones, lock gate | Verified | `r11_mech5`..`r11_mech7` (logs) |
| Lifts, drawbridge, circle elevator | Verified | Counter `partb pzl`, `r11_mech2`..`r11_mech4` |
| FC elevator | Verified | `r11_mech6` |
| Grand_Elevator_02 | Verified | `r11_mech9` |
| Snow elevator | Code only | Same `TriggerLift` path as Grand_02, never reached on the rig |
| Bell bridges | Code only | Re-arm + echo guard added in R11, no bell found in tours |
| Button stone gate | Verified (one direction) | Host→guest, `r11_mech6` (log) |
| Electric stone gate | Verified (one direction) | Guest→host `r11_mech7`; host→guest is the same code, not re-run |
| Pressure plates (tomb) | Verified | Press/release both ways, `r11_mech10`, `r11_mech11` |
| Breakables | Verified | Counter `brk applied`, last `r11_mech4` |
| Chests | Code only on this rig | `chest applied/loot` non-zero only once, `20261025-104852-merged-visual` (old rig) |
| World-state flags (ws / ws2) | Verified | Counter `ws peer`, `ws2 applied` in 44+ runs |
| TombZone dungeon variant | Partial | Counter `partb dng` in 2 runs (`r10_gaps_close_v3`) |
| Thestus night mode | Partial | Counter `partb nm` in 4 runs, last `rig` 2026-11-27 |
| NG+ guard | Code only | `partb ngp` never non-zero |

## Quests, NPCs, cinematics

| Feature | Status | Evidence / gaps |
|---|---|---|
| Quest stages + late-join catch-up | Verified | R9 quest report, `quest-stages.ps1` |
| Dialogue listener + choice vote | Partial | Counter `dlg vote`, `vote nice` in 7 runs; a real NPC conversation never starts in the test save (`StartDialogue Success=0`) |
| Dialogue keep-alive | Verified | `DLGPEEK_OFF` fix, 2026-11-29 |
| Cinematic replay + skip vote | Verified | Counter `cine replay`, `cinesync n` in 13 runs; `SKIPVOTE_OFF`, `CINEECHO_OFF` fixes |

## Death and travel

| Feature | Status | Evidence / gaps |
|---|---|---|
| Solo death, debuff, respawn | Verified | `death-chain.ps1`, counter `death peerwr` in 11 runs |
| Party wipe reset | Verified | R6/R8 death reports |
| Lost gloom (death spoils) | Partial | Counter `money spoil/appeared` in 32 runs; `collected` never non-zero |
| Host fast-travel follow | Verified | R11, with 20 s post-death exclusion |
| Guest-led fast travel | Not synced | Guest travels alone |
| Guest beacon cleanse → host | Code only | No host/guest check in code, never run |
| Mether's Breath | Not synced | Only the Ova count is synced |

## Never tested at all

- Two real machines over Steam P2P (the rig is one PC on LAN).
- A human playing through a real area start to finish.
- A brand-new game (all door/ws tests use `Savegame #5`).
