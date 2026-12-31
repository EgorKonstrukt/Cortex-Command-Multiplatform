# Multiplayer Guide (Phase 10)

This document covers hosting and joining LAN/internet matches in Cortex Command Multiplatform, the
optional password/encryption security features, manual port forwarding, the dedicated/tournament
host checklist, and the Phase 10 restart-only rejoin/spectator fallback. Protocol details are in
`.context/NET-PROTOCOL.md` (Section 17 for the fallback); the security threat model and review are in
`.context/NET-SECURITY-REVIEW.md`.

## 1. Ports and transport

- The game uses **port 47600** for both **TCP** (lobby/chat/control/orders/checksums) and **UDP**
  (input bundles). Both protocols must be reachable on the same numeric port for internet play.
- Default port 47600; change it with `-port`/`-net-port` or the Host Setup port field. If you change the
  port, forward the new TCP+UDP port instead.
- There is **no NAT punch-through and no relay**: at least one peer must be reachable (LAN, port
  forwarding, or best-effort UPnP/NAT-PMP).
- Networking protocol version is **2** (Phase 9 security handshake). All players must run the same
  build: an older v1 client is rejected with a protocol version mismatch (`VersionMismatch`), and a
  v1 host fails fast on the unknown v2 `HandshakeCapabilities` message (`ProtocolError`); no
  downgrade occurs either way.

## 2. Hosting and joining

### LAN

1. Main Menu -> Multiplayer.
2. Host: choose **Host Lobby**, set player name/port/max players, optional password / require
   encryption, then Start Host. Other LAN players see the room in the browser (UDP broadcast discovery)
   or can join by direct IP (`ip` or `ip:port`).
3. All players must use the same game version, activity, scenario, and active mod manifest digest
   (official `Data/` + enabled mods). Mismatched mods can optionally be offered verified opt-in sync by
   a host that enables **Allow mod sync** in Host Setup (clients must consent; staging/replace rules
   apply; restart may be required). **Allow mod sync cannot be combined with a host password or
   Require encryption**: plaintext mod-sync negotiation is disabled in secure mode and the game rejects
   that combination with a visible error (align mods beforehand or disable the password/encryption).

### Internet

1. Host: either let the host map TCP+UDP when **UPnP/NAT-PMP** is enabled (Host Setup toggle or
   `Settings.ini` `EnableUPnP`, default OFF), or forward TCP+UDP 47600 manually on the router to the
   host machine's LAN IPv4 address. Windows Firewall must allow the game executable.
2. Clients join by the host's public IP and port (`-net-join <ip>[:port]` or the browser address field).
3. Keep UPnP/NAT-PMP as best-effort convenience only: some routers disable it, NAT-PMP gateway
   auto-discovery on Windows is not implemented in this version (UPnP IGD is attempted), and PCP is not
   implemented. Failure never blocks hosting; the game logs guidance to forward manually.

### Dedicated / headless host

```
Cortex Command.exe -headless -host -port 47600 -maxplayers 8 -autostart
```

- `-host` implies `-headless`, default 16 logical slots (`-net-slots` overrides), `-maxplayers` caps
  human peers, `-autostart` starts when configured clients have joined.
- `-net-log <path>` writes structured `key=value` logs (bounded/rotated); `-net-record-input <path>`
  records the match input log for replay (`-net-replay <path>`).
- Headless password comes only from the environment: `CCCP_NET_PASSWORD` on the host, and
  `CCCP_NET_CLIENT_PASSWORD` (or `CCCP_NET_PASSWORD`) on a headless client. Passwords are never CLI
  arguments, never logged, and are zeroized after use.
- `-require-encryption` makes the host require an encrypted session and reject plaintext clients with a
  typed `EncryptionRequired` error. Without a password, the host is **not authenticated** (see below).
- Password-protected hosts read the host password only from the UI or `CCCP_NET_PASSWORD` (clients:
  `CCCP_NET_CLIENT_PASSWORD` or `CCCP_NET_PASSWORD`). Passwords longer than **64 bytes** are rejected
  early with a visible error. Passwords are never CLI arguments, never logged, and are zeroized from
  internal copies after use (best-effort for process environment/allocator copies).

## 3. Password and encryption labels

- Default sessions are **UNENCRYPTED** and are visibly labeled as such in the room info line, the
  in-game overlay (`UNENCRYPTED session` / `[UNENCRYPTED]`), and logs (`event=security encrypted=0`).
  Plaintext sessions still work offline/LAN as before.
- Configured policy (`password required` / `encryption required`) is shown separately from active
  session state (`ENCRYPTED`, `ENCRYPTED + PASSWORD`); before a client completes the handshake the room
  shows the secure handshake as pending/configured, not as an active encrypted session.
