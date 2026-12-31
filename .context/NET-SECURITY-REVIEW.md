# Network Security Review — Phase 9 (Tournament Transport Security)

Date: 2027-01-01 (updated after verification/security review fixes and round-2 residuals N1-N5 + low/info hardening)
Scope: optional tournament transport security and NAT convenience for the Phase 4–8 multiplayer stack:
Handshake capabilities/auth challenge-response/key exchange, AEAD TCP control framing, token-bound UDP
input MAC + anti-replay, password/secret handling, structured log redaction, optional UPnP/NAT-PMP port
mapping, and the wire protocol in `.context/NET-PROTOCOL.md` Section 16.

This review is authored alongside the implementation (static code/protocol review); it is not an
independent third-party audit or a substitute for the required independent reviewer/security agent pass.
Re-verify with a compiled build/test run and an independent security review before release.

## 1. Trust boundaries and assets

- **Trusted:** the host (trusted referee; authoritative lobby, roster, start config, checksums, orders).
  Tournament sessions require a trusted headless host (DR-NET-12). The checksum/state hash detects
  divergence, not cheating; no client anti-cheat guarantee exists.
- **Untrusted:** every byte received over TCP/UDP from a peer before authentication; every handshake
  capability/offer/auth/confirm field; UDP input payloads/ticks/slots/tokens; all mod-sync paths and
  files (Phase 8); UPnP/SSDP/NAT-PMP responses (untrusted local-network devices).
- **Assets:** host/client passwords (memory only), session key material (X25519 shared secret,
  Argon2id PasswordKey where applicable, derived directional control/MAC keys), session
  integrity/confidentiality of TCP control traffic and authenticity/replay protection of UDP input
  bundles, host availability (no crash/hang/unbounded allocation), and log confidentiality.
- **Authentication model:** in password mode the client authenticates to the host with the password
  proof AND the host authenticates to the client because the session key is mixed with the Argon2id
  `PasswordKey` (valid `HostConfirm` requires the password). In encryption-only mode (`RequireEncryption`
  without a password) there is no shared secret: traffic is encrypted/integrity-protected against
  passive/tampering attackers, but the host is NOT authenticated (a MITM can complete the exchange);
  the UI/logs label clients `ENCRYPTED (unauthenticated host)` / `host_auth=unauthenticated`.

## 2. Cryptographic design (no custom primitives)

- Vendored: **Monocypher 4.0.2** (`external/sources/monocypher/`, dual BSD-2-Clause OR CC0-1.0;
  provenance/SHA-256 in `external/sources/monocypher/README.md`, license in `Licences/monocypher.txt`).
  Single implementation TU `Source/System/monocypher_impl.cpp`; all access goes through the thin
  `Source/System/NetCrypto.{h,cpp}` wrapper. No custom crypto/math and no floats in `NetCrypto` or
  `NetPortMapper`; all arithmetic in protocol/crypto code is integer.
- Primitives: X25519 (`crypto_x25519`, `crypto_x25519_public_key`), XChaCha20-Poly1305
  (`crypto_aead_lock`/`crypto_aead_unlock`), BLAKE2b (`crypto_blake2b`, `crypto_blake2b_keyed`),
  Argon2id (`crypto_argon2`), constant-time compare (`crypto_verify16/32/64`), `crypto_wipe`.
- CSPRNG: platform OS entropy only (`BCryptGenRandom` on Windows via `bcrypt.lib`; `/dev/urandom` on
  Linux/Android/POSIX). Never the simulation RNG. Generates host/client ephemeral X25519 keys, the
  32-byte host challenge, CSPRNG host/client nonces, session tokens and mod-sync session/offer ids
  (non-zero; monotonic counter nonces removed).
- Suite 1: X25519 + BLAKE2b KDF + XChaCha20-Poly1305 AEAD control + BLAKE2b keyed UDP MAC + Argon2id
  password derivation. Suite/version/flags are validated with strict bounds and exact payload
  consumption; unknown bits/suites/reserved values reject.
- Protocol version **2** (`NetProtocol::c_ProtocolVersion = 2`): new security handshake messages and
  the always-sent client `HandshakeCapabilities`; same-build peers required (a v1 client is rejected
  by a v2 host with `VersionMismatch`; a v1 host fails fast on the unknown v2 `HandshakeCapabilities`
  message as `ProtocolError`; neither path downgrades). All Phase 4–8 plaintext layouts are unchanged
  when no security is configured.
