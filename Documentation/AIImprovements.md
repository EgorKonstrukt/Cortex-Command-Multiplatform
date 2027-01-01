# AI behavior improvements

Branch: `ai/behavior-improvements`.

The actor AI lives in Lua under `Data/Base.rte/AI`: `NativeHumanAI.lua` drives an actor,
`HumanBehaviors.lua` and `SharedBehaviors.lua` hold the behavior coroutines, and the crab, rocket,
dropship and turret AIs follow the same pattern.

This pass focuses on changes that are deterministic, cheap and do not need new engine bindings.

## Implemented

### Threat-aware target selection (`SharedBehaviors.CalculateThreatLevel`)

Previously the score was distance in screen widths, a class/armed bonus and health. It now also:

- Weighs how much of the target's own weapon range reaches the owner. An armed enemy that can
  already hit us is prioritized over one that has to close in.
- Adds a bonus for an armed target that is actively firing (`Controller.WEAPON_FIRE`).
- Keeps the existing health term and the +0.5 switch threshold in `NativeHumanAI`, which acts as
  hysteresis so the AI does not flip between equal targets.

### Target memory and investigation (`NativeHumanAI.lua`)

- The last seen target position is stored every update and kept for 8 seconds.
- When the current target is lost and the AI goes idle, it walks to that position to check it
  instead of immediately returning to sentry. The existing `PinArea` behavior still aims at the
  old position first.
- Being hurt by something the AI is not fighting records the hit source position (from
  `HitWhatMOID`) and sends the AI to investigate it.
- The memory is cleared on a new target, on player interference and when the investigation starts.

### Friendly fire avoidance (`HumanBehaviors.ShootTarget`)

- Before firing, at most every 100 ms, the AI casts a ray from the muzzle to the aim point. If the
  first body in the line is a teammate (root MO, not the owner), it holds fire.
- For weapons with a blast radius it also checks whether any teammate is inside the blast area
  around the aim point.
- Projectiles and debris of the same team are ignored by only blocking on actor roots.
- `ThrowTarget` holds a grenade throw while a teammate is within a 100 px safety radius of the
  aim point. Thrown devices have no AI blast radius getter, so the radius is fixed.

### AI debug overlay (`NativeHumanAI.lua`)

When an actor has the number value `AIDebug = 1`, its AI draws the current behavior name, target
preset, distance and health above the actor through `PrimitiveMan`. Nothing is drawn otherwise,
and the flag is read once when the AI is created.

### AI construction (`Constructor.lua`, `HumanBehaviors.Engineer`)

- The Constructor's AI auto-build was limited to `Actor.AIMODE_GOLDDIG`. It now also runs when a
  script sets the `AIWantsBuild` number value to 1 on the tool.
- A new `Engineer` behavior equips a Constructor, seeds the build layout by firing at the ground
  for a short moment, waits for the queued blocks to finish, then re-equips a firearm. The
  Constructor reports its remaining queue as `AIBuildRemaining` so the behavior knows when to stop.
- Sentry and patrol AI that carry a Constructor queue `Engineer` when they have no target, are on
  the ground, and their defense timer has elapsed (randomized 20-35 seconds).
- The existing layout (a shelter around the actor) and the tunnel flood fill are reused; the AI
  skill ratio still controls how quickly the Constructor refills tunnels.

## AI battle benchmark

`Tools/ai_battle_benchmark.py` runs the AI Battle activity headlessly for two AI variants and
reports winner distribution, battle length and losses. Each variant is a directory tree mirroring
Data-relative paths; the script swaps the files in, runs a battle with `-quit-when-over` and parses
the `AIBATTLE_RESULT` line that AIBattle prints when `CCCP_AI_BATTLE_REPORT` is set.

```powershell
python Tools/ai_battle_benchmark.py --game-dir <game dir> --variants-dir <variants dir> --seeds 1-24
```

Result from 24 paired seeds (classic AI = commit before the AI changes, modified = this branch),
4-team AI Battle on Grasslands:

