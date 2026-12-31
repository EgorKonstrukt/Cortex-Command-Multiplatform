# Phase 10 Resync Decision Record — restart-only rejoin (risk-gate fallback)

- Date: 2027-01-01
- Card: `plan/qa/10.md` (Phase 10 — Rejoin/resync & spectator, risk-gated)
- Decision: **FALLBACK — restart-only rejoin**. Full deterministic snapshot + input-log replay resync
  and live spectator mode are **not shipped** in v1. Mid-match rejoin and spectators are disabled with
  a visible typed reason; a dropped human slot stays deterministic AI; the host restarts a fresh
  lobby/match; recorded input logs remain auditable offline via `-net-replay`.

## 1. Risk-gate decision

Card 10 explicitly allows this outcome: "if snapshot+replay is unstable/unbounded, record fallback in
`.context/RESYNC-DECISION.md`: restart-only rejoin (dropped slot stays AI; mid-match rejoin/spectator
disabled with visible reason; host can restart match from saved input log/replay) and update docs/UI
accordingly; never ship half-working resync" (card lines 20, 41-42, 68-70). DR-NET-1..12 and DR-DET-1..6
still take precedence: no speculative ticks, no non-deterministic restore, no unbounded allocation.
Rather than ship a partial, lossy or unbounded resync, Phase 10 implements the documented fallback
and records the feasibility evidence and the exact criteria required to revisit full resync.

No snapshot storage, snapshot transfer, replay memory or resync protocol exists in this fallback:
the only new artifacts are visible refusal text/UI, fallback-contract tests and documentation.
Protocol version remains **2**; no new message IDs, reject reasons or lobby error reasons.

## 2. Feasibility evidence (why full snapshot+replay resync is not safely deliverable now)

Cited from the explorer feasibility assessment against the current tree:

- **Existing save/load is not a deterministic snapshot.** `ActivityMan::SaveCurrentGame` is
  GAScripted-only, writes files/zip and reconstructs presets rather than simulation state
  (`Source/Managers/ActivityMan.cpp:97-273,275-406`). `Scene::Save`/`SaveSceneObject` use a lossy
  heuristic serialization (`Source/Entities/Scene.cpp:1113-1205,1207-1455`; the matching load path
  `Scene::LoadData` is `460-764`).
  `MovableObject::Save` is unused (`Source/Entities/MovableObject.cpp:421-425,513-514`); script
  loading and object insertion mutate state (`Source/Entities/MovableObject.cpp:550-592`;
  `Source/Managers/MovableMan.cpp:701-753`); `Activity::Start` reseeds the RNG
  (`Source/Entities/Activity.cpp:330-332`). Restoring through these paths cannot guarantee an
  identical tick-S state.
- **No Lua state serialization.** `LuaMan` has no snapshot/restore API for the master/threaded Lua
  states (`Source/Managers/LuaMan.h:28-320,313-314,509-510`); `GlobalScript`
  (`Source/Entities/GlobalScript.cpp:50-73,84-117`) and `MovableObject` Lua-facing state
  (`Source/Entities/MovableObject.cpp:516-529,550-592`) cannot be persisted/reconstructed bit-identically.
- **No RNG state export/import.** `RandomGenerator` exposes only `Seed`/`PeekNext`/random draws and
  the global helpers expose only `SeedRNG()`/`SetRNGSeedOffset()`/`GetRNGSeedOffset()`; there is no
  state get/set for the global simulation RNG or for per-state Lua RNGs
  (`Source/System/RTETools.h:20-82,84-96`; `Source/Managers/LuaMan.h:313-314`).
- **Simulation hash is a divergence detector, not a complete state certificate.**
  `DeterminismChecker::ComputeSimStateHash` covers RNG next values, Lua RNGs, `MovableMan::HashState`,
  Activity state/funds/player roster and optional scene layers
  (`Source/System/DeterminismChecker.cpp:96-144,146-185`; `Source/Managers/MovableMan.cpp:659-682`);
  it does not serialize/certify all simulation state (e.g. script/Lua heap, activity-specific state
  beyond the activity hooks in `Source/Activities/GameActivity.cpp:243-259`), so hash equality cannot prove a restored
  snapshot is complete.
- **Phase 7 input log is whole-match, tick-0-only.** The log is a single stream from tick 0 with
  `ReplayBundles` retained in memory up to the 2,000,000-record cap, and there is no tick-range seek
  or prefix-pruning API (writer `Source/Managers/MultiplayerMan.cpp:3778-3907`; parser
  `3944-4105`; replay start `4152-4204`; `ReplayBundles` declaration `414`, reset `3208`;
  `Source/System/NetProtocol.h:103-111`). Replaying from tick 0 to a long-match host tick H is an
  unbounded-in-time resync and there is no segment index to start at a snapshot tick S.