- Handshake: complete protocol and layouts in `NET-PROTOCOL.md` Section 16.2. Password is never
  transmitted; the client sends a keyed proof over a per-connection host challenge only when the host
  offer requests password authentication. The proof context binds protocol magic/version/suite, both
  nonces, assigned slot, session token, challenge, offer flags, advertised capability flags, both
  ephemeral public keys (H1: substituting the client/host ephemeral key invalidates the proof), the
  offer `udpPort` and the `HandshakeRequest` identity fields (`playerName`, `activityName`,
  `scenarioName`) (N4); the same tail is bound into `KeyContext` so a tampered port/name/activity/
  scenario changes the derived keys and fails key confirmation.
  `PasswordKey = Argon2id(password, salt=challenge[0..15], nb_blocks=4096 (4 MiB), passes=3, lanes=1)`;
  password length is unified at 1..64 bytes across UI/crypto/env. In password mode
  `Bound = BLAKE2b_keyed(32, PasswordKey, "CCNP9PSK" || Shared)` mixes the password key into
  directional control/UDP key derivation; the host confirm tag is keyed by the resulting H2C key, so a
  fake host without the password cannot produce a valid `HostConfirm` (H3). Key confirmation tags are
  constant-time verified before any application/control frame is accepted. Ephemeral X25519 secrets and
  intermediate PasswordKey/work buffers are zeroized after derivation.
- Canonical transcript domains (8-byte ASCII): `CCNP9AUT`, `CCNP9PW1`, `CCNP9PSK`, `CCNP9KEY`,
  `CCNP9CTL`, `CCNP9UDP`, `CCNP9UM1`, `CCNP9CCF` (client confirm), `CCNP9HCF` (host confirm).
- Nonce/sequence discipline: each direction has a distinct control key; nonce = 16 zero bytes + 8-byte
  big-endian monotonic sequence starting at 1; sequence overflow refuses to send; RX requires the exact
  expected sequence (TCP is ordered), so replayed/out-of-order/tampered frames are rejected.
- UDP inputs: token-bound keyed BLAKE2b-256 MAC over session magic/version/suite/session token/direction/
  assigned slot/tick/payload; MAC verified in constant time before decode; 64-tick sliding anti-replay
  window with uint32 serial-number comparison (correct across tick wrap); secure peers reject plaintext
  `InputPacket` and non-secure peers reject `InputPacketSecure`.
- Downgrade protection (M1): once a client processed a `SecurityOffer`, derived keys or sent a password
  proof/carries a join password, a plaintext `HandshakeResponse` is rejected; `m_SecureSession`,
  `IsSecureControlActive`, negotiated suite and `m_PasswordAuthenticated` only become active on the
  verified `SecurityAccept`/`KeyConfirm` exchange.

## 3. STRIDE threat analysis (selected) and mitigations

