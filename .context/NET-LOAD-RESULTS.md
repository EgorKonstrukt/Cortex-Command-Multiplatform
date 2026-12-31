# NET-LOAD-RESULTS (Phase 7 card 7)

Status: **3-peer and 8-peer measured PASS; 16-peer resource-limited on the verification workstation
(16-slot/16-peer capacity unproven on this host; not attributed as a product defect).** Results below are
the actual measurements from `verify2` on the Windows x64 build, taken on a workstation with 32 GB RAM and
12 logical CPUs. No numbers are fabricated; unavailable fields are marked `n/a`.

## Procedure

Short CI/RunTests smoke (2..4 peers):

```powershell
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode dedicated --clients 3 --ticks 300 --seconds 90 --headless
```

Full 16-slot load run (16 total human peers = host + 15 clients; the protocol caps logical slots at 16,
so this is 16 processes, not 17 players):

```powershell
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode dedicated --clients 16 --slots 16 --ticks 900 --seconds 150 --headless --json-out load16.json --markdown-out load16.md
```

Optional direct-host comparison and dedicated-host lockstep regression:

```powershell
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode direct --clients 3 --ticks 600 --headless
python Tools/net_lockstep_test.py --exe "Cortex Command.exe" --clients 2 --slots 16 --ticks 600 --dedicated-host
```

`net_load_test.py` reports: elapsed time, ticks/s, identical trace CRC, computed payload bounds and
**observed** maxima from host `net_metrics`: bundle payload (`8 + 48 * humans <= 1200`; 3 peers = 152 B,
8 peers = 392 B, 16 peers = 776 B) and UDP packet (`12 + bundle <= 1212`; 3 peers = 164 B, 8 peers = 404 B,
16 peers = 788 B), per-player frame 48 B, host whole-process CPU ms/tick (approximation incl.
startup/data load, not match-only), total CPU seconds summed across all peer processes, host UDP
input-lane tx/rx bytes (TCP control traffic is **not** counted), host aggregate tx+rx bytes, bundle
counts (sent/received), per-client rx average (defined by the tool as host UDP tx bytes / remote clients),
and observed maxima parsed from the structured `net_metrics` event. Missing or zero metrics fail the run
(no false PASS). Failure logs/traces are preserved in a printed temp directory (or `--trace-dir`).

## Measured results (verify2)

Environment for all rows: Windows x64 verification workstation, 32 GB RAM, 12 logical CPUs; dedicated
headless host (`--host-mode dedicated --headless`), loopback.

Commands actually run:

```powershell
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode dedicated --clients 3 --ticks 600 --seconds 120 --headless
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode dedicated --clients 8 --ticks 600 --seconds 150 --headless
python Tools/net_load_test.py --exe "Cortex Command.exe" --host-mode dedicated --clients 16 --ticks 900 --seconds 150 --headless
```

Timing and CPU:

| Environment (CPU/OS) | Mode | Total peers (host + remote) | Slots | Ticks | Elapsed (s) | Ticks/s | Host ms/tick (approx) | Total CPU (s, all peers) |
|---|---|---|---|---|---|---|---|---|
| Windows x64, 32 GB RAM / 12 logical CPUs | dedicated | 3 (1+2) | 3 | 600 | 16.446 | 36.48 | 40.755 | 73.45 |
| Windows x64, 32 GB RAM / 12 logical CPUs | dedicated | 8 (1+7) | 8 | 600 | 84.349 | 7.11 | 61.979 | 297.84 |
| Windows x64, 32 GB RAM / 12 logical CPUs | dedicated | 16 (1+15) | 16 | 900 | n/a | n/a | n/a | n/a |

Traffic, payload bounds and determinism traces (host UDP input lane only; TCP control traffic not counted):