- **No mid-match admission or spectator role.** The host accept path rejects late connections rather
  than admitting a participant with a resync state machine
  (`Source/Managers/MultiplayerMan.cpp:5750-5824`), the start barrier has no spectator/non-input
  participant role (`StartMatchFromLobby`, `Source/Managers/MultiplayerMan.cpp:7559-7573`; lobby and
  start participant filtering, `4415-4431,6026-6031,6092-6099`), and no resync/spectator message
  types exist (`Source/System/NetProtocol.h:179-224`; `RosterEntry` has no spectator field,
  `Source/System/NetProtocol.h:412-420`).
- **Crossplay determinism gate is NOT PASSED** (`.context/DETERMINISM-GATE.md:3,9,29-32`:
  Linux x64 and Android arm64-v8a on-device runs pending). A cross-platform bit-identical
  snapshot/replay resync claim cannot be made while the release determinism gate is open.

Conclusion: a resync implementation would require new serialization of Lua/RNG/Scene/entities, a
stronger canonical hash, a segmented input log and a new protocol state machine, none of which can
be validated within this phase's bounds without risking silent divergence. The card's cut line is
therefore taken: restart-only rejoin.

## 3. Bounds and measurements (no fabricated numbers)

Existing, already-recorded Phase 7 measurements (from the prior Phase 7 verification evidence):

- Recorded input log example: **120 ticks ≈ 13,770 bytes** for 2 human peers (compressed/chunked log
  with ordered bundles, slot/match orders, 60-tick checksums and an end record).
- 16-human raw bundle estimate: **≈ 780 bytes/tick**, i.e. **≈ 47 KB/s** at 60 Hz. Against the
  enforced `c_InputLogMaxFileBytes = 64 MiB` cap this bounds a worst-case recording to
  **≈ 24 minutes** (`64 MiB / ~47 KB/s ≈ 1434 s`; arithmetic estimate from the per-tick estimate, not
  a measured long run). This estimate is another reason a tick-0-only replay is not a viable
  bounded resync path.
- Enforced caps (unchanged, `Source/System/NetProtocol.h:103-111`): input log magic `CCLG`, version
  1, file cap **64 MiB**, **2,000,000** records (including End), max record payload **2048 B**, chunk
  **4096 B** uncompressed / **8192 B** stored, 16-byte chunk header.
- Phase 7 drop/AI grace: `c_GraceTimeoutMs = 10000 ms` (`Source/System/NetProtocol.h:95`).
- No snapshot storage or replay memory is allocated by the Phase 10 fallback; a host only writes an
  input log when explicitly asked with `-net-record-input <path>`.
- **Card `--long --ticks 20000` resource probe: N/A under the fallback.** The card's 20k+ tick
  bounded-resource probe (card Success Criteria and Verification) targets snapshot/replay machinery
  that is not shipped. Under the fallback there is no snapshot storage, no snapshot write/prune
  schedule and no segmented/seekable log: the input-log caps remain the Phase 7 bounds (64 MiB file,
  2,000,000 records, 2048 B record, 4096 B chunk, `Source/System/NetProtocol.h:103-111`), and
  long-match resource behavior is unchanged from Phase 7 (a host records only when explicitly given
  `-net-record-input <path>`, and recording fails closed at the same byte/record caps).
  `Tools/net_rejoin_test.py` tests the fallback flow via `--fallback` (alias `--resync`), not a
  `--long` 20k-tick probe.

## 4. Fallback semantics (implemented)

- **Dropped human slot:** phased lockstep stalls visibly ("waiting for slot X"). After the 10 s grace
  the host issues the reliable tick-barriered `SlotControlOrder(slot, AI, GraceTimeout,
  effectiveTick)` (`Source/Managers/MultiplayerMan.cpp:4887-4911`); all peers apply the
  deterministic AI takeover at the explicit tick (`UpdateRosterSlotControl`,
  `MultiplayerMan.cpp:3271-3309`; `ApplyHostOrder`, `3442-3459`). The slot stays AI for the rest of
  the match and cannot be reclaimed. Stable observability: `event=grace_timeout`,
  `event=order_issued kind=slot mode=AI`, `event=slot_control ... mode=AI`, `AiControlledMask`, the
  overlay `AI/no-input slots` line and the appended `(rejoin disabled - restart match)` text.