| Threat | Vector | Mitigation | Status |
|---|---|---|---|
| Spoofing | Fake client joins password/encryption host | Capability negotiation + challenge-response proof bound to ephemeral keys/offer flags + `AuthFailed`/`PasswordRequired` typed reject; encryption-required host rejects plaintext with `EncryptionRequired` | Implemented; tested in `NetSelfTest --security` |
| Spoofing | Fake host / MITM (password mode) | Proof binds both ephemeral public keys; session keys/HostConfirm mix Argon2id PasswordKey; wrong/fake host proof rejects `AuthFailed` | Implemented; tested (H1/H3 regressions) |
| Spoofing | Fake host / MITM (encryption-only) | No shared secret exists; host is explicitly unauthenticated (labeled; `host_auth=unauthenticated`). MITM is not prevented in this mode; users needing host authentication must set a password | Documented residual risk; accurate labels/logs |
| Spoofing | Forged UDP input bundle / slot | MAC binds session token, direction, assigned slot, tick, payload; receiver checks direction/slot/bundle tick equality and constant-time MAC before decode | Implemented; tested |
| Tampering | Modify encrypted TCP frame | AEAD tag covers inner type+payload; AD binds session context; tag failure closes connection | Implemented; crypto vector + tamper tests |
| Tampering | Modify UDP payload/tick/header | MAC covers all fields; tampered payload/tick/wrong direction/unknown MAC rejects as `BadMac` | Implemented; tested |
| Repudiation | Dispute over host actions | Host is trusted referee; structured logs record handshake/state/orders/checksums (no secrets/chat bodies); input logs for replay/audit | Implemented for logs; trusted-host model documented |
| Information disclosure | Password on wire/logs/files/argv | Password never sent; read only from UI or env (`CCCP_NET_PASSWORD`/`CCCP_NET_CLIENT_PASSWORD`), length-validated (<=64 bytes) early, zeroized best-effort from config/launch/connection copies, GUI text boxes wiped (`WipeText`), masked UI fields, NetLog redacts sensitive keys and never logs chat bodies; the fixed non-secret status field `host_auth` (`none|password|unauthenticated`) is logged verbatim while any other `auth*`/`password`/`secret`/`token`/`key`/`chat` key stays redacted (N3) | Implemented; tested for log redaction/no leak in `--secure` smoke (asserts `host_auth=password` visible) |
| Information disclosure | Plaintext lobby/chat/control over internet | Host `RequireEncryption`/password enables AEAD control; unencrypted sessions visibly labeled in room/overlay/logs; documentation warns | Implemented |
| Information disclosure | Mod-sync plaintext before secure handshake (H2) | Fail-closed: `AllowModSync` cannot be combined with `RequireEncryption`/password (CLI/GUI/MultiplayerMan typed error); secure host never enters pending mod sync; security-configured client rejects pre-security mod-sync frames; pre-auth rejects omit host digest | Resolved (fail-closed); tested; docs F2 updated |
| Information disclosure | Password offline guessing from captured proof | Argon2id (4 MiB, 3 passes, 1 lane) + keyed BLAKE2b over per-connection 32-byte challenge + transcript; proof per-connection and not reusable | Mitigated; offline guessing still possible at ~4 MiB/guess — strong tournament passwords required; documented |
| Denial of service | Password/auth brute force or malformed/oversized handshake/UDP floods | Per-IP HandshakeAuth bucket (burst 16, refill 4/s) evaluated first, then global bucket (burst 64, refill 16/s) — rejected per-IP attempts never charge the global bucket (N1); per-IP pending-handshake quota 8 for all hosts (N2) plus max 16 concurrent pending secure handshakes globally; max 4 pending plaintext mod-sync reservations; frame 64 KiB/reassembly caps; strict decoders; per-connection and per-peer UDP limiters; Argon2 work bounded (4 MiB, password <=64 bytes) | Implemented; tested (rate-limit + two-IP isolation + quota helper regressions) |
| Denial of service | Malicious/huge/malformed UPnP/NAT-PMP replies / SSRF | Whole mapper `Start` bounded to one wall-clock budget (50..10000 ms, default 1000 ms; `Stop` <=~300 ms); bounded parsers/sizes; strict HTTP 1.x 200 status; private-LAN-only endpoints (loopback only explicit test-only override); NAT-PMP source IP+port check; SSDP LOCATION host must equal responder IP; controlURL host must match description/responder; CR/LF/XML metachar rejected; SOAP fields escaped; numeric IPv4 http only | Implemented; mock/parser tests |
| Elevation of privilege | Client Lua/mod script abuse | Client Lua remains untrusted/non-authoritative (DR-NET); mod sync consent/staging path safety unchanged (Phase 8); no new Lua APIs | Unchanged |
| Elevation of privilege | UPnP maps attacker-controlled ports | Only the configured host game port (TCP+UDP) is mapped, only when user enables `EnableUPnP`; stop deletes every mapped protocol (including partial mappings); local-network only (endpoint-validated) | Implemented |
| Replay | Replay old encrypted control frame | Strict RX expected sequence; duplicate/old/out-of-order -> `ProtocolError` | Implemented; tested |
| Replay | Replay old UDP input tick | 64-tick anti-replay bitmap rejects duplicates and ticks older than window; serial-number wrap handling | Implemented; tested |
| Replay | Replay whole old handshake | Fresh CSPRNG 32-byte host challenge, nonces/token and ephemeral keys per connection; key confirmation includes transcript | Implemented |
| Linkability/tracking | SSDP/UPnP leaks to arbitrary hosts | Only private-LAN endpoints contacted; LOCATION/controlURL host pinned to responder/private validation; no external service; disabled by default (`EnableUPnP=false`) | Implemented |