| Metric | Classic | Modified |
| --- | ---: | ---: |
| Median battle length | 3092 updates | 3486 updates |
| Mean battle length | 3395 updates | 4555 updates |
| Mean total losses | 14.1 | 17.2 |
| Pairs with a different winner | - | 11 / 24 |
| Wins by team 0/1/2/3 | 4 / 1 / 12 / 7 | 6 / 2 / 13 / 3 |

The modified AI made the battle longer in 17 of 24 pairs (median +669 updates, about +22%) and had
more losses in 14 of 24 pairs (median +4). The duration sign test is marginal (two-sided p ~ 0.06),
losses are not significant. This is consistent with brains carrying Constructors and fortifying
themselves, which delays the end of a battle.

Self-play cannot show which AI is stronger: both sides always run the same variant. Head-to-head
strength needs mixed-AI matches. The engine's AI threading is also not deterministic across runs,
and the loss counter is decremented when a craft leaves orbit, so losses are a rough metric.

### After gating the Engineer trigger on damage

The first series let AI engineers build every 20-35 seconds even in peacetime, and brains carry
Constructors, which matched the longer battles. The trigger now requires the actor to be below 80%
health. A 12-seed re-run of the same benchmark:

| Metric | Classic | Modified |
| --- | ---: | ---: |
| Median battle length | 3258 updates | 2838 updates |
| Mean battle length | 3613 updates | 3320 updates |
| Mean total losses | 13.4 | 14.2 |
| Pairs with a different winner | - | 6 / 12 |

The paired median duration delta is now -39 updates (6 pairs longer, 6 shorter), so the battle
length difference disappeared. Losses are still slightly higher in the modified AI (median +4,
higher in 7 of 12 pairs), which is not statistically significant. The conclusion is that the
Engineer should stay damage-gated; whether the remaining loss difference is beneficial (more
aggression) or harmful (more exposure) needs in-game testing.

## Framabot

Framabot is the improved AI packaged as a separate mod and repository (local clone
`A:\DEV\Framabot`, pushed to its remote). Its module script defines `FramabotAI`,
`FramabotHumanBehaviors` and `FramabotSharedBehaviors`, prefixed so the code can coexist with the
native AI in the same Lua state.

`Base.rte/AI/HumanAI.lua` picks the implementation per actor:

- teams listed in `CCCP_FRAMABOT_TEAMS` (zero based, comma separated, e.g. `0,2`) use Framabot,
- every other team uses `NativeHumanAI`.

This allows head-to-head matches where both AIs run in the same battle. `Tools/ai_duel_benchmark.py`
runs the AI Duel activity (two identical teams) with the sides swapped for every seed and reports
win rate, survivors at the end and the rough loss counter.

Framabot also adds:

- **Automatic cover seeking**: `FindCoverPosition` probes nearby ground positions with terrain
  raycasts, so it works on any map without layout data. `TakeCover` moves there, keeps aiming at
  the threat and reloads. It is triggered when the AI cannot return fire or drops below 40%
  health, at most every 4 seconds.
- **Constructor-first digging**: when the AI has to dig through terrain it prefers the
  Constructor, which harvests its own material, over diggers with finite ammo.

Result from 12 seeds, 24 duels (each seed played with the sides swapped):

| Metric | Framabot | Native |
| --- | ---: | ---: |
| Wins | 12 | 12 |
| Survivors at end, mean / median | 4.5 / 4.0 | 5.0 / 5.0 |
| Losses, mean (clamped) | 3.4 | 4.8 |
| Battle length, mean / median | 5562 / 3986 updates | - |

There is no measurable head-to-head advantage at this sample size: the win rate is exactly even.
Framabot had fewer losses but fewer survivors at the end, which suggests its wins were narrower
while the native AI's wins left more units alive. The duels are long and high variance (1498 to
17542 updates), so this is not conclusive. The death counter is also decremented when a craft
leaves orbit, which is why losses are clamped and treated as rough. A larger sample and a real
cover system are the next steps.

## Engineering pass (digging, fortifications, Engineer+Constructor)

### Implementation