- Setting a **host password** enables password challenge-response authentication and secure mode. The
  password itself is never sent on the wire; the client proves knowledge with an Argon2id-derived keyed
  proof (4 MiB, 3 passes) bound to a per-connection challenge, ephemeral keys, offer flags and
  capabilities. Both sides mix the Argon2id password key into the session key derivation, so:
  - the password-protected **host is authenticated** to the client (`ENCRYPTED + PASSWORD`,
    `login=challenge`, and the structured log line carries the non-secret `host_auth=password`
    status field verbatim), and a fake host/corrupted host proof fails `AuthFailed`;
  - a wrong password shows **Authentication failed (wrong password or host failed authentication)**
    (`AuthFailed`); a password-protected host where the client supplied no password shows **Password
    required** (`PasswordRequired`).
- **Require encryption** (Host Setup toggle or `-require-encryption`) enables X25519 key exchange +
  XChaCha20-Poly1305 AEAD-protected TCP control (lobby/chat/manifests/orders/checksums) and token-bound
  BLAKE2b MAC + anti-replay for UDP input bundles, without requiring a password. Plaintext clients are
  rejected with **Host requires an encrypted session** (`EncryptionRequired`). Without a password there
  is no host authentication: a man-in-the-middle can complete the key exchange, so clients label this
  mode **`ENCRYPTED (unauthenticated host)`** (logged as `host_auth=unauthenticated`, visible in the
  structured log like `host_auth=password`). Use a password when you need host authentication.
- Secure sessions are labeled in the room info line/overlay/logs (`event=security encrypted=1`). A
  client configured with a join password expects a secure handshake and rejects a plaintext host
  response (no downgrade). Passwords are masked in the UI, held in memory only, never persisted in
  `Settings.ini`, and overwritten/cleared from the text boxes on submit/leave.
- Passwords/proofs are never logged and chat bodies are not logged by structured net logs. Use a strong
  password for internet/tournament sessions (see security review: captured proofs remain subject to
  offline guessing hardened by 4 MiB Argon2id). Auth attempts are rate-limited per source IP first
  and then globally (one flooding address cannot exhaust the shared budget), and the host caps
  concurrent pending handshakes per source IP (plus a global secure-pending cap) so one address
  cannot occupy every handshake slot.

## 4. Manual port forwarding checklist

1. Give the host machine a static LAN IP (DHCP reservation).
2. Forward **TCP 47600** and **UDP 47600** (or your chosen `-port`) to that LAN IP.
3. Allow the game executable in the Windows firewall (or equivalent on Linux/Android).
4. Verify from outside: `-net-join <public-ip>:47600` from another network. If LAN works but internet
   does not, the router/NAT or firewall is blocking TCP or UDP; UPnP/NAT-PMP only helps when the router
   supports it and the setting is enabled.
5. Change the port if 47600 is already used: forward the new TCP+UDP port and pass `-port <n>` on the
   host and `-net-join <ip>:<n>` on clients.

## 5. Dedicated / tournament host checklist

- Run a **trusted headless host** (`-host`) on a machine you control. The host is the referee; clients
  are not trusted. There is **no client anti-cheat guarantee**.
- **Allowlist mods / prefer no mods**: tournament sessions should use official `Data/` only (or a
  pre-approved allowlist), with all peers pre-installed with the exact same mod manifest. Mod sync is
  plaintext during its handshake phase, so the game fails closed when `Allow mod sync` is combined with
  a password or `-require-encryption`; do not expect mod sync in secure tournament sessions.
- Enable **`-require-encryption`** and set a strong password via `CCCP_NET_PASSWORD` for internet/
  tournament sessions (password mode authenticates the host; `-require-encryption` alone encrypts but
  does not authenticate the host); verify the room/overlay/logs show `ENCRYPTED + PASSWORD` and
  `login=challenge`.
- Enable **checksum auditing** in logs (`event=checksum`/`desync` events are always logged); be aware
  checksums detect simulation divergence (desync), not cheating.
- Record **saved input logs** (`-net-record-input <path>`) for replay/audit and archive the
  `-net-log <path>` structured log (bounded/rotated; contains no passwords/keys/chat bodies).
- **Rejoin/spectator policy (Phase 10):** mid-match rejoin and spectators are **disabled** (visible
  `ShuttingDown` reject with the restart-only fallback reason; AI takes over a dropped slot after the
  10 s grace). Tournament matches that cannot tolerate a dropped player must use stable connections;
  the only recovery is to restart a fresh match, and the recorded input log remains the offline
  audit artifact. Do not advertise rejoin/spectator capability for this build.
- Use a fixed seed (`-seed`), the same game version, and the default activity/scenario on all peers.
- Verify the router/firewall forwards TCP+UDP 47600; optionally enable UPnP/NAT-PMP but do not rely on
  it for tournaments. The mapper is local-network only, bounded in wall time, validates NAT-PMP source
  IP/port and UPnP responder/LOCATION/controlURL hosts against private endpoints, rejects malformed/
  injected URL/XML input, and unmaps partial mappings on stop. It is not a general URL fetcher.