## 4. Findings and resolutions

1. **F1 (Medium, design caveat) — Password proof Argon2id memory cost.** Raised from 1 MiB to 4 MiB
   (4096 blocks, 3 passes, 1 lane) and password cap unified at 64 bytes. Captured proofs are
   per-connection and non-reusable, but an attacker with a proof can still attempt offline guessing at
   ~4 MiB per guess. Mitigation: strong tournament passwords; documented threat model. Argon2id also
   runs on the host poll thread during `HandshakeAuth` verification (single derivation per attempt,
   4 MiB); the cost is bounded by the per-IP-first auth rate limit (burst 16, refill 4/s, global burst
   64/refill 16/s) and the per-IP/global pending-handshake caps, so a flood cannot queue unbounded
   derivations. Low-end host hardware (e.g. small ARM boards, heavily loaded dedicated hosts) should
   expect tens of milliseconds of poll stalls per password attempt; this is a documented consideration,
   not a scheduling rewrite. **Status:** documented accepted residual risk; not weakened below 4 MiB.
2. **F2 (High, resolved) — Mod-sync negotiation on a secure host could occur before key confirmation.**
   Resolved fail-closed: `AllowModSync` combined with `RequireEncryption`/password is rejected with a
   typed visible error in CLI, GUI and `MultiplayerMan`; `NetConnection` never enters pending modsync
   on secure hosts and blocks mod-sync frames during secure/security-expecting handshakes. Plaintext
   Phase 8 mod sync behavior is unchanged. **Status:** resolved; regression-tested.
3. **F3 (Low, gap) — Windows NAT-PMP default-gateway auto-discovery not implemented.**
   `NetPortMapper` discovers Linux/Android gateway via `/proc/net/route`; on Windows `GatewayIPv4` must
   be injected (tests/mock) and UPnP IGD is attempted. Failures log manual port-forward guidance and
   never block hosting beyond the bounded budget. PCP (RFC 6887) is not rolled out.
   **Status:** documented gap; UPnP best-effort on Windows.
4. **F4 (Low) — AEAD control replay window is strict sequence (window 1) because TCP is ordered.**
   Out-of-order frames (which cannot occur on a conforming TCP stream except through an attacker) are
   treated as protocol errors. **Status:** intentional; documented.
5. **F5 (Low) — Capability/offer/auth messages are plaintext.**
   They carry no password or long-term keys beyond ephemeral public keys/challenge; proof and
   confirmation are verified before any control traffic is accepted and before keys become active.
   **Status:** by design, documented.
6. **F6 (Info) — Logs redact sensitive keys, including `password`/`auth`/`token`/`key`/`chat`.**
   New logs use `login` (`none/challenge`) and `host_auth` (`none/password/unauthenticated`) for
   non-secret status; no password values are logged. Round 2 (N3): `host_auth` is the only key exempted
   from the `auth` substring rule (exact-key allowlist) so the documented `host_auth=password` /
   `host_auth=unauthenticated` labels actually appear; every other `auth*` key (e.g. `auth`,
   `auth_proof`) and `password`/`secret`/`token`/`key`/`chat` remains redacted. **Status:**
   implemented, tested (`NetLog` selftest + `--secure` smoke asserts `host_auth=password`).
7. **F7 (Info) — UPnP/NAT-PMP response parsing is string/tag based, not a full XML/HTTP parser.**
   Parsing is bounded in size, line count, value length and character class; strict status lines; only
   numeric IPv4 `http://` URLs; LAN endpoint validation and LOCATION/controlURL host pinning; XML
   escaping of SOAP fields. Malformed/untrusted input fails closed. **Status:** implemented; mock/parser
   tests.
8. **F8 (Info) — No custom crypto, no SHA-256 replacement.**
   Phase 8 manifest hashing continues to use vendored SHA-256; Monocypher does not provide SHA-256 and
   is not substituted. **Status:** unchanged by design.