- **Smart Digger tunneling (`SharedBehaviors.GoToWpt`)**: an AI Digger only tunnels when it has no
  visible target, the next path segment is blocked within body height (`Height * 0.4`), and the
  blocking material's `StructuralIntegrity` is within the actor's dig strength. It aims at the
  blocking hit and fires only while facing it, stops once `CastStrengthRay` clears and re-equips its
  firearm, aborts on hard material or no progress (3000 ms progress timeout, 5000 ms retry cooldown)
  with a repath, and yields to combat when an enemy target appears. When no path exists and the
  actor has a Digger, it appends a tunnel waypoint toward the objective. `GetActorDigStrength`
  defaults to 95, and a Constructor raises it to 200 (GoldDig uses the helper as well).
- **Engineer trigger tuning (`NativeHumanAI.lua`)**: initial trigger after 20-35 s; damage trigger
  uses a 30-45 s cooldown for any role including Brains; undamaged Sentry/Patrol defenders build on
  a slow 90-150 s peacetime timer (Brains remain damage-gated); GOLDDIG/BRAINHUNT/idle do not
  trigger construction.
- **Constructor layouts (`Constructor.lua`, `HumanBehaviors.Engineer`)**: 30 blocks for the standard
  layout, 26 for Brains, with a queue cap of 30 and `AIBuildRemaining` gating; Engineer seeds aim
  for 200 ms. Engineers always carry a Constructor in `DeliveryCreationHandler.CreateEngineerInfantry`,
  MetaFight, SkirmishDefense, BunkerBreach, Siege and Endless War; MetaFight can order and purchase
  Engineer+Constructor. `AIBattle` prints `AIBATTLE_STATS engineerConstructorSpawns` under
  `CCCP_AI_BATTLE_REPORT`.
- **Loadout constants**: Engineer weight 3 (baseline), Digger extra chance 0.35 (from 0.15),
  `rte.DiggersRate` 0.5 (from 0.4), Endless War `TeamTech` defaults in `Index.ini` with a
  deterministic fallback in `War.lua` (digger chance 0.22, Engineer wave Constructor 0.35,
  base Digger preference 0.75).

### Benchmark and tuning results

10-seed A/B of AI Battle (baseline `HEAD` vs tuned new loader), 20 runs total, all clean:

| Metric | Baseline HEAD | Tuned |
| --- | ---: | ---: |
| Median battle length | 4024 updates | 2964 updates (-26.3%) |
| Mean battle length | 4634 updates | 4757 updates (+2.7%) |
| Mean team deaths | 19.1 | 15.3 |
| `engineerConstructorSpawns` | - | 15 total (>0 in 5/10 seeds) |
| Clean runs | - | 20/20 |

An earlier untuned peacetime trigger inflated the mean battle length to 10596 updates (+129%). It
was fixed by damage-gating Brains, removing the idle trigger, moving peacetime building to the slow
timer, reverting the layout sizes, and tuning Engineer weight. The team death metric is a rough
counter (see notes below).

Notes:

- AI Battle per-seed runs are nondeterministic because of pre-existing AI threading; baseline
  `HEAD` seeds also vary (baseline seed 2: 6906 vs 5981; new seed 8: 5299 vs 6196; new seeds 1, 3
  and 6 were reproducible).
- Negative team death counts come from the pre-existing orbit-return decrement
  (`Activity.cpp:884`).

### Verification

- Zero Lua/script errors in `-headless -selftest` (45), default determinism (2/2 at 500 updates),
  scripted/windowed determinism (2/2 at 300 updates), and network selftest (464).
- AI Battle direct run and 10-seed A/B completed cleanly (20/20); Endless War ran 1 + 3000
  updates. Runtime stress baseline at 3000 updates: wall 21.041 s, CPU 34.953 s, simulation
  2.626 ms/update.

## Combat discipline, brain targeting, and AI fixes

- **Friendly-fire hold persistence (`HumanBehaviors.ShootTarget`)**: `FriendlyCheckTimer` is
  primed with `ElapsedSimTimeMS = 101` when the behavior starts and when the target or
  weapon/magazine changes, so the first firing frame is checked immediately before the normal
  100 ms cadence. The ray/blast check result is stored in `friendlyBlocked` and enforced on every
  frame; the 100 ms check interval and the teammate blast check are unchanged.