- **Mid-match / late rejoin:** disabled. The host accepts a late TCP connection only to emit the
  existing typed `HandshakeReject` reason `ShuttingDown` with detail
  `rejoin disabled: restart-only fallback (Phase 10); host must restart the match`
  (`MultiplayerMan::RejoinPolicyReasonText()`, carried via `AdmissionPolicy::ForcedRejectDetail`
  through `NetConnection::FailWithReject`, bounded to 128 bytes). No slot is assigned, no
  roster/start-participant state mutates, the rejected peer is dropped after the reject flush
  (flush is best-effort: `NetConnection::FlushSend` may stop early on `WouldBlock`; the peer is
  dropped regardless), and the host keeps running. Lobby post-start rejection uses the same
  reason/detail. Host logs
  `event=handshake_reject side=host reason=ShuttingDown detail=...`; clients fail fast with the
  visible detail; `LobbyFailureReason::ShuttingDown` text names the rejoin-disabled restart-only
  fallback. `AdmissionPolicy::ForcedRejectDetail` overrides the default reject detail only when the
  reject reason equals `*ForcedReject` (and the detail is non-empty); every other reject keeps the
  generated `handshake rejected: <Reason>` detail (`NetConnection.cpp:833-834`).
- **Spectators:** disabled at lobby start and mid-match. In an editable lobby, `LobbyClientUpdate`
  spectator requests get `LobbyError(InvalidRequest)` with detail `spectators are disabled
  (restart-only rejoin fallback; Phase 10)` (`MultiplayerMan.cpp:5162-5170`); once
  `HostConfigSent`/`Started` is set the pre-existing `LobbyError(AlreadyStarted)` takes precedence.
  `HostUpdateLobbySlot` (`7396-7466`), `RequestLobbyUpdate` (`7575-7631`) and `StartMatchFromLobby`
  (`7559-7573`) refuse spectator requests with that visible text (`LobbyFailure::Refused`/
  `StartFailed` + detail) in editable lobby states; post-start update calls return false without
  mutating lobby failure/detail. The lobby UI disables the spectator toggle (`Spectator disabled`)
  and shows `rejoin/spectator disabled (restart-only fallback)` on the full-width room info line
  (`MultiplayerMenuGUI::RefreshStatus`, `m_RoomInfoLabel`).
- **Host restart:** end/leave the current match and start a fresh lobby/match with the same
  activity/scenario/seed/SimConfig (`StartHostingLobby`/`StartMatchFromLobby` via the UI or a fresh
  dedicated `-host`/`-net-host` process). This is a new session with a new start handshake; in-match
  state is not restored. `Tools/net_rejoin_test.py --fallback` verifies a fresh host + client B
  complete the requested ticks with matching traces after the first host is stopped.
- **Offline audit:** a host started with `-net-record-input <path>` writes the bounded Phase 7
  whole-match input log; `Cortex Command.exe -headless -net-replay <path>` re-simulates it, applies
  recorded slot orders (including AI takeovers), verifies every 60-tick checksum and the final hash,
  and prints `NET REPLAY OK ticks=<n> finalHash=<h>` (nonzero exit and `NET REPLAY FAILED ...` on
  mismatch). `Tools/net_rejoin_test.py --fallback --record-replay` records the restarted match and
  asserts `NET REPLAY OK`.
- **Overlay/UI:** `NetGameActivity::RefreshNetworkOverlay` appends `(rejoin disabled - restart
  match)` when `AiControlledMask != 0`; `MultiplayerMan::GetOverlayMessage` returns `Match ended -
  rejoin disabled, restart match` for a clean end. Palette-safe 8bpp text only; no snapshot UI.
- **Known limits / gaps:** no mid-match rejoin, no spectator mode (lobby or in-match), no host
  migration, no snapshot restore, no tick-range input-log replay. Input log remains whole-match
  version 1 (tick 0..FinalTick). The fallback cannot recover a tournament match after a drop; it can
  only audit a recorded match offline and restart a fresh one.

## 5. Criteria required to revisit full snapshot + replay resync

Full resync may be reconsidered only after all of the following exist and are verified:

1. Deterministic serialization/restore for all simulation-visible RNG state (global + master/threaded
   Lua RNGs) and for Lua state/scripts that affect simulation (round-trip bit-identical on multiple
   seeds/scenes).
2. A complete, versioned deterministic simulation serializer for `NetGameActivity`/Activity match
   config/slots/AI/deliveries/orders, `Scene` layers/terrain and `MovableMan` entities, where restore
   never uses lossy heuristics or mutates state as a side effect; presentation-only state is
   explicitly documented as excluded.
3. A stronger canonical simulation state hash covering all simulation-visible state (the current
   `ComputeSimStateHash` is a divergence detector for checksums, not a complete state certificate),
   with identical results across platforms.
4. Input-log segmenting/retention with tick-range seek/streaming, bounded disk/index memory,
   corruption handling and snapshot scheduling/pruning that bounds replay time and storage for long
   matches (20k+ ticks).