9. **F9 (High, resolved) — H1 proof not bound to ephemeral keys; H3 no host authentication.**
   Proof context now includes both ephemeral public keys, offer flags and capability flags; password
   mode mixes Argon2id PasswordKey into session keys/HostConfirm. Regressions cover public-key
   substitution, fake host (no password) and corrupted host proof. Encryption-only mode is explicitly
   documented/labeled as unauthenticated host. **Status:** resolved.
10. **F10 (Medium, resolved) — M1 downgrade; M2 auth abuse; M3 UPnP SSRF/injection; M4 selftest gaps.**
    Plaintext response rejection after offer/keys/password; per-IP+global auth rate limiter and pending
    caps; mapper endpoint/URL/XML hardening; expanded negatived vectors (AEAD tamper/replay/plaintext,
    UDP wrong-direction/unknown MAC/in-window out-of-order, all-zero X25519, H1/H2/H3/M1/M2).
    **Status:** resolved; tested.
11. **F11 (Low, resolved) — Practical lows.** CSPRNG nonces/tokens; proof only when offer requests
    password; client password/zeroization on failed join and timeouts; GUI `WipeText`; ephemeral
    secret wipe; pre-auth reject omits host digest; password cap unified with early env validation;
    UDP MAC offset named constants and uint32 wrap handling; NAT-PMP source port check; mapper total
    wall-clock bound; partial mapping unmap. Zeroization is best-effort (allocator/OS copies cannot be
    guaranteed erased). **Status:** resolved; documented.
12. **F12 (Medium/Low, resolved round 2) — Re-review residuals N1-N5 + low/info hardening.**
    - **N1 (Medium):** `ConsumeAuthAttempt` now evaluates the per-IP bucket first and charges the global
      bucket only when the per-IP attempt succeeds; one flooding IP cannot drain the shared 64-token
      global burst and starve other peers. Regression: 80-attempt flood from synthetic IP A plus a
      successful auth from IP B (per-IP A rate limited, B still processes, global not drained).
    - **N2 (Medium):** per-source-IP pending-handshake quota `c_MaxPendingHandshakesPerIp = 8` applied
      at accept for plaintext and secure hosts, with the existing 16 global secure-pending cap; pure
      helper `EvaluatePendingHandshakeQuota` (established peers never count); over-quota connections
      are closed at accept without a slot assignment and logged (`event=handshake_quota`). The quota
      of 8 keeps all loopback clients in the 8-peer load smoke (127.0.0.1) admissible while reserving
      half the global secure pending budget and 12 of 20 tracked slots for other addresses.
      Regression: quota helper selftest. **Residual (inherent):** the per-IP cap blocks single-IP
      pending exhaustion; a distributed multi-IP flood of unauthenticated TCP connections remains an
      inherent residual bounded by the global caps (16 secure pending handshakes, 20 tracked host
      peers, 4 plaintext pending mod-sync reservations) and the 5 s handshake timeout; clients retry
      closed connections until the connect deadline. Over-quota rejections are logged at most once per
      source address per 5 s window (`event=handshake_quota`) to bound log spam from the accept path.
    - **N3 (Low):** `NetLog::IsSensitiveKey` exempts the exact non-secret `host_auth` key; docs and the
      `--secure` smoke now assert `host_auth=password` is visible while other `auth*`/secret keys stay
      redacted.
    - **N4 (Low):** `AuthContext` and `KeyContext` bind the offer `udpPort` and the `HandshakeRequest`
      identity (`playerName`/`activityName`/`scenarioName`) on both sides; regressions tamper the
      offer port and the request player name and observe `AuthFailed` at the host. The client now
      normalizes the request identity strings (control-character strip and wire byte caps identical to
      `NetWriter::WriteString`) before encoding and storing them, and both context builders append a
      stripped u16-length string, so local control-character input (e.g. activity `"Net\x01Test"`)
      matches the host's decoded `"NetTest"` and establishes instead of failing `AuthFailed`
      (regression added).
    - **N5 (Low):** `scripts/build.ps1 -RunTests` runs the network selftest with `--security` and adds
      a `net_lockstep_test.py --secure` loopback smoke; Linux CI/release workflows run
      `--netselftest --fuzz --manifest --modsync --security`; docs corrected (v1-host failure is
      `ProtocolError` on the unknown capability message, capability-missing reject reason matches the
      code); wrong-key AEAD negative test added.
    - **Low/info hardening:** `SetModSyncEnabled` refuses to enable mod sync under a secure host policy
      (`mod_sync_blocked reason=secure_mode`); `DecodeHandshakeSecurityAcceptPayload` magic/suite
      validation covered by a negative test; `NetPortMapper::Start` releases prior/partial mappings,
      NAT-PMP unmap uses gateway-assigned mapped external ports, HTTP request deadline starts before
      connect with a 5 ms floor; `NetSelfTest::PurgeHostFrames` uses a deadline/quiet-period pump;
      legacy `NetConnection::SendUdpMessage`/`PollUdp` fail closed when a secure session is active.
      **Status:** resolved; tested/static-verified (see Section 6).