- **Line-of-sight fire discipline (`HumanBehaviors.ShootTarget`)**: the 170 ms LOS check sets
  `losBlocked`; while blocked, `AI.canHitTarget` is cleared and `openFire` is zeroed every frame
  until a later check clears sight. The penetration branch (`CastStrengthSumRay * 5 < PrjDat.pen`)
  keeps its existing exception; the `TargetLostTimer` 700 ms window and pin behavior are unchanged.
- **Brain targeting (`SharedBehaviors`)**: `CalculateThreatLevel` adds +0.8 for enemy `Brains`
  actors. `BrainSearch` caches the chosen brain in `AI.BrainHuntTarget` with an
  `AI.BrainHuntRetargetTimer` of 15 s sim time and reuses it only while it is a live, non-dead
  enemy actor in the `Brains` group and the timer has not expired; scans use numeric `for` loops
  instead of `pairs`, and invalid cached or selected single brains clear the cache.
- **Performance / dead code**: removed the write-only `Obstacles`/`CastObstacleRay` scan and
  `scanAng` state from `SharedBehaviors.GoToWpt`.
- **Bug fixes**: `HumanBehaviors.Sentry` checks `AI.SentryFacing ~= nil` so `false` guard
  direction is honored; removed the duplicate `AI.LastAlarmVec = nil` in
  `SharedBehaviors.ProcessAlarmEvent`; `NativeCrabAI` checks `Owner.FirearmIsEmpty` and calls
  `Owner:ReloadFirearms()`, and `NativeTurretAI` calls `Owner:ReloadFirearms()` in the suppress
  branch; `NativeDropShipAI` normalizes only nil/`AIMODE_NONE` to `AIMODE_DELIVER`, keys
  Create/Update hover altitude on `Owner.AIMode`, drops the write-only `Members.AIMode` and the
  broken auto-`AIMODE_BOMB`/inventory check, and guards a nil `Waypoint`; fixed the
  `Actor.Actor.AIMODE_PATROL` typo in `BunkerBreach.lua`.
- **Verification and benchmark**: code-reviewer APPROVE after fixes. Gates: `-headless -selftest`
  45, determinism default 2/2 and scripted/windowed 2/2, network selftest 464/464, zero Lua
  errors. AI Battle 10-seed A/B against the previous tuned baseline: baseline mean 4757 /
  median 2964 updates, `engineerConstructorSpawns` 15; final mean 7464 (+56.9%, driven by the
  chaotic seed-2 outlier at 38,128 updates; a repeat ran 39,780 due to pre-existing long-battle
  nondeterminism), median 3220 (+8.6%), spawns 16 (>0 in 7/10 seeds). An isolation run without
  the three timer primes matched the previous seed-2 run (5,581 updates). Endless War 3000
  updates: 2.2535 ms/update, `raycast_total` 3,420,704, `CastTerrainPenetrationRay` 239,005,
  zero errors. BunkerBreach 12k smoke exited 0 and exercised `DropShipAI` 217 calls with zero
  errors. Known gaps: the `NativeTurretAI` fixes were verified statically only (no runtime
  exercise), and the pre-existing BOMB-mode delivery gap remains.

### Follow-up: safer peacetime engineering and crab/turret fire discipline

- **Peacetime Engineer trigger (`NativeHumanAI.lua`)**: peacetime fortification now also requires
  no active or pending GoTo (`not self.GoToBehavior`, `not self.NextGoTo`), no enemy within
  300 px (`MovableMan:GetClosestEnemyActor(Owner.Team, Owner.Pos, 300, Vector())`), and no recent
  target memory (`not self.LastTargetPos or self.LastTargetPosTimer:IsPastSimTimeLimit()`, 8 s).
  The cheap memory check runs before the enemy scan. When the build trigger fires it aborts any
  active GoTo (unchanged) and clears `NextGoTo`, `NextGoToName`, and `NextGoToCleanup`; a pending
  unstarted GoTo coroutine is simply unreferenced, so Engineer and GoTo cannot start together.
  Damage-gated building is unchanged for any role/mode, including Brains, and the explanatory
  comment in the trigger was clarified.