| Total peers (host + remote) | Host UDP tx (B) | Host UDP rx (B) | Aggregate tx+rx (B) | Bundles sent / received | Observed max bundle payload (B) | Observed max UDP packet (B) | Per-client rx avg (B, tx/remotes) | Trace (B / crc32) | Trace match / hash agreement |
|---|---|---|---|---|---|---|---|---|---|
| 3 (1+2) | 221400 | 81464 | 302864 | 1350 / 1198 | 152 (<= 1200; computed 152) | 164 (<= 1212; computed 164) | 110700 (221400/2) | 121293 / 711a32aa | identical, `hash_agreement=true`; payload within limits |
| 8 (1+7) | 2104032 | 286008 | 2390040 | 5208 / 4193 | 392 (<= 1200; computed 392) | 404 (<= 1212; computed 404) | 300576 (2104032/7) | 121293 / 1a255013 | identical, `hash_agreement=true`; payload within limits |
| 16 (1+15) | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a | n/a (resource-limited; see below) |

16-peer run (not a pass, not a product-defect claim):

- `--clients 16 --ticks 900 --seconds 150` was resource-limited on the verification workstation (32 GB
  RAM / 12 logical CPUs). Simultaneous startup of ~16 full game processes hit OOM; logs show
  `Failed to decode audio file 'Data/Base.rte/Music/dBSoundworks/cc2g.ogg': Out of memory.` and client
  crashes `0xC0000005` before tick 0. No metrics were produced.
- This is recorded honestly as host-capacity/resource-limited, not attributed as a product defect.
  16-peer capacity remains unproven on this host; verifying it needs a higher-memory runner or a
  memory-reduced dedicated headless mode follow-up.
- The 3-peer and 8-peer runs above are the measured PASS results; do not claim 16-peer PASS.

Budget assertions enforced by the tool: max input bundle payload <= 1200 bytes, max UDP packet <= 1212
bytes, per-player frame exactly 48 bytes/tick, per-player bundle payload <= 48 B/tick (up to 16 players ->
776 B bundle + 12 B UDP header = 788 B, within budget), observed maxima consistent with the computed
bounds, all peer determinism traces byte-identical, no checksum/desync divergence, all processes exit 0,
and non-empty host `net_metrics` with nonzero UDP tx/rx.

## Verification summary (verify2, same build)

- `Tools/net_fuzz.py --seconds 20`: PASS — 361 TCP packets, 1444 UDP datagrams; host+client alive and
  ticking after fuzz, no crash markers.
- Record/replay (`-net-record-input` then `-headless -net-replay`): PASS — `NET REPLAY OK ticks=120
  finalHash=4192719269561934170`; malformed/truncated/missing-end logs fail closed with detail and nonzero
  exit.
- Lockstep/lobby: 2-peer direct lockstep (120 and 600 ticks), dedicated-host lockstep, drop-client, lobby
  4/4 including clean End, and dedicated+record/replay smokes PASS with identical traces where compared.
- `-require-encryption`: Phase 7 evidence recorded the earlier fail-closed "not supported until Phase 9"
  error; Phase 9 now implements it (requires host mode, AEAD control + UDP MAC, rejects plaintext with
  typed `EncryptionRequired`; see `.context/NET-PROTOCOL.md` Section 16).

## Known limits / notes

- 16-peer run is a local/nightly measurement (16 processes); at 32 GB RAM / 12 logical CPUs it is
  resource-limited at startup as described above. CI/RunTests does not attempt 16 peers: it runs the short
  `-netselftest --fuzz`, `net_fuzz.py --seconds 5` (with an established client), and 2-peer
  lockstep/lobby/replay smokes only.
- 16 full game processes (each loading all Data modules) can exceed host RAM/CPU; observed failure codes
  on Windows: `0xC0000005` access violation, `0xE06D7363` unhandled C++ exception (typically
  `std::bad_alloc` under memory pressure). On timeout/failure the tool kills+waits all processes, prints
  exit codes, preserves logs, and reports the resource-limited result honestly (peer count actually
  reached, timeout reason, host log tail) instead of claiming a pass. A static audit of 16-slot/human
  paths (roster/arrays/rate limiters/loops) found no 16-specific out-of-bounds index; add guards where
  cheap and treat 16-peer failure first as a resource/host-capacity signal.
- No secrets/chat bodies are logged; `-net-log` rotates at 4 MiB and flushes per line; log lines are
  capped at 512 bytes. `-maxplayers` is the human peer cap and `-net-slots` is the total logical slot
  count (default 16 for `-host`); both argument orders behave identically.