- Privacy: structured logs contain ids, slot numbers, checksums, reasons and timing, never chat text
  or secrets; logs are size-bounded and rotated (`*.1`). Treat logs/input logs as match records.

## 6. Rejoin, spectator, and restart-only fallback

Phase 10's risk gate selected the card-allowed fallback **restart-only rejoin**. No snapshot/replay
resync or spectator mode is shipped in v1; the decision and feasibility evidence are recorded in
`.context/RESYNC-DECISION.md`.

- **When a player drops:** the host stalls visibly ("waiting for slot X"). After the 10 s grace
  timeout (`c_GraceTimeoutMs`) the host converts the missing human slot to deterministic AI with a
  reliable `SlotControlOrder` applied at an explicit tick by every peer. The slot stays AI for the
  rest of the match and **cannot be reclaimed** by reconnecting.
- **Rejoin is disabled:** a client attempting a mid-match/late join is rejected fast with the
  existing typed `HandshakeReject` reason `ShuttingDown` and the visible detail
  `rejoin disabled: restart-only fallback (Phase 10); host must restart the match`. The rejected peer
  never receives a slot and the host roster/peers are not modified. The in-game overlay shows
  `(rejoin disabled - restart match)` next to `AI/no-input slots`; a clean match end shows
  `Match ended - rejoin disabled, restart match`.
- **Spectators are disabled:** the lobby's `Spectator disabled` toggle is disabled and the full-width
  room info line shows `rejoin/spectator disabled (restart-only fallback)`. Spectator lobby updates
  are refused in an editable lobby with the visible detail `spectators are disabled (restart-only
  rejoin fallback; Phase 10)` (after start, `LobbyError(AlreadyStarted)` takes precedence), and
  starting a match with a spectator slot is still refused. There is no mid-match spectator join.
- **How to restart a match:** end/leave the current match, then the host starts a fresh lobby/match
  with the same activity, scenario, seed and SimConfig (UI host/join flow, or a fresh dedicated
  `-host`/`-net-host` process). Every player joins the new session normally; a restart is a new
  session and does **not** restore in-match state.
- **Offline audit of a recorded match:** run the host with `-net-record-input <path>` (bounded
  whole-match input log). Afterwards `Cortex Command.exe -headless -net-replay <path>` re-simulates
  the recorded match, applies recorded slot orders (including AI takeovers), verifies checkpoints
  and prints `NET REPLAY OK ticks=<n> finalHash=<h>` (nonzero exit on any mismatch). Log bounds:
  64 MiB file, 2,000,000 records, whole-match version 1 (no tick-range/seek API).
- **Known gaps:** no mid-match rejoin, no spectator mode, no host migration/hot-join, no snapshot
  restore; a dropped human becomes AI permanently. Revisit this fallback only after Lua/RNG state
  serialization, a complete deterministic simulation snapshot with a stronger canonical hash,
  input-log segmenting/retention, a resync protocol/state machine, and a PASS on the cross-platform
  determinism gate (including on-device Android).

## 7. Troubleshooting

| Symptom | Likely cause / action |
|---|---|
| "Password required" | Host is password-protected; enter the join password in the browser password field (or set `CCCP_NET_CLIENT_PASSWORD`/`CCCP_NET_PASSWORD` for headless clients). |
| "Authentication failed (wrong password or host failed authentication)" | Wrong join password, or the host failed password-mode host authentication (`AuthFailed`). Re-enter and retry; avoid connecting to an unexpected host. |
| "Host requires an encrypted session" | Host used `-require-encryption`/Require encryption; use a current client build with security support. |
| "Mod mismatch" | Active mods differ; for plaintext sessions host **Allow mod sync** (clients consent) may be used, otherwise align installed mods and rejoin. Mod sync cannot be combined with password/encryption security. |
| Joining LAN works, internet fails | Forward TCP+UDP 47600 (or chosen port) to the host; check firewall; NAT punch-through/relay is not available. |
| UPnP/NAT-PMP failed log line | Router lacks/disabled UPnP IGD or NAT-PMP; forward the port manually; hosting still works. |
| Session shows UNENCRYPTED | No host password/Require encryption was set; expected plaintext default. |
| Client disconnected / match stalled | Host waits visibly for the missing slot; the 10 s grace timeout converts the slot to deterministic AI. Rejoin is disabled (restart-only fallback); the host must start a fresh match. Host loss ends the match. |
| "rejoin disabled: restart-only fallback (Phase 10)" | Mid-match/late join is disabled by the Phase 10 fallback. End/leave and start a fresh lobby/match with the same activity/scenario/seed. |
| Spectators disabled | Phase 10 fallback: spectators are disabled at lobby start and mid-match; the spectator toggle is disabled with the visible reason. |