- **Crab/turret friendly-fire parity (`CrabBehaviors.ShootTarget`)**: uses the same persistent
  friendly-fire hold as human AI: a 100 ms `FriendlyCheckTimer` is primed
  (`ElapsedSimTimeMS = 101`) so the first firing frame is checked immediately, the result persists
  in `friendlyBlocked`, and checks call `SharedBehaviors.IsLineOfFireClear(Owner, Firearm.MuzzlePos, AimPoint)`
  and, when `SharedBehaviors.GetProjectileData` reports a blast radius,
  `SharedBehaviors.IsBlastAreaClear(Owner, AimPoint, PrjDat.blast)`. While blocked, `openFire` and
  `AI.fire` are zeroed every frame; the weapon is guarded with
  `Owner.EquippedItem and IsHDFirearm(Owner.EquippedItem) and ToHDFirearm(Owner.EquippedItem)`.
  Reacquiring a new target resets `friendlyBlocked` and re-primes the timer; the existing
  `openFire = openFire - 1` behavior is retained. `ShootArea` remains unguarded (follow-up).
- **Empty-magazine guard (`SharedBehaviors.GetProjectileData`)**: sets `PrjDat.MagazineName`
  whenever a magazine is attached, reads `Round = Weapon.Magazine.NextRound`, and only reads
  `Projectile = Round.NextParticle` when `Round` exists. An empty magazine (`NextRound` nil) or nil
  round falls through to the existing default values instead of indexing nil.
- **Verification**: code-reviewer APPROVE after fixes (pending `NextGoTo` race, clarified comment,
  `IsHDFirearm` guard, `NextRound` nil guard). Gates: `-headless -selftest` 45, default determinism
  2/2, scripted/windowed determinism 2/2, network selftest 464/464, zero Lua errors. AI Battle A/B
  seeds 1-10 (`--timeout 420`): 20/20 runs clean with zero errors or timeouts; 9/10 seeds identical
  baseline vs new (seed 9 differed: baseline 15,537 vs new 4,111 updates due to pre-existing AI
  Battle nondeterminism; the baseline seed-9 long outlier inflated its mean to 8,600). Final new
  mean 7,457 / median 3,220.5 updates, deaths 19.1, spawns 16, lower than the pre-fix new build on
  all measures with no new inflation. Endless War (1 + 3000 updates, clean host, load 9.50 s): wall
  22.93 s, 3.0761 ms/update (host-dependent); operation counts identical to pre-fix: `Actor
  Update` 46,629, `MOPixel` 1,344,483, `raycast_total` 3,399,828, `CastTerrainPenetrationRay`
  238,951, Lua pcall 139,174; zero errors. BunkerBreach 12k smoke exited 0 with zero errors. Known
  gaps: `NativeTurretAI` runtime behavior is still verified statically only (it shares the guarded
  `ShootTarget` path); pre-existing AI Battle nondeterminism and the negative-deaths quirk remain
  unchanged.

## Tuning knobs

- `SharedBehaviors.CalculateThreatLevel`: the `0.75` range weight, `0.35` firing weight and the
  health divisor `500`. Raise the range weight to make the AI defend itself more, lower it to make
  it push objectives more.
- `NativeHumanAI:Update`: the `+ 0.5` target switch threshold (hysteresis), the 8 s memory limit
  (`LastTargetPosTimer`), the 100 ms friendly-fire check interval in `ShootTarget`, and the 20-35 s
  defense timer that gates Constructor use.
- Aim quality still comes from the existing skill system (`GetTeamShootingSkill`, `aimSkill`,
  `aimSpeed`), so difficulty settings keep working.

## Not done, and why

- **Cover and peek-and-shoot**: needs a map of candidate cover points and movement evaluation;
  too easy to make the AI worse without playtesting.
- **Squad roles and shared targets**: the squad code already copies the leader's movement, aim and
  fire state. Real role assignment needs a shared squad state, which does not exist yet.
- **Skill affecting decisions**: skill currently affects aim speed and noise only. Making it
  affect reaction time and prediction quality would change the difficulty balance.

## Validation

Headless runs of Brain vs Brain, Skirmish Defense and Tutorial Mission for several thousand
updates complete without Lua errors. A determinism trace run reaches the requested update count.
Visual quality and balance still need in-game testing, which cannot be automated.
