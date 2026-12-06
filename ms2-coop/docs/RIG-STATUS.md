# Rig status — what has been seen working on the two-client rig

The one place to check before saying a feature "works". Update it in the same commit as the
fix or the test run that changes a row.

- **Rig:** `G:\Games\_MS2-new-a` (host) and `_MS2-new-b` (guest), one PC, LAN UDP, test save
  `Savegame #5` (all shells, full map). Run logs live in `local\lab\<stamp>-<tag>\`.
- **Evidence** names the run folder. "Counter" means a `sync-*.txt` counter was non-zero
  (the lane fired and applied); "log" means a specific line was read in `native-*.log`;
  "shot" means a screenshot was checked.
- 2026-12-06: diff-review fixes rig-verified with `ms2-coop/review-fixes-lab.ps1` (run `20261206-*-review_fixes8`, 12/12 PASS). Not rig-verifiable here: Steam relink cooldown (no Steam on the rig), F9 focus-loss key release, solo XInput poll throttle.
- Last full update: 2026-12-02 (r16 full gap-closure & visual-proof pass, runs `20261202-*-r16_batch*`; earlier r13–r15 runs `20261201-*`).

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
| Harden / ability lane | Verified | Fixed `coop_puppet.cpp::SetRate` overwriting Harden freeze (`partb::IsHardenFrozen()`). Verified `partb: puppet Harden FREEZE (SetPlayRate=0.0)` → `UNFREEZE (SetPlayRate=1.0)` on Guest B (`abl:2`, `seal:ID_Seal_Default_C`) with screenshots: `r16_batch3` |
| Wall squeeze pose | Verified | Guest squeezes through a real gap, host puppet plays `A_Shared_Traversal_SqueezeThrough`: `r12_world5b` (log + shot) |
| Grabs / finishers | Verified (both ways) | Host riposte on BigBottle replayed on the guest (`fx_grabs: replayed finisher/grab`), screenshot shows the puppet riposting: `r12_world7`. Guest riposte replayed on the host: `r12_rev1`. Fixed in r12: a boss both clients spawned had different keys and the grab was dropped (`[R12-GRABCLASS]`, kill switch `GRABCLASS_OFF.txt`) |
| Attached Niagara VFX | Verified (both ways) | `vfx 8/8` host→guest (weapon trails, riposte blood, blizzard): `r12_world7`; `vfx 5/5` guest→host (heal aura, riposte blood, blizzard, pollen): `r12_rev1`. Fixed in r12: the game calls `SpawnSystemAttached` natively, so the ProcessEvent hook never fired; the native entry is now wrapped (`[R12-VFXNATIVE]`, kill switch `VFXNATIVE_OFF.txt`), and an effect the guest never loaded is now loaded (`[R12-VFXLOAD]`) |

## Combat and enemies

| Feature | Status | Evidence / gaps |
|---|---|---|
| Hits on enemies (HitHook) | Verified | Counter `hithook rx/applied/react` in 16+ runs, last `audit_restart_final` |
| 2P hitstun on the partner's enemy | Verified | `r10_hitstun` series |
| Enemy ownership / mirror | Verified | Counter `enemy taken` in 58 runs; enemy sync fix in v1.1.2 |
| Enemy drops and currency | Verified | Counter `drops rolled/sent/got`, last `audit_npcboss` |
| Difficulty scaling 150% / 100% | Verified | Counter `bscale scaled` in 57 runs |
| Enemy-affecting abilities (marks, stuns, time stop, stasis) | Verified (rig + fix) | Implemented `[R16-ENEMYABL]` (`eab`/`eabev` lanes, kill switch `ENEMYABL_OFF.txt`) syncing Smert Time Stop (`BP_Smert_TimeStop_AI_C`), Harros Stone Stun (`GA_StoneStun_Handler_C`), Stasis (`GA_StasisHandler_C`), and Marks/Status Effects (`GA_ShellAbility_InflictEffect_C`, `GE_Fragile`/`Perforation`/`Poison`/`Weak`) across both persistent and runtime-spawned enemies (`spawnAlias` + class/proximity fallback). Verified all 4 types applying & clearing cleanly on Guest B (`eab:3/0/1`, `geOk=1`) with screenshots: `r16_batch3` 2026-12-06 review fix: applied states remember the actor they froze, are restored on that same actor when the peer ends them, and are undone when the peer goes silent >3 s (disconnect), restarts or the world resets; the nearest-of-class fallback can no longer bind two peer tails to one enemy. Rig `review_fixes8`: TimeStop applied on B → `partbtest peer_mute 7` → `cleared kind=1 ... (td=1.0, peer silent)`, td back to 1.000 → re-applied on resume → A `eab clear` → `cleared ... (peer ended)` on the same actor |

## Bosses

| Feature | Status | Evidence / gaps |
|---|---|---|
| Boss spawn, mirror, death, shared drops | Verified (lab spawn) | All 34 boss/miniboss classes spawned with `bossspawn` on both, killed on host, mirrored death on guest: `r10_34boss_6quest`, `r10_34boss_v2`, `r10_34boss_openarena` |
| Boss reward (gloom) shared | Verified (both ways) | A real boss pays its reward outside the drop roll, so the partner got nothing (Lady: host +11321, guest +0, `r12_arena3`). Now the side whose game paid sends it: host kill on the Lady, guest wallet 5557→16878 in the same second: `r12_verify2`. Guest killing blow on HeadBoss paid only the guest (`r12_verify2`); now the side whose game paid sends it (`[R12-BOSSLOOT2]`): guest killing blow on HeadBoss, guest paid 11321 and sent it, host wallet 5557→16878, the host's own +11321 recognised as the grant and not sent back: `r12_gkill3`. Kill switches `BOSSLOOT_OFF.txt`, `BOSSLOOT2_OFF.txt` |
| Boss death at low HP | Verified | A boss at 0.0001–0.01 HP was counted dead by the mod but not by the game: the death was mirrored twice and nobody was paid (`r12_arena1`). The dead threshold is now 0.0001 (`[R12-DEADHP]`, kill switch `DEADHP_OFF.txt`) |
| Boss phase 2 / 3 | Verified (forced) | Guest log `APPLIED phase 2` on 10 classes and `phase 3` on 4 (HeadBoss, Hexapod, LadyOfTheWoods, Monolith) in `r10_34boss_openarena`; phases forced by lowering HP. The 2 failed applies (BigBottle) were a stale damage cache `TempBossHealthCalc`: fixed in r12 (`SyncTempHealth`, kill switch `BOSSTEMP_OFF.txt`); BigBottle hit for real to 72%, then phase 2 on host and guest: `r12_world6` |
| Guest hits on the host's boss | Verified | `BOSSDMG_OFF.txt` fix, `r10_bossfight_*`. Real HeadBoss arena, phase 3: guest hits 0.020→0.014→0.007→0.001 applied on the host and mirrored back (`r12_gkill2`); guest killing blow → host `startDeath ok=1` (`r12_gkill3`) |
| Host lists a freshly spawned boss | Verified | The object index's class-descendant cache was invalidated by class COUNT; one class added and one emptied in the same interval left it stale, and the host's `FindAllOf("Character")` never returned the HeadBoss: the two clients ran separate bosses (`r12_gkill`). Now cleared on every class change (`[R12-DESCGEN]`, kill switch `DESCGEN_OFF.txt` next to the dll); the HeadBoss mirrored on the guest at once: `r12_gkill2` |
| Boss HP bar on the guest | Verified | Real Dwarf, landed hits both ways: host hit 1.000→0.997 seen on both clients in the same 1–2 s `bossdump` sample; guest hit 0.997→0.993 likewise: `r12_rev3` (host-hit repeat: `r12_rev2`). The >10 s lag from r10 is gone (the `[R10-BOSSFIGHT]` HP-point epsilon) |
| Boss fight start on the partner (bar, fight camera) | Verified (fix) | Owner report + `r13_dup3` shots: the host had the "Droeg, the Conqueror" bar, the guest stood next to its mirrored copy with no bar (aggro=0: a mirror-driven copy never perceives anyone). Each side now lists the bosses its own game aggroed (`bfa`); the partner calls the game's `StartFight()` and calls `StopFight()` 4 s after the list drops it (`[R13-BOSSAGGRO]`, kill switch `BOSSAGGRO_OFF.txt`, lab verb `bossfn <Function>`): guest bar shown, cleared when the host left: `r13_aggro`, `r13_aggro2`, `r13_aggro3` |
| Enemy overhead health bars on mirrored hits | Verified (fix) | `SetHealthNorm()` writes `SpartaHealthSet.Health` directly without firing `OnDamageReceived`, leaving `BPC_EnemyHealthWidget_C` stale. `NotifyEnemyHealthBar()` now looks up `BPC_EnemyHealthWidget_C` via `GetComponentByClass` (with `FindAllOf` fallback), sets `HasEverBeenDamaged=true`, and calls `OnDamageTaken(HealthComponent, dmg, Instigator, {})`. Verified on rig (`brage_verify4`): Host A hit `BP_Brigand_Crossbow_C` for `70.0` → Guest B logged `healthbar: notified BP_Brigand_Crossbow_C_... OnDamageTaken(70.0, 1.000->0.533) ok=1` |
| Puppet damage baseline (no doubled/phantom damage) | Verified (fix) | `PuppetDamage()` previously charged `(1.0 - hp)` whenever `OwnsPuppetHealth(hp)` missed, and `WritePuppetBody()` skipped updating `g_wroteNorm` if `ShellHealth` failed after `Health` succeeded—echoing an injured peer's own missing HP back as a massive hit. Fixed to charge `(PuppetBaselineHealth() - hp)` and restore to baseline; `hpOk` is now independent of `ShellHealth`. Verified on rig (`brage_verify2`, `brage_verify3`, `brage_verify4`): `0` phantom hits across runs, and `pdtest` forwards exact delta (`base 1.000 -> hp 0.900`, `0.100`) |
| Lethal hits on the partner's puppet | Verified (fix) | 2026-12-06: a hit taking the puppet to <= 0.05 HP (or killing it) used to be dropped (main.lua's floor), so a low-HP partner survived it, and the puppet could die in our world. Now the hit hook tops the puppet up before an enemy hit lands, measures the hit, restores the baseline and sends it via `pd` (the partner's world decides the death); `PuppetDamage` keeps a near-zero/dead fallback for HITHOOK_OFF. The body baseline now follows every successful Health write. Rig `puppet_lethal2` (`ms2-coop/puppet-lethal-lab.ps1`, 6/6): `pdtest 0.02` → B `1.000 -> 0.020`; B at 0.2 + simulated 0.5 hit → A `LETHAL for the friend`, puppet stays 0.200 alive, B `killed by the peer's enemy: startDeath ok=true`, A puppet plays the death clip, then `alive again` on respawn; a REAL Brigand hit on the puppet at the camp with B at 0.15 → `hit 0.222 -- LETHAL` → B killed. No local puppet death in either run |
| Real arena flow: walk-in trigger, fog wall pull, intro cinematic, boss beacon | Verified (5 arenas) | Real Dwarf arena: walk-in trigger, intro cinematic held on both (`PASS cinematic lock`), fight: `r12_boss1`. Arena trigger + cinematic + guest spawn replay + HP mirror + phase on the guest: MothKnight (`r12_arena1`), HeadBoss (phase 3, `r12_arena3`, `r12_verify2`), Lady of the Woods (real kill, phase 3, `r12_arena3`, `r12_verify2`), Dwarf (phase 2, `r12_arena3`). HeadBoss was missing on the guest because its spawner is 9000+ away from the arena trigger; spawner range raised to 15000 (`[R12-SPAWNRANGE]`, kill switch `SPAWNRANGE_OFF.txt`). Two more arena triggers in the test save hold no boss in this story state. The other arenas (Hexapod, Monolith, BigBottle, final boss…) were not walked. The intro-cinematic fault at exe+0x5472dd2 only happens with `-nosound` (a sound list is empty); with sound it does not fault: `r12_cinesound`. It is a rig artifact. Under `-nosound` the fault can also leave the guest with no HUD and no control after the replay ends (`r12_rev2`); run boss tests with `MS2_SOUND=1` |