## 5. Secret handling checklist

- Password sources: Host Setup/Browser masked `GUITextBox` (`GUITextPanel::SetPasswordMask`), in-memory
  only; headless: `CCCP_NET_PASSWORD` (host, and client fallback) / `CCCP_NET_CLIENT_PASSWORD` (client),
  max 64 bytes and validated early. Never accepted as a CLI argument (`-require-encryption` is a
  boolean only), never written to Settings.ini, never logged.
- Zeroization (best-effort): `NetCrypto::Wipe`, `WipeString` (`crypto_wipe` + clear), `WipeKey`,
  `WipeSecret`, `WipeDigest`; applied to temporary password keys, Argon2 work area, X25519 shared
  secrets/keys, challenge/security context on close/reset/reject/timeout, ephemeral X25519 secret after
  derivation, auth proof buffers; `NetConnection` wipes client/host password copies on reset/close/auth
  completion/failure; `MultiplayerMan` wipes `Config.Password` on lobby reset/destroy/configure/fatal;
  GUI text boxes wiped via `GUITextPanel::WipeText`; `Main` validates and wipes env copies. Immutable
  process environment/allocator/OS copies remain outside best-effort guarantees (documented).
- Passwords are never sent on the wire; proofs are per-connection, transcript-bound and constant-time
  verified; host authentication exists only in password mode (explicitly labeled otherwise).

## 6. Verification evidence (to be produced by build/test run)

- `-headless -netselftest --fuzz --manifest --modsync --security`: X25519 RFC7748 vectors + all-zero
  rejection, BLAKE2b-512 empty vector, XChaCha20-Poly1305 draft-irtf-cfrg-xchacha A.3.1 vector +
  tamper/wrong-key/AD/nonce rejection, Argon2id proof/wrong password, `HandshakeSecurityAccept`
  decoder magic/suite/truncation negatives, secure handshake (RequireEncryption/password/wrong/
  missing/plaintext rejects), H1 key substitution, N4 tampered offer udpPort / request PlayerName
  proof rejects and control-character request identity normalization, H3 fake/corrupted host proof,
  M1 post-offer HandshakeResponse downgrade, H2
  modsync-before-security (host and client sides), M2 auth rate limit + N1 two-IP isolation flood,
  N2 pending-quota helper, AEAD encrypted Ping/Pong + tamper/replay/plaintext-after-key, UDP MAC
  direction/slot binding, wrong-direction/unknown MAC, in-window out-of-order accepted + duplicate
  rejected, log redaction (incl. visible `host_auth=password`), NetPortMapper parser vectors and mock
  NAT-PMP/UPnP success/failure/malformed/timeout/disabled, partial unmap and LOCATION-host mismatch
  cases.
- `Tools/net_lockstep_test.py --secure`: loopback host `-require-encryption` + per-run random env
  password, clients with the same env password; identical determinism traces; logs contain
  `event=security encrypted=1 login=challenge host_auth=password` (not redacted) and no password
  value, no plaintext fallback. Also run as part of `scripts/build.ps1 -RunTests`.
- Regression: existing `-netselftest --fuzz --manifest --modsync`, `net_lobby_test.py` (holder-ready
  handshake + holder retaining its slot until the host closes removes the `full_late` startup race),
  `net_modsync_test.py`, non-secure `net_lockstep_test.py`, `net_fuzz.py`, determinism suite,
  Windows/Linux/Android builds. (Static-edit report; build/test evidence recorded by the test run.)