5. A resync protocol and state machine (request/offer/chunk/complete/verify/result/abort), capability
   negotiation, spectator role, slot reclamation policy, stall-wait exclusion, bounded transfer/
   reassembly/timeouts, fail-closed on any hash/tick mismatch, plus protocol version bump and
   `.context/NET-PROTOCOL.md` updates.
6. Cross-platform determinism gate **PASS** including Windows x64, Linux x64 (headless + windowed)
   and Android x86_64 + arm64-v8a on-device, followed by record/replay and drop → AI takeover →
   resync → hash-equality e2e tests on the target platforms.

Until then this decision record, `.context/NET-PROTOCOL.md` Section 17, `Documentation/Multiplayer.md`
Section 6 and the UI/reject texts remain the authoritative behavior.

## 6. Verification

Verified by the test-engineer (verify2) against base HEAD `a198bad4a` plus the uncommitted Phase 10
changes; the implementing subagents had shell execution denied, so every result below is the
test-engineer's recorded evidence, not a claim by the implementer. Scope is Windows x64
same-platform only: the Linux Meson build and the Android on-device determinism harness were not
run, and the cross-platform determinism gate remains **NOT PASSED** as recorded in
`.context/DETERMINISM-GATE.md` (no crossplay claim is made).

Executed checks and results:

1. Windows build: `pwsh scripts/build.ps1 -Target Windows -Configuration Final` — exit 0, 0 errors,
   84.9 s.
2. Self-tests (Windows, `-headless -netselftest`):
   - plain: `464/464` PASS.
   - `--fuzz`: `465/465` PASS.
   - `--manifest --modsync --security`: `513/513` PASS.
   - `--resync` alone: `477/477` PASS (464 + 13 additive).
   - full `--fuzz --manifest --modsync --security --resync`: `527/527` PASS, 0 FAIL.
3. `-headless -selftest`: 45 PASS.
4. `python Tools/net_rejoin_test.py --exe "./Cortex Command.exe" --fallback` — exit 0, 56.0 s, all
   four PASS lines: mid-match join rejected with the visible `ShuttingDown` rejoin-disabled /
   restart-only reason (host alive, no slot/roster mutation); dropped slot taken over by
   deterministic AI at tick 12462 after the 10 s grace, host advanced to checksum boundary tick
   12720; restart-only flow fresh host + client B completed 600 ticks with exit 0 and 121293
   identical trace bytes; overall PASS (port 47600 → 47700). `--timeout` is a single overall
   deadline for the whole flow (tool default 300 s; `scripts/build.ps1` passes `--timeout 360`).
5. `python Tools/net_rejoin_test.py --exe "./Cortex Command.exe" --fallback --record-replay` —
   exit 0, 70.9 s, `-headless -net-replay` printed `NET REPLAY OK ticks=600
   finalHash=9124146053066248382`.
6. Regressions: `--secure` loopback lockstep PASS (`login=challenge host_auth=password`, 23853
   identical trace bytes, 15.8 s); `Tools/net_lobby_test.py` 4/4 PASS (46.4 s); plain lockstep 120
   PASS (23853 B, 15.1 s); `--drop-client` PASS (host gated trace 4203 → 4203, 18.4 s);
   `--dedicated-host --record-replay` PASS (`NET REPLAY OK ticks=120
   finalHash=4192719269561934170`, 28.9 s); determinism quick 2/2 PASS (93.8 s).
7. `pwsh scripts/build.ps1 -Target Windows -Configuration Final -RunTests` — exit 0, 432.7 s total:
   netselftest 527/527 → lockstep 120 → secure smoke → dedicated+replay → lobby 4/4 → Phase 8
   modsync smoke → Phase 10 rejoin fallback smoke 54.6 s PASS (`--fallback --ticks 600 --timeout
   360`) → fuzz → determinism 2/2.
8. Android debug: `pwsh scripts/build.ps1 -Target Android -Task assembleDebug -Abi
   arm64-v8a,x86_64` — exit 0, both ABIs built, no fmod artifacts.
9. clang-format 17 gate over `Source` — handled separately in the commit pipeline (not run for this
   record).

Not run / out of scope: Linux Meson build; Android on-device determinism harness (emulator
stopped); cross-platform determinism gate unchanged (**NOT PASSED**,
`.context/DETERMINISM-GATE.md`); the card's `--long --ticks 20000` resource probe is N/A under the
fallback (Section 3). These are Windows x64 same-platform results only; no crossplay claim.

Status: **PASS (Windows x64 same-platform, test-engineer verify2)**; cross-platform determinism
gate unchanged (NOT PASSED).