## World

| Feature | Status | Evidence / gaps |
|---|---|---|
| Doors (hub, double door) | Verified | `door_on`, `door_on_camp`, `DOORLOAD_OFF` fix |
| Locked dungeon door, key tombstones, lock gate | Verified | `r11_mech5`..`r11_mech7` (logs) |
| Lifts, drawbridge, circle elevator | Verified (fix) | Counter `partb pzl`, `r11_mech2`..`r11_mech4`. `BP_HubLift_C` now uses per-lift late-stream reconciliation (`gLiftReconciled`, cleared on re-stream/world change) instead of a one-shot boot flag; verified Host A `lifttest` → Guest B `PASS lift BP_HubLift_C_... followed the peer to floor 1 (cabin z -42570 -> -40194, travel 2376, applied 1, fail 0)` (`brage_verify3`, `brage_verify4`) 2026-12-06 review fix: `wl` advertises only lifts streamed in on the sender, and the guest's late-stream reconcile only follows a peer entry seen in the last 3 s (a stale floor used to yank the guest's lift). Rig `review_fixes8`: `lifttest` → B `PASS lift` (regression) |
| FC elevator | Verified | `r11_mech6` |
| Grand_Elevator_02 | Verified | `r11_mech9` |
| Snow elevator | Verified (both ways) | Host→guest `r12_world1`; guest→host `r16_batch1` (Guest B `TriggerLift` → Host A `partb: replayed BP_Grand_Elevator_Snow_C::TriggerLift() ok=1`, `IsMoving=1 AtOrigin=0` on both, shots) |
| Bell bridges | Verified (both ways) | Guest→host `r12_world3`; host→guest `r16_batch1` (Host A `MoveBellToOneSide` → Guest B `partb: replayed BP_BellBridgeActivator_C::MoveBellToOneSide`, before/after shots showing the bell swinging on Guest B) |
| Button stone gate | Verified | Host→guest `r11_mech6`; guest→host `r12_world1` |
| Electric stone gate | Verified | Guest→host `r11_mech7`; host→guest `r12_world1` |
| Pressure plates (tomb) | Verified | Press/release both ways, `r11_mech10`, `r11_mech11` |
| Late-streamed puzzles & lifts (`[R17-LATESTREAM]`) | Verified (fix) | A peer change to a plate, hidden wall, attack bridge, Vlas cage or partb lift whose actor is not streamed in here used to be dropped (and a plate that streamed in "not pressed" echoed "released", closing the peer's wall). The latest state is now kept per actor and applied 2 s after it streams in; our own sampling of it waits. Rig `late_stream2` (`ms2-coop/late-stream-lab.ps1`, partner-follow off so A stays far): Guest B rides the FC lift → Host A `not streamed in here -- kept`, A tp there 63 s later → `late-stream apply ... kind=4 val=1` + `TriggerMovingActor(TopLevelLever=1)`, both end `IsMoving=0 AtTop=1`, no echo. Guest B presses the tomb plate → A kept it, entered the tomb 33 s later → `late-stream apply ... kind=1 val=1` + `RaiseWall`, no `released` from A, no `CloseWall` on B. faults=0. Beacons: the checkpoint was found on A while far (beacons stay loaded), so the beacon late path (same rule) was not exercised. Hidden wall / bridge / cage share the code path but were not walked. Kill switch `LATESTREAM_OFF.txt` |
| Breakables | Verified | Counter `brk applied`, last `r11_mech4` |
| Chests | Verified | Host→guest `r12_world3`, guest→host `r12_world9` (`PASS chest`: lid replayed, `TimesUsed`, loot). A lab `face` teleport needs ~6 s to settle before the interact, or the game answers "falling" / "Failed Line of Sight Check" |
| World-state flags (ws / ws2) | Verified | Counter `ws peer`, `ws2 applied` in 44+ runs |
| TombZone & other dungeon variants | Verified | Both players entered `LI_Tomb_Layout_28` together (`r13_s4`, `r14_batch1b` shots), Lonesome Spire (`Event_Brig_BlackMarket`), and non-TombZone `BP_LevelInstanceSelector_Proximity_C` (`Event_Forest_Vlas_1_2` at `38335 -168901 -44360`, identical Vlas encounter on both with side-by-side shots: `r16_batch2`, `r16_batch3`) |
| Data layers (all 107) | Verified | `arealayers` compared across Hub, `LI_Tomb_Layout_28`, Lonesome Spire, and Final Level: `107/107` identical, `0` diffs (`r14_batch1`, `r14_batch1b`, `r14_batch3_4`) |
| Hordes & non-proximity spawners (`BP_Horde_Brigand_C`, `BP_Spawner_C`) | Verified | Real horde pack (`BP_Horde_Brigand_C`) + non-proximity `BP_Spawner_C` (`BP_Hutchback_C`) mirrored on both; host and guest hits synced both ways (`hp=0.611`, `hp=0.757` identical on A & B): `r14_batch2` (shots) |
| Posture break, stagger & execution indicator | Verified (rig + fix) | `[R14-POSTURE]` `BreakDamage` forwarding (`r14_batch5`, kill switch `POSTURE_OFF.txt`) + `[R16-POSTURE]` live posture-break & `SpawnRiposteIndicator` sync to mirrored enemies (`pst:1`, kill switch `POSTURESYNC_OFF.txt`). Rig-verified with glowing red execution indicator visible on Guest B's screen (`r16_batch3`, shot) |
| Final Boss arena, 3-core cleanse, Zmey fight, kill & ending cinematic | Verified (rig + fix) | Cleansing all 3 `BP_FC_CorruptionCore_C` actors on Host A syncs `Cleansed`, `ClensedCores`, `AllCorruptionCoresClensed`, and `BPSO_FC_TarRoots_C` (`T1/T2/T3/Center`) live (`[R15-FINALBOSS]`, `r15_finalboss_v2`). Zmey kill (`r16_batch6_zmey_end_and_vlas`, `MS2_SOUND=1`, shots): `LS_FinalBoss_Intro` lockstep → `BP_FinalBoss_C` mirrored + boss bar → Host A kill → Guest B mirrored death + **+100,000 gloom** paid once (`[R13-BOSSDUP]`/`[R13-BOSSDUP2]`) → **`LS_FinalBoss_Outro_02` ending cinematic played frame-identically in lockstep on both A and B** |
| Map objectives & markers (`BPSO_WordMapObjective_C`) | Verified (rig + fix) | Added `BPSO_WordMapObjective_C` (`Visible`, `Revealed`, `Completed`, `ShowArea`) to store-A sync (`[R16-MAPSYNC]`, kill switch `MAPSYNC_OFF.txt`) with live `RevealObjective()`/`CompleteObjective()`/`ShowArea()` replay and `PlayedRevealScript=true`. Rig-verified `ws apply live BPSO_WordMapObjective_C.Visible` & `.Revealed` ok on Guest B (`r16_batch3`) |
| Vendors & shop stock (`BPSO_ShopData_C`, `UpdateSaveData`) | Verified (rig + fix) | Added `[R16-SHOPSYNC]` (`shp` lane hooking `BP_ShopHandlerBase_C::UpdateSaveData`, kill switch `SHOPSYNC_OFF.txt`) + `BPSO_ShopData_C.StolenItems` store-A sync. Rig-verified Host A purchase & theft on `BP_ShopHandler_Maps_C` synced live to Guest B (`shp:0/1`, `stolen=1`, `PASS store A2: BPSO_ShopData_C.StolenItems`: `r16_batch1`, shots) 2026-12-06 review fix: `UpdateSaveData` TradeItem FNames were read/written at +0x08 (the FWeakObjectPtr), so a real purchase never synced (the lab wrote at the same wrong offset). Offsets now come from reflection (`TradeItem=8 TradeQuantity=48 -> pkg@16 asset@24`). Purchases for a shop not loaded here are queued and flushed at 1 Hz; the receive seq is no longer reset on our level loads. Rig `review_fixes8`: A real purchase → A `local purchase ... item=/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C` → B `synced purchase` (rx=1); unknown shop stays queued (`1 pending`); queued purchase applied by flush (`0 pending`). Not seen: the stream-out/return path with a real purchase (the rig's Hub shops stream out on both clients once a player leaves) |
| Unfound Path (Ova + Final Staircase) | Verified (rig + fix) | World Ova (`BPSO_Ovum_C` + `ID_Ovum_C`) + `[R16-UNFOUND]` (`ufp` lane, kill switch `UNFOUND_OFF.txt`) syncing `BPC_HubEventComponent_C::OvumStairsEventBroadcasted` and `BP_FinalLvlStaircase_C::OpenStaircase()` live. Rig-verified `ufp:1/1` on both A & B (`r16_batch2`, shots) |
| Brand-new game / Prologue (empty saves) | Verified (rig + fix) | Added `AUTO_NEWGAME.txt` (`WBP_MainMenu_C::StartNewGame(slot, SkipPrologue=false)`) and `[R16-CINEHIDE]` (`CINEHIDE_OFF.txt`) to hide the partner puppet during in-game cinematics so the two player models never overlap at cinematic anchors. Both Host A (slot 0) and Guest B (slot 1) booted from completely empty save slots into `DL_PROLOGUE` (`266279 -144583 -36954`, 40 prologue actors incl. `BP_PrologueCheckpoint_C` & `BP_FinishedPrologueTrigger_C`), linked in co-op, and played the opening scene (`"YOU HATCHED HERE,"`) cleanly with a single player model (`r16_batch7_prologue`, shots) |
| Boss gates, tar barriers, arena beacons & managers (`[R15-BOSSLIVE]`) | Verified (rig + fix) | Full SDK audit of all boss/arena/barrier `BPSO_*` save objects in `coop_world.cpp` (`WsApplyOne`, live `how==0` + catch-up, kill switch `BOSSLIVE_OFF.txt`). Rig-verified live Host→Guest with before/after screenshots (`r15_bosslive`, `r15_bosslive_v3`): **`BP_TarRootGate_03_C`** (`BPSO_TarGate_C.GateClensed` → `CleanseCorruptionActor()`, tar-root wall vanished live on Guest B), **`BP_DamageStatue_C`** (`BPSO_SlayerDungeonChalice_C.SealBroken` → `ClearChains()` + `UnlockChalice()`, all 4 chains cleared + blood chalice unlocked live on Guest B without triggering teleport), and **`BP_LandingArea_Boss_C`** (`BPSO_LandingArea_Boss_C.BeaconRisen?` → `InitRisenBeacon()` + `UpdateState()`, boss beacon rose live out of the water on Guest B). Rig testing also caught & fixed a pre-existing bug where `BPSO_LandingArea_Boss_C`'s punctuation FName returned `raw=nil` by name lookup (now resolved via verified SDK offset `0x00B8`, size 1). Also wired live handlers for `BPSO_BossGate_C`, `BPSO_EvilStatue_C`, `BPSO_GrishaCage_C`, `BPSO_ShepherdSheepGate_C`, `BPSO_EridrimUnlockManager_C`, `BPSO_HutchbackBossTrigger_C`, `BPSO_CinematicDLUpdate_C`, `BPSO_PetrifiedCultistManager_C`, `BPSO_CloseAndOpenGate_C`, `BPSO_Gate_C`, `BPSO_GenessaSensor_C`, and individual `BPSO_FC_CorruptionCore_C` |
| Ranged shooting (Naylshotte ADS, muzzle VFX, projectiles, hits) | Verified | `r15_shoot3_and_cores` (shots): Verified both ways (Host A→Guest B and Guest B→Host A). Aiming syncs ADS stance (`ads=3`), firing triggers `PS_Muzzle_Nailshot_Default` VFX, replays all 8 `BP_Projectile_NailShotgun_Primary_C` pellets with exact velocity/rotation, and syncs ranged damage & kills (`9→8→7` live enemies on both) |
| Thestus night mode | Verified | Host switches night on and off, guest follows both ways (r13 pass) |
| NG+ guard | Verified | `VETOED S_ResetForNewGamePlus in active co-op`: `r12_world2` |

## Quests, NPCs, cinematics

| Feature | Status | Evidence / gaps |
|---|---|---|
| Quest stages + late-join catch-up | Verified | R9 quest report, `quest-stages.ps1` |
| Dialogue listener (real NPC) | Verified | Host talks to Shellkeeper and the hub cultist with a real interact; the guest shows the subtitle and plays the voice line, and the HUD is handed back after: `r12_dlg1`..`r12_dlg4`, `r12_vote1`, `r12_verify2`. Fixed in r12: stale subtitle (`[R12-SUBCLEAR]`), hidden HUD (`[R12-SUBHUD]`), echo loop (`[R12-DLGECHO]`), voice replayed every tick (`[R12-VOICEONCE]`), and the voice was handed to `SpawnSound2D` although it is a Wwise event; the engine faulted on every line, and after that fault every Blueprint write on the guest silently did nothing for the rest of the session (tags, gloom). Now posted through Wwise (`[R12-VOICEAK]`, kill switch `VOICEAK_OFF.txt`); `r12_verify2` has 0 faults |
| Dialogue choice vote (2+ options) | Partial | r13: the vote window opens on owner and listener for the real Weirdo (`BP_Cultist_HUB_Vratko_C`) conversation (`r13_v2`, `r13_v3`), but this save takes the greeting path with one-option nodes only; the [Yes/No] node is unreachable here. Earlier: one-option nodes no longer open a vote (`[R12-VOTEMULTI]`, kill switch `VOTEMULTI_OFF.txt`). A real 2+ option node was not reached: the only choice NPC found (`dlgscan`) is not spawned in this story state, and a forced start returns `Success=0` (`r12_scan`, `r12_vote2`..`4`). Lab-forced vote counter only |
| Dialogue / kill narrative tags → partner | Verified | Host's conversation tag `Dialogue.HubCultistTunnel.Greeted` and kill tag `CharacterId.Enemy.LadyOfTheWoods` present on the guest 3+ minutes later: `r12_verify2`. The r12_verify loss was the voice fault above, not the tag lane. Guards kept: `[R12-WQSTICK]` (a tag that does not hold is not sent back as a removal, kill switch `WQSTICK_OFF.txt`), `[R12-WQRESAVE]` (one re-apply, kill switch `WQRESAVE_OFF.txt`) |
| Dialogue keep-alive | Verified | `DLGPEEK_OFF` fix, 2026-11-29 |
| Cinematic replay + skip vote | Verified | Counter `cine replay`, `cinesync n` in 13 runs; `SKIPVOTE_OFF`, `CINEECHO_OFF` fixes |

## Death and travel

| Feature | Status | Evidence / gaps |
|---|---|---|
| Solo death, debuff, respawn | Verified | `death-chain.ps1`, counter `death peerwr` in 11 runs |
| Party wipe reset | Verified | R6/R8 death reports; inside the real Dwarf arena with the boss alive: `r13_b1`/`r13_b2` |
| Wipe respawn regroup | Verified | After a wipe the guest respawned at its own beacon, far from the host; it now teleports to the host when >3000 uu apart (`[R13-WIPETP]`, kill switch `WIPETP_OFF.txt`): `r13_b2` |
| Lost gloom (death spoils) | Verified | Guest death in co-op drops the gloom, respawn, collect restores the exact amount, the partner gets no drop: `r12_world5` |
| Host fast-travel follow | Verified | R11, with 20 s post-death exclusion |
| Guest-led fast travel | Verified | Guest travels, the host follows (`[R13-GUESTFT]`, kill switch `GUESTFT_OFF.txt`): r13 pass |
| Beacon lit → partner | Verified (both ways) | Guest's real hold lights checkpoint 1927193312; host `SetUnlocked` + `Cleanse()`, `IsCleansed`/`GetIsUnlocked` 0→1 on both: `r12_beacon3`. Host lights it, guest synced in the same second: `r12_rev1`. Fixed in r12: the old rule watched `bIsActive`, which never changes when a beacon is lit (`[R12-BEACONLIT]`, kill switch `BEACONLIT_OFF.txt`) |
| Bone portals, teleports & one-way drops | Verified (rig + fix) | Implemented `[R16-PORTAL]` (`ptp` lane in `coop_beacon_scale.cpp`, kill switch `PORTALSYNC_OFF.txt`) hooking `OnTeleportCompleted` / `OnTeleportComplete` / `OnTraversalEnd` / `OnTraversalCompleted` / `Teleport_Player` and generalizing non-beacon jumps (`>2500 uu`) and one-way drops (`dz < -1200 uu`) to pull the partner via `puppet::StartTp`. Rig-verified Host A jumping 59,476 uu to Lonesome Spire (no beacon) automatically pulling Guest B side-by-side (`ptp:0/3`, `r16_batch1`, shots) 2026-12-06 review fix: the jump baseline restarts on a new pawn and on world reset (a level/save load was read as a portal jump and teleported the partner into the old map's coordinates); the peer portal seq is no longer reset on our level loads and is not consumed while we have no pawn; send window 4 s. Rig `review_fixes8`: `partbtest portal_reset` + 6000 uu tp in the same tick → no `ptp`; a plain 6000 uu tp still sends `[R16-PORTAL]` |
| Mether's Breath | Verified (rig + fix) | Implemented `[R16-METHERSBREATH]` (`mb` lane, kill switch `METHERSBREATH_OFF.txt`) syncing `/Game/Sparta/Items/Pickups/ID_FastTravel.ID_FastTravel_C` + `GE_Unlock_FastTravel_C` + `BP_GloomSiphon_C::MethersBreathVFXHandler`. Rig-verified Host A unlock granted live to Guest B in the same second (`ID_FastTravel_C stacks=1`, `item=1 ge=1`, `mb:1/1`: `r16_batch1`) 2026-12-06 review fix: the peer grant asks the inventory first and never adds a second stack (Reset re-armed the flags on every level load). Rig `review_fixes8`: `partbtest mb_apply` stacks 0 → 1 (granted once), then 1 → 1 (no re-grant) |

## Saves, sessions, rewards (r13)

| Feature | Status | Evidence / gaps |
|---|---|---|
| Separate save slots (host WorldState_0, guest WorldState_1) and `savenow` | Verified | `[R13-SAVESLOT]`, harness `-Slots`: every r13 run |
| Save, quit, relaunch, reconnect | Verified | Dwarf killed, saved, both relaunched (`-Resume`): Dwarf stays dead on both, quest tags and beacons back: `r13_b3`, `r13_b4` |
| Quest tags across a host reload | Verified | A reload briefly drops every presence key; the guest used to delete them. A mass drop (≥3 keys and ≥half) is now held 60 s (`[R13-WQMASS]`, kill switch `WQMASS_OFF.txt`): `r13_b2` |
| Boss reward paid once | Verified (fix) | One Dwarf kill reached the guest twice (mirror + reward lane) in `r13_b4`; second grant within 60 s for the same actor is skipped (`[R13-BOSSDUP]`, kill switch `BOSSDUP_OFF.txt`): guest `granted gloom=29993` once, then `[R13-BOSSDUP] ... skipped -- already paid 1s ago`: `r13_dup2` |
| Boss reward paid once across copies | Verified (fix) | The guest's watcher took the host's roll for its own payout and sent it back under its own copy's name, so the host was paid twice (65543): `r13_aggro`. A partner grant now lifts the boss-watch baseline, and a boss pays once per class per 60 s (`[R13-BOSSDUP2]`, kill switch `BOSSDUP_OFF.txt`): both wallets 35550, the guest has the Conqueror's Reward popup and +29993 once: `r13_aggro3` |
| Version handshake | Verified | Guest announces 1.1.3 via lab file `MODVER_FAKE.txt`; host logs `[R13-VERSION] Partner runs co-op 1.1.3, you run 1.1.4 -- update both -- the partner is ignored`, host `peerready=0`: `r13_ver` (kill switch `VERCHECK_OFF.txt`) |
| Lab sweep by actor name | Lab | `areasweep` matches the class or the actor name (`[R13-SWEEPNAME]`); `partbtest sels` lists dungeon selectors (`[R13-DNGLAB]`) |

Other r13–r16 kill switches: `KILLSP_OFF.txt`, `DESCGEN_OFF.txt`, `BOSSLOOT2_OFF.txt`, `VOICEAK_OFF.txt`, `PORTALSYNC_OFF.txt`, `MAPSYNC_OFF.txt`, `SHOPSYNC_OFF.txt`, `METHERSBREATH_OFF.txt`, `UNFOUND_OFF.txt`, `ENEMYABL_OFF.txt`, `POSTURESYNC_OFF.txt`. Lab-only files: `MODVER_FAKE.txt` (fake version), `WQPROBE.txt` (quest-tag probe), `AUTO_NEWGAME.txt` (brand-new game boot) — never ship them.

## Not yet rig-tested for a start-to-finish 2-player campaign

Ranked by how likely each is to break a real run (desync, soft-lock, lost progress).

### Remaining rig / environment gaps

| Gap | Risk | How to test |
|---|---|---|
| Two real machines over Steam P2P | The rig is one PC on LAN UDP; NAT, latency, packet loss, and Steam lobby join never ran | Two PCs, Steam build, play 30 minutes; watch for `keep-alive` and resend counters |
| Choice vote with 2+ options (real NPC) | Vote window opens on both (`r13_v2`), but no real 2-option node is reachable in `Savegame #5`; only `dlgvotesim` ran | Find a save where a choice NPC is spawned (`dlgscan`), vote different options, check both took the winner |
| Story-gated boss arenas absent in `Savegame #5` | Dwarf, MothKnight, HeadBoss, Lady, and Zmey (incl. death + ending cinematic) are verified through real triggers; Hexapod, Swordman, Monolith, Offspring, and ParasiteGolem triggers were walked (`r16_batch4`/`5`) but hold no active boss in `Savegame #5`'s story state | Walk those triggers on a mid/late campaign save where those bosses are active |
| Multi-stage quest hand-in via real NPC | Real NPC dialogue (`ShellKeeper`, `HubCultist`, `Vlas` in `r16_batch6`) + narrative tags + lab `qnext` stage sync are verified; a live dialogue that advances a multi-stage `BP_QuestObject_C` row in `Savegame #5` was not reached (all 6 archive saves start with `ActiveQuests=0`) | Advance a multi-stage quest via a real NPC turn-in on a mid-campaign save |
| Credits screen after EndStranding | Zmey's `LS_FinalBoss_Outro_02` ending cinematic is verified in lockstep (`r16_batch6`), and `S_ResetForNewGamePlus` veto is verified (`r12_world2`); the post-EndStranding `WBP_Credits_C` screen has not been walked | Complete `BP_Interaction_Ghost_PostFinalBoss_C` in EndStranding and watch both through `WBP_Credits_C` |

### Comfort / visual (no desync)

| Gap | How to test |
|---|---|
| Intermittent "fog" on the listener during dialogue | Screenshots across several conversations |
| Real human play from start to end of one area | Two people, one area, no lab verbs |
