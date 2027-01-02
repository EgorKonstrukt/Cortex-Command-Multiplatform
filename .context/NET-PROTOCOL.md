# Cortex Command MP Network Protocol (v1)

> Status: **DRAFT — implemented by Phase 4 (card 4), Phase 5 lockstep slice (card 5), Phase 6 lobby/chat/discovery UX (card 6), Phase 7 internet/tournament hardening + dedicated host (card 7) and Phase 8 mod/script manifest & verified sync (card 8)**. Normative
> wire specification for the versioned transport/handshake foundation, the lockstep match-control
> protocol, the RTS lobby/chat/discovery protocol and the SHA-256 mod manifest / verified TCP mod sync protocol. Keep this document in sync with `Source/System/NetProtocol.*`, `NetSocket.*`, `NetConnection.*`,
> `Source/System/ModManifest.*`, `Source/System/ModSync.*` and `Source/Managers/MultiplayerMan.*`. Legacy `NetworkMessages.h` IDs/structs are never used.
>
> **Crossplay note (Phase 5):** `.context/DETERMINISM-GATE.md` is currently **NOT PASSED** (Linux x64 and
> Android arm64-v8a on-device runs pending). Phase 5 therefore enables **same-platform lockstep only**;
> desktop<->Android crossplay remains explicitly **deferred** and the determinism gate is never weakened.
>
> **Implementer note:** matching logic lives in `Source/Managers/MultiplayerMan.*` behind a transport-free
> public header (Activities/Menus never include `NetConnection`/`NetProtocol`); UDP bundle transport uses
> `NetSocket` directly because the host multiplexes all clients over one shared UDP port, and
> `NetConnection` queues known Phase 5 match-control frames for `MultiplayerMan`.

## 1. Scope and transport lanes

- Protocol version: **2** (`NetProtocol::c_ProtocolVersion`). Version 2 adds the Phase 9 security
  handshake and the always-sent client `HandshakeCapabilities`; same-build peers are required. A v1
  client connecting to a v2 host is rejected with `VersionMismatch`; a v1 host receiving the v2
  client's leading `HandshakeCapabilities` (0x0104, unknown to v1) fails fast as an unknown message
  type (`ProtocolError`) instead of silently downgrading. Either way no incompatible session starts.
- Protocol magic: ASCII `CCNP` = bytes `0x43 0x43 0x4E 0x50`; little-endian `u32` value `0x504E4343`
  (`NetProtocol::c_ProtocolMagic`).
- Default transport port: **47600** (shared numeric port for TCP and UDP; TCP listen + UDP bind are
  independent socket namespaces).
- Address family: **IPv4 only in v1** (dotted-quad direct IP + port; manual port forwarding). IPv6 is
  explicitly out of scope for v1 and is rejected by address parsing.
- No external service, no NAT punch-through, no relay in v1.

Two lanes share the numeric port:

| Lane | Transport | Delivery | Payload |
|---|---|---|---|
| Control | TCP | Reliable, ordered | Lobby/session/chat/mod-manifest/match-control/handshake/heartbeat frames |
| Input | UDP | Unreliable, unordered | Per-tick gameplay input packets (`InputPacket`), token-bound |

All integers are fixed-width little-endian (`u8`, `u16`, `u32`, `u64`). No packed C++ structs, no raw
`memcpy` of structs or untrusted sizes, no floating-point fields anywhere in the protocol. Network
timers/RTT use integer microseconds from a monotonic clock; simulation never reads network time.

## 2. Framing (TCP control lane)

Every TCP control message is one frame:

```
offset  size  field
0       4     payloadLength  u32 LE   // payload bytes AFTER this 6-byte header (excludes header)
4       2     type           u16 LE
6       N     payload        N bytes  // N == payloadLength
```

- `payloadLength` counts only the payload bytes; it excludes the 4-byte length field and 2-byte type
  field. A zero-length payload is syntactically valid at the framing layer and may still fail message
  decoding.
- `c_FrameHeaderBytes = 6`, `c_MaxMessagePayloadBytes = 65536` (64 KiB), `c_MaxFrameBytes = 65542`.
- A frame header whose `payloadLength > 65536` is rejected immediately (fail closed) before any payload
  is buffered; the connection enters a protocol-error state.
- Reassembly: TCP is a byte stream. The receiver buffers at most `65542 + 4096 = 69638` bytes
  (`c_MaxFrameBytes` plus one 4096-byte read chunk). Fragmented reads (header split across reads, payload
  split across reads) are reassembled; multiple coalesced frames in one read are dispatched in order.
  There is no multi-fragment application message protocol above this layer in v1.
- Truncated data (stream closed before the declared frame completes) closes the connection; it never
  allocates based on an unvalidated length.
- Unknown message type IDs are rejected as `ProtocolError` (fail closed).

## 3. Message IDs and ranges

New IDs live in their own `u16` space outside the legacy `NetworkMessages.h` range; legacy IDs/structs
are never reused.

| Range | Purpose | Status |
|---|---|---|
| `0x0000-0x00FF` | Reserved / invalid | `0x0001` = `EncryptedFrame` (Phase 9 outer AEAD frame); all others rejected |
| `0x0100-0x01FF` | Handshake and admission | Implemented (`0x0101-0x0108`; `0x0104-0x0108` Phase 9 security handshake) |
| `0x0200-0x02FF` | Control / heartbeat | Implemented (`0x0201-0x0203`) |
| `0x0300-0x03FF` | Lobby / session | Implemented Phase 6 (`0x0301-0x0303`); `0x0300` remains rejected |
| `0x0400-0x04FF` | Match control | Implemented Phase 5 (`0x0401-0x0407`) and Phase 7 (`0x0410-0x0414`); `0x0400`, `0x0408-0x040F`, others remain rejected |
| `0x0500-0x05FF` | Mod manifest / sync | Implemented Phase 8 (`0x0501-0x050E`); `0x0500`, `0x050F-0x05FF` remain rejected |
| `0x0600-0x06FF` | Diagnostics | Reserved (rejected) |
| `0x0700-0x07FF` | Chat | Implemented Phase 6 (`0x0701-0x0702`); `0x0700` remains rejected |
| `0x0800-0xFFFF` | Unassigned | Rejected |

Implemented control message types (`NetProtocol::MessageType`):

| ID | Name | Payload |
|---|---|---|
| `0x0101` | `HandshakeRequest` | Client admission request (Section 4.1) |
| `0x0102` | `HandshakeResponse` | Host admission accept (Section 4.2) |
| `0x0103` | `HandshakeReject` | Typed fail-fast reject (Section 4.3) |
| `0x0104` | `HandshakeCapabilities` | Client security capabilities + crypto suite (Section 16.2) |
| `0x0105` | `HandshakeSecurityOffer` | Host challenge + ephemeral X25519 public key (Section 16.2) |
| `0x0106` | `HandshakeAuth` | Client auth proof + ephemeral X25519 public key (Section 16.2) |
| `0x0107` | `HandshakeKeyConfirm` | Client key-confirmation tag (Section 16.2) |
| `0x0108` | `HandshakeSecurityAccept` | Host key-confirmation tag + session accept (Section 16.2) |
| `0x0001` | `EncryptedFrame` | Outer AEAD-encrypted control frame (Section 16.3) |
| `0x0201` | `Ping` | `[u32 sequence][u64 sentTimestampUs]` (12 bytes) |
| `0x0202` | `Pong` | `[u32 sequence][u64 echoedTimestampUs]` (12 bytes) |
| `0x0203` | `Disconnect` | `[u8 reason][str16 detail]` |
| `0x0401` | `StartConfig` | Host start configuration (Section 8.1) |
| `0x0402` | `StartReady` | Client ready/config acknowledgement + UDP port (Section 8.2) |
| `0x0403` | `StartAck` | Host start barrier release (Section 8.3) |
| `0x0404` | `ChecksumReport` | Client -> host 60-tick state hash report (Section 8.4) |
| `0x0405` | `DesyncReport` | Peer -> host mismatch report (Section 8.5) |
| `0x0406` | `DesyncPause` | Host -> all durable pause notice (Section 8.5) |
| `0x0407` | `TickWait` | Host -> all visible stall/waiting slot notice (Section 8.6) |
| `0x0410` | `BundleNack` | Client -> host bounded missing-bundle retransmit request (Section 13.1) |
| `0x0411` | `SlotControlOrder` | Host -> all deterministic AI/no-input takeover at explicit tick (Section 13.4) |
| `0x0412` | `MatchControlOrder` | Host -> all reliable tick-barriered Pause/Resume/Surrender/End (Section 13.5) |
| `0x0413` | `MatchControlRequest` | Client -> host request for a host-issued MatchControlOrder (Section 13.5) |
| `0x0414` | `OrderAck` | Client -> host acknowledgement for SlotControlOrder/MatchControlOrder (Section 13.5) |
| `0x0301` | `LobbyRoster` | Host-authoritative lobby roster/selection snapshot (Section 10.1) |
| `0x0302` | `LobbyClientUpdate` | Client -> host lobby slot request (Section 10.2) |
| `0x0303` | `LobbyError` | Host -> client typed lobby error (Section 10.3) |
| `0x0701` | `ChatSend` | Client -> host chat message request (Section 10.4) |
| `0x0702` | `ChatMessage` | Host -> all/team chat message (Section 10.4) |
| `0x0501` | `ModManifestRequest` | Manifest summary request (Section 14.2) |
| `0x0502` | `ModManifestResponse` | Bounded manifest module summary (Section 14.2) |
| `0x0503` | `ModSyncOffer` | Host -> client opt-in sync offer with module/file counts and overwrite flags (Section 14.3) |
| `0x0504` | `ModSyncModuleFiles` | Host -> client bounded file list chunk for an offered module (Section 14.3) |
| `0x0505` | `ModSyncAccept` | Client -> host accepted module bitmask (Section 14.3) |
| `0x0506` | `ModSyncDecline` | Client -> host explicit decline (Section 14.3) |
| `0x0507` | `ModSyncChunkRequest` | Client -> host bounded chunk request (Section 14.4) |
| `0x0508` | `ModSyncChunk` | Host -> client verified chunk bytes (Section 14.4) |
| `0x0509` | `ModSyncFileComplete` | Client -> host verified file completion/progress (Section 14.4) |
| `0x050A` | `ModSyncComplete` | Client -> host post-install manifest digest/result (Section 14.5) |
| `0x050B` | `ModSyncError` | Either direction typed sync abort/error (Section 14.3) |
| `0x050C` | `ModSyncOverwriteConsent` | Client -> host explicit per-module overwrite consent (Section 14.3) |
| `0x050D` | `ModSyncResult` | Host -> client final sync result (restart-required or failed) (Section 14.5) |
| `0x050E` | `ModSyncProgress` | Host -> client bounded progress counters (Section 14.4) |

Phase 8 mod-sync frames (`0x0501-0x050E`) are also accepted on a pending `Handshaking` connection
when a **plaintext** host admitted the connection for opt-in sync negotiation after a `ModMismatch`
handshake (AdmissionPolicy.AllowModSync with no security configured). Phase 9 secure hosts never enter
pending mod sync and reject mod-sync frames in `Handshaking` (fail-closed H2; see Section 16.2).
A `ModMismatch` with sync disabled fails fast with the typed `HandshakeReject(ModMismatch)`; the
reject detail does not include the host manifest digest (no pre-auth admission oracle).
Phase 5 match-control frames (`0x0401-0x0407`) and Phase 6 lobby/chat frames (`0x0301-0x0303`,
`0x0701-0x0702`) are only accepted after the connection is `Established`;
an early control frame is a `ProtocolError`. `NetConnection` validates framing/message IDs and queues
these payloads bounded (`c_MaxInboundQueuedMessages = 64` messages and `c_MaxInboundQueuedBytes = 65536`
total payload bytes; exceeding either bound fails closed with `ProtocolError`) for `MultiplayerMan` to
decode/validate with exact-consumption payload decoders. UDP input bundles remain in the UDP lane (Section 8.7).

## 4. Encodings, strings, limits

- `str16`: `u16` byte length LE followed by exactly that many UTF-8 bytes (no NUL terminator).
- UTF-8 must be valid Unicode scalar values (no overlong forms, no UTF-16 surrogates, max U+10FFFF,
  no truncated sequences). Invalid UTF-8 is rejected.
- Control characters (U+0000-U+001F, U+007F-U+009F) are stripped by the sanitization helpers and by
  string encode/decode. String fields never contain NUL or other control characters on the wire.
- Sender implementations reject strings longer than the field cap; decoders reject a length prefix that
  exceeds the field cap or the remaining payload.

| Limit | Value |
|---|---|
| Player name (`playerName`) | **24 UTF-8 bytes** |
| Chat message (future, Phase 6 field) | **240 UTF-8 bytes** |
| Game version string | 32 bytes |
| Activity identity string | 96 bytes |
| Scenario identity string | 96 bytes |
| Reject / disconnect detail | 128 bytes |
| Mod manifest digest | 32 raw bytes (SHA-256 of the active manifest; Section 14.1) |
| Mod manifest module/file cap | 256 modules / 65536 files per module / 64-byte module name / 512-byte manifest relative path (32 components; sync offers require <=240 bytes/16 components) |
| Mod sync offer caps | 16 modules; 4096 files/module; 4096 files and 256 MiB total per session; 64 MiB per file; 16 KiB per chunk; 16 file entries per list message; 16 preview entries/module; encoded ModSyncModuleFiles payload <= 2048 bytes; file-list pacing 100 ms/peer |
| Mod sync pending window | Handshake window extended to 300000 ms while pending; 30000 ms idle timeout; 300000 ms consent/decision window (`c_ModSyncConsentTimeoutMs`) replaces the idle timeout while the client preview is complete in `OfferPending` or the host awaits the client decision after previews are sent; chunk retry 500 ms; result wait 15000 ms |
| Mod sync rate limits | ChunkRequest bucket burst 64 / 128 per second per peer; mod-sync control bucket burst 64 / 64 per second per peer |
| ManifestResponse summary cap | 32 modules per message (extra modules set truncated flag bit0); per-module summary cap 65536 files / 4 GiB bytes (separate from and larger than sync-offer caps; stock `Data/Base.rte` 4418 files / 183,550,055 bytes is valid) |
| Max control payload / frame | 65536 / 65542 bytes |
| Max TCP reassembly buffer | 69638 bytes |
| Rate limit (per connection, inbound frames) | burst 128 tokens, refill 240 frames/second |
| Chat rate limit (per sender, host relay) | burst 5 messages, refill 5 messages/second |
| Lobby update rate limit (per sender, host) | burst 10 updates, refill 10 updates/second |
| Lobby roster slots | 2..16 (host slot 0; joined clients lowest free slot 1..totalSlots-1; remaining AI) |
| Discovery response payload max | 512 bytes (total UDP datagram <= 524 bytes) |
| Max pending outbound send queue | 262144 bytes (256 KiB) |
| Max queued inbound match-control messages / bytes | 64 messages / 65536 payload bytes |
| Host NACK/resend bundle cache | 120 ticks / 100 KiB (oldest evicted first) |
| BundleNack tick span / per-peer rate | < 32 ticks span; burst 8, refill 8/s |
| Per-peer UDP input datagram rate | burst 512, refill 1024/s |
| Per-peer MatchControlRequest rate | burst 4, refill 2/s |
| Missing-human grace timeout | 10000 ms before deterministic AI takeover order |
| Order barrier ack timeout | 5000 ms (logs timeout and drops non-acking peers; never proceeds without acks) |
| Order idempotency sequence | non-zero u32 hosted monotonic sequence per order kind |
| Input log max chunk / stored chunk / file | 4096 / 8192 / 64 MiB bytes (RLE optional per chunk) |
| UDP input payload max | 1200 bytes (total UDP packet <= 1212 bytes) |
| Max players | 16 logical slots |

### 4.1 HandshakeRequest payload

```
offset  size  field
0       4     magic              u32   (must equal 0x504E4343)
4       2     protocolVersion    u16
6       ...   gameVersion        str16 (<= 32)      // Source/System/GameVersion.h c_VersionString
...     ...   activityName       str16 (<= 96)
...     ...   scenarioName       str16 (<= 96)
...     ...   playerName         str16 (<= 24)
...     32    modManifestDigest  bytes[32]          // SHA-256 active-module manifest digest (Section 14.1)
...     8     clientNonce        u64
```

Decoding validates bounds, UTF-8, and exact payload consumption (no trailing bytes). Magic and protocol
version are checked by admission validation (Section 5) so mismatches produce typed rejects.

### 4.2 HandshakeResponse payload

```
offset  size  field
0       4     magic              u32   (0x504E4343)
4       2     protocolVersion    u16   (2)
6       1     assignedSlot       u8    (0..15)
7       1     flags              u8    (0 reserved)
8       4     sessionToken       u32   (non-zero)
12      2     udpPort            u16   (non-zero; default 47600)
14      2     reserved           u16   (0; ignored on decode)
16      8     hostNonce          u64
```

Total 24 bytes. Encode rejects non-protocol magic/version and out-of-range slot/zero token/zero port so
the encoder and decoder enforce the same limits. Decode rejects magic/version mismatch,
`assignedSlot >= 16`, zero `sessionToken`, zero `udpPort`, truncation, or trailing bytes.

### 4.3 HandshakeReject payload

```
offset  size  field
0       4     magic              u32   (0x504E4343)
4       2     protocolVersion    u16
6       1     reason             u8    (HandshakeRejectReason enum)
7       ...   detail             str16 (<= 128, UTF-8, control-stripped)
```

Typed reject reasons (`NetProtocol::HandshakeRejectReason`, 0..11):

| Value | Name | Meaning |
|---|---|---|
| 0 | `VersionMismatch` | Magic or protocol version unsupported |
| 1 | `GameVersionMismatch` | Game version string differs |
| 2 | `ActivityMismatch` | Activity identity differs |
| 3 | `ScenarioMismatch` | Scenario identity differs |
| 4 | `ModMismatch` | Mod-manifest digest differs |
| 5 | `Full` | Lobby/session has no free slots |
| 6 | `PasswordRequired` | Session requires authentication |
| 7 | `AuthFailed` | Authentication failed |
| 8 | `ProtocolError` | Malformed/duplicate/oversize/unknown/rate-limited protocol data |
| 9 | `Timeout` | Handshake/admission timeout |
| 10 | `ShuttingDown` | Host is shutting down; Phase 10: also the rejoin-disabled reason for late/mid-match joins and lobby post-start join attempts, with the fixed visible detail text (Section 17) |
| 11 | `EncryptionRequired` | Host requires AEAD control + UDP MAC; plaintext/incapable client rejected |

Unknown reason values are rejected on decode.

## 5. Admission validation

`NetProtocol::ValidateHandshakeRequest(request, policy, outReason)` returns `true` (accept) or `false`
with a typed reason, in this deterministic order:

1. `policy.ForcedReject` if set (administrative/auth/shutdown/timeout rejects such as `AuthFailed`,
   `ShuttingDown`, `Timeout`, `ProtocolError`).
2. Magic != `0x504E4343` or `protocolVersion != policy.ProtocolVersion` -> `VersionMismatch`.
3. `gameVersion != policy.GameVersion` -> `GameVersionMismatch`.
4. `activityName != policy.ActivityName` -> `ActivityMismatch`.
5. `scenarioName != policy.ScenarioName` -> `ScenarioMismatch`.
6. `modManifestDigest != policy.ModManifestDigest` -> `ModMismatch`.
7. `policy.CurrentPlayerCount >= policy.MaxPlayers` -> `Full`.
8. `policy.PasswordRequired` -> `PasswordRequired`.

The 32-byte mod-manifest digest field carries the Phase 8 SHA-256 active-module content manifest
digest (`Source/System/ModManifest.*`, Section 14.1), computed after data modules load. It replaced the
Phase 4 zero placeholder without changing the field width/position; codecs still round-trip arbitrary
32-byte digests. With `AllowModSync=false` a mismatch is a typed fail-fast `ModMismatch` reject; with
`AllowModSync=true` the connection stays in `Handshaking` and may complete opt-in sync (Section 14.3).
Identity strings are compared byte-for-byte after UTF-8 validation/control stripping.

## 6. Connection and session state machines

### 6.1 Transport connection (`NetConnection::State`)

```
Created -> Handshaking -> Established -> Closing -> Closed
                |              |
                +---> Rejected / TimedOut / RateLimited / ProtocolError
```

- `Handshaking`: TCP connected (or accepted) and admission in progress; bounded by handshake timeout.
- Host receives `HandshakeRequest`, validates admission, then sends `HandshakeResponse` (state
  `Established`) or `HandshakeReject` and closes (state `Rejected`).
- Client sends `HandshakeRequest`; on `HandshakeResponse` it records slot/token/udpPort/hostNonce and
  becomes `Established`; on `HandshakeReject` it stores reason/detail (state `Rejected`).
- A client already in `Established` that receives `HandshakeReject` (for example `ProtocolError` from a
  duplicate handshake) transitions to `Rejected`, records the reason/detail, closes TCP, and clears
  pending send/receive buffers.
- Duplicate handshake: once `Established`, any further `HandshakeRequest` is a protocol violation -
  host sends `HandshakeReject(ProtocolError)` best-effort, closes, and enters `ProtocolError`.
- Malformed/truncated/oversize/unknown-ID/rate-limited traffic fails closed with a `ProtocolError`
  reject (or `RateLimited` state for rate-limit floods) and closes the connection.
- Clean disconnect: `Disconnect` frame and/or `Close()`; send queue is flushed best-effort on
  `RequestDisconnect` (detail is normalized/truncated like reject details so the frame is still sent),
  bounded by the closing timeout. Every terminal or non-established transition (`Closing`, `Closed`,
  `Rejected`, `TimedOut`, `RateLimited`, `ProtocolError`, handshake/close timeouts, send/receive
  socket errors) clears the bound UDP endpoint (peer address, session token, bound flag) and the
  outstanding-Ping tracking, and clears the TCP send/receive byte buffers so pending send bytes return
  to 0. The parsed inbound application-message queue is cleared by local close/reset/timeout/
  reject/failure paths (`Close`, `ResetSessionState`, `ResetBuffers`), but is preserved by a remote
  `Disconnect` frame and by the remote TCP `Closed` (EOF) / `Error` branches of `PollSocket` (only the
  stream byte buffers are dropped), so a control message parsed in the same read (e.g. a
  `MatchControlOrder` End) can still be drained before the close is classified; reuse clears the queue
  via `ResetSessionState`. UDP receive/send calls additionally require the `Established` state, so a
  connection that is closing or terminal never accepts or emits UDP input. Reusing a `NetConnection`
  object (`Connect`/`AttachAcceptedSocket`) resets session identity, RTT/jitter, ping tracking, UDP
  endpoint, the inbound token-bucket rate limiter (restored to a full burst while preserving the
  configured burst/refill rate), and buffers (including the inbound application-message queue).

### 6.2 Lobby/session state (`NetProtocol::SessionState`)

```
Idle -> WaitingForConfig -> ConfigAck -> Ready -> Started
```

- `Idle`: no session/config; initial state.
- `WaitingForConfig`: host has opened the session and awaits/configures lobby state.
- `ConfigAck`: host match config (activity/scenario/mods/input delay) acknowledged by peers.
- `Ready`: all slots ready; host may start.
- `Started`: match running; no hot-join in v1.
- Host accept guard: once the start barrier has begun (`HostConfigSent`) or the match is running
  (`MatchStarted`), new TCP connections are never admitted to a freed slot. Non-lobby (`-net-host`) hosts
  close newly accepted sockets immediately; lobby hosts accept only to emit a typed
  `HandshakeReject(ShuttingDown)` (no slot assigned, never added to the roster or start participants).
  Normal pre-start lobby joins and Phase 5 lockstep connects happen before this guard.
Only forward transitions in this chain are valid; invalid transitions are rejected by
`AdvanceSessionState`.

## 7. Heartbeat, RTT and timeouts

- `Ping` carries a `u32` sequence and the sender's monotonic `u64` microsecond timestamp.
- Receiver replies with `Pong` echoing sequence and timestamp. The sender tracks at most one
  outstanding `Ping` (sequence + local send timestamp). A `Pong` is accepted only when a `Ping` is
  outstanding, its sequence matches, and `echoedTimestampUs` equals the locally recorded send
  timestamp; otherwise it is ignored without updating RTT/jitter (prevents unsolicited or tampered
  Pongs from poisoning RTT). On accept the outstanding flag clears; closing or terminal transitions
  also clear outstanding Ping tracking. The RTT sample is computed from
  the local send timestamp as `nowUs - lastPingSentUs` (clamped at 0 and capped at `UINT32_MAX`), not
  from the peer-supplied value, and the integer EWMAs update (no floats):
  `rtt = (7*rtt + sample) / 8`, `jitter = (7*jitter + |previousRtt - sample|) / 8`
  (first sample initializes `rtt`, `jitter = 0`).
- Heartbeat interval default 1000 ms; heartbeat timeout default 10000 ms without inbound traffic.
- Connect timeout default 5000 ms; handshake timeout default 5000 ms; closing flush timeout 1000 ms.
- All timeouts are bounded and configurable for tests; expiry transitions to `TimedOut` (or `Closed`
  for closing flush) and closes the socket.

## 8. UDP input lane

```
offset  size  field
0       4     magic          u32 (0x504E4343)
4       2     protocolVersion u16 (2)
6       2     type           u16 (0x0001 = InputPacket)
8       4     sessionToken   u32 (from HandshakeResponse)
12      ...   payload        bytes (<= 1200; total packet <= 1212)
```

- UDP input packets are accepted only after the TCP handshake established a `sessionToken` and the
  connection is `Established` with the UDP endpoint bound (`peerAddress` + `sessionToken`). Both
  `PollUdp` and `SendUdpMessage` require `Established`; while `Closing` or in any terminal state the
  binding is cleared, `PollUdp` returns `None`, and `SendUdpMessage` returns `false`.
- Validation order (fail closed, no unbounded allocation; the receive buffer is 2048 bytes, larger
  than the 1212-byte wire cap, so oversized datagrams are received/truncated and rejected instead of
  failing with a platform-specific error): packet bounds/magic/version (`RejectedMalformed`), unknown
  UDP type (`RejectedUnknownType`), token mismatch (`RejectedToken`), source IPv4/port mismatch
  (`RejectedSource`). Valid packets are delivered with their `InputPacket` payload. Datagrams larger
  than the receive buffer are truncated to the buffer capacity (`NetSocket::ReceiveFrom` reports
  `Ok` with `outBytesReceived == capacity` on POSIX and maps Windows `WSAEMSGSIZE` to the same
  result) and therefore fail the packet-bounds check as `RejectedMalformed`.
- Endpoint model (no NAT traversal): the host binds one shared UDP input socket on its configured port
  (default/`-net-port` **47600**, advertised to clients in `HandshakeResponse.udpPort`) and multiplexes peers
  by `sessionToken` plus the peer IPv4 address from the TCP connection. Each client binds an **ephemeral**
  local UDP port and announces it in `StartReady` (`u16 udpPort`); the host binds that peer's UDP endpoint to
  the client's TCP source IPv4 address at the announced port, and the client addresses the host's advertised
  UDP port. Thus the fixed 47600 port is the default **host** port, not a required client source port, and
  loopback CI can run multiple clients in parallel without UDP port collisions. Source address/port, token,
  and the peer's `Established` state are validated on every datagram; mismatches and datagrams from
  stale/closed peers are rejected. Clients behind NAT are not guaranteed to work in v1; only manual port
  forwarding that exposes/aligns the host port may work, and no NAT punch-through, relay, or address
  rebinding is implemented. Phase 7/9 may add an opt-in TOFU binding learned from the first token-valid
  packet with a documented spoofing caveat (the session token is not a secret and does not authenticate the
  source).
- Tokens are per-session non-zero 32-bit values generated by the host; they are not secrets/crypto.
- UDP is unreliable/unordered; a missing input bundle stalls lockstep per DR-NET-9 (Section 8.7-8.10).

## 8.1 Phase 5 lockstep match-control payloads

All Phase 5 payloads use the Section 2 frame header on TCP and the Section 8 UDP packet header for bundles.
All fields are fixed-width little-endian; decoders reject truncation, trailing bytes, and out-of-range values.
No floats are used anywhere in the lockstep path.

### 8.1 `StartConfig` (`0x0401`, host -> clients)

```
offset  size  field
0       4     magic              u32 (0x504E4343)
4       2     protocolVersion    u16 (2)
6       1     delayTicks         u8  (2..12; fixed D policy Section 8.8)
7       1     totalSlots         u8  (2..16)
8       4     seed               u32 (must equal SimConfig.SeedOffset)
12      22    simConfig          bytes[22] (SimConfig::Encode fixed layout)
34      32    modManifestDigest  bytes[32] (host active-module manifest SHA-256; Section 14.1)
66      4     matchStartTick     u32 (0 in Phase 5)
70      ...   activityType       str16 (<=96)
...     ...   activityName       str16 (<=96)
...     ...   scenarioName       str16 (<=96)
...     1     rosterCount        u8  (== totalSlots, 2..16)
...     ...   roster entries     repeated rosterCount times:
                u8 slot (0..totalSlots-1, unique, all slots present)
                u8 flags (bit0 active, bit1 human, bit2 remote; flags > 0x07 rejected)
                u8 team (0..15)
                u8 colorIndex (0..15)  // presentation metadata only; never simulation/hash
                str16 playerName (<=24 UTF-8 bytes, normalized/sanitized)
```

Validation: magic/version exact; `delayTicks` 2..12; `totalSlots` 2..16; `SimConfig` exact 22-byte decode and
valid ranges with 60 Hz tick rate; roster count equals totalSlots, every slot `0..totalSlots-1` appears once,
`remote` implies `human`, `human` implies `active`, names normalized to <=24 UTF-8 bytes; `seed` equals
`SimConfig.SeedOffset`; `matchStartTick` must be 0 in Phase 5; human roster mask is non-zero (an all-AI
roster is rejected). Host includes all slots (human slots plus AI slots).

### 8.2 `StartReady` (`0x0402`, client -> host)

```
offset  size  field
0       1     slot       u8  (must equal the connection's assigned handshake slot)
1       2     udpPort    u16 (non-zero client local UDP input port)
```

Total 3 bytes. Host requires `StartReady` only after sending `StartConfig`, validates slot ownership, and
binds the peer UDP endpoint to the TCP peer IPv4 address at this UDP port.

### 8.3 `StartAck` (`0x0403`, host -> clients)

```
offset  size  field
0       4     startTick       u32 (0 in Phase 5)
4       1     delayTicks      u8  (2..12; must equal StartConfig.delayTicks)
5       2     activeHumanMask u16 (non-zero; must equal the human roster mask)
```

Total 7 bytes. Host sends `StartAck` only after every expected client sent `StartReady`, then prefills ticks
`0..D-1` and begins broadcasting ordered bundles. Clients validate `StartAck` against `StartConfig` before
starting the match.

### 8.4 `ChecksumReport` (`0x0404`, client -> host)

```
offset  size  field
0       4     tick      u32 (completed tick count, >0 and multiple of 60)
4       1     slot      u8  (0..15; must equal the sender's assigned slot)
5       1     reserved  u8  (0; non-zero rejected in Phase 5)
6       8     hash      u64 (DeterminismChecker::ComputeSimStateHash(true) value)
```

Total 14 bytes. Clients compute and send a report after completing every 60th simulation tick (tick boundaries
60, 120, 180, ...). The host computes the same `ComputeSimStateHash(true)` at the same boundary, compares via
`CompareChecksumReports(checksumTick, peerSlot, hostHash, peerHash, out)` and buffers early reports until its
own hash for that boundary exists. The host accepts reports only for human slots within a bounded tick window
`[max(60, CompletedSimTicks - 120), CompletedSimTicks + 60]` (one boundary ahead allowed while the host
completes it; two boundaries behind), ignores reports for ticks already pruned, and prunes both host and peer
checksum maps to the **last two checksum boundaries**; `PeerChecksums` is capped (at most 4 tick entries /
`c_MaxPlayers` slots per tick). `reserved` non-zero is rejected by encode and decode.

### 8.5 `DesyncReport` (`0x0405`, peer -> host) and `DesyncPause` (`0x0406`, host -> all)

Both use the same `DesyncNotice` payload:

```
offset  size  field
0       4     tick           u32 (checksum tick boundary)
4       1     reporterSlot   u8  (0..15; sender's slot)
5       1     offendingSlot  u8  (0..15; slot whose hash diverged)
6       8     hostHash       u64 (host/reference hash)
14      8     peerHash       u64 (mismatching peer hash)
22      ...   detail         str16 (<=128 UTF-8 bytes, control-stripped)
```

- `DesyncNotice.tick` must be a non-zero multiple of 60; reporter/offending slots are `< 16`; detail is capped
  at 128 UTF-8 bytes (control-stripped). Invalid payloads are rejected by encode/decode.
- On the first mismatch, `EvaluateDesyncPause(checksumTick, hostHash, hostSlot, peerSlot, peerHash,
  alreadyDesynced, outNotice)` returns `Pause` and fills the notice; if already paused it returns
  `AlreadyPaused` (no second report); equal hashes return `None`.
- Host: pauses the match immediately, stops generating/advancing ticks, and broadcasts `DesyncPause` to all
  clients. Clients: receiving `DesyncPause` pauses the match and stores tick/slot/hashes for the overlay.
- Phase 5 `DesyncReport` is accepted by the host only when `MatchRunning`, the decoded tick is a multiple of
  60 and present in `HostChecksums`, `notice.HostHash == HostChecksums[tick]`, `notice.ReporterSlot ==
  peer.Slot`, `notice.OffendingSlot < TotalSlots` names an active roster slot, and
  `notice.HostHash != notice.PeerHash`. Per Section 10.2, decode failures or a wrong reporter slot are per-peer
  protocol violations that drop the offending peer (`LobbyError`/`Disconnect`), while semantic/out-of-window/
  inconsistent reports are ignored without pausing (they never force a pause); only a validated mismatch
  triggers `TriggerDesync`/`DesyncPause`. Clients do not run a local checksum
  comparison in Phase 5 (they send `ChecksumReport` and obey `DesyncPause`); client-side local compare is
  deferred to Phase 7. A `DesyncReport` is reserved for that Phase 7 path unless valid as above.
- The match never silently continues after a mismatch.
- Visible overlay text includes `"DESYNC at tick <tick> slot <slot> host=<hostHash> peer=<peerHash> - match paused"`.

### 8.6 `TickWait` (`0x0407`, host -> all)

```
offset  size  field
0       4     tick            u32 (host's next simulation tick)
4       2     waitingSlotMask u16 (bits 0..15 for human slots missing at that tick; 0 clears)
```

Total 6 bytes. Sent when the host's missing-slot mask/tick changes and periodically (500 ms) while stalled.
Clients mirror it so every peer shows `"Waiting for slot X (tick T)"` at the same tick. Host waits with a
status deadline (`c_MaxStallWaitMs = 5000`) but **never advances**; deterministic grace-timeout AI takeover and
adaptive D are Phase 7.

### 8.7 UDP input bundle (`InputPacket` payload, Section 8 UDP header)

```
offset  size  field
0       4     tick       u32 (simulation tick the frames apply to)
4       2     slotMask   u16 (bits 0..15 set for slots present; 0 rejected)
6       1     frameCount u8  (1..16; must equal popcount(slotMask))
7       1     reserved   u8  (0; non-zero rejected)
8       48*N  frames     PlayerInputFrame serialized frames in ascending slot order
```

- Total payload = `8 + 48 * frameCount` bytes; max 16 frames = **776 bytes** <= 1200-byte UDP payload cap
  (per-player frame is exactly **48 bytes/tick**). No trailing bytes are allowed.
- Each frame uses the Phase 2 explicit `PlayerInputFrame` 48-byte layout: held/pressed/released element
  bitmasks (34 bits each in 5 bytes), analogMove X/Y (i16), analogAim X/Y (i16), analogCursor X/Y (i16),
  mouseDelta X/Y (i16), absoluteMouse X/Y (i32), mouseWheel (i16), mouseButtonsHeld/Pressed/Released (u8 each),
  modifiers (u8), deviceClass (u8), digitalAimSpeed (u16). It matches logical buttons/fire/aim/weapon via the
  element bitmasks; frame validation rejects invalid masks, mouse button/modifier bits, absolute mouse range,
  and invalid device class (existing `PlayerInputFrame::Deserialize`).
- Validation helpers (`NetProtocol::ValidateInputBundleFromPeer`, `ValidateOrderedBundleFromHost`,
  `ValidateInputBundleStructure`, `IsTickInWindow`):
  - structural: payload bounds/truncation/trailing bytes, non-empty mask, `frameCount == popcount(slotMask)`,
    `frameCount <= 16`, valid frame deserialization.
  - per-peer host receive: `slotMask` must be exactly the sender connection's assigned slot bit; slot must be
    in the roster human mask; tick must be within `[NextHostBundleTick, NextSimTick + D + 32]`; duplicates for
    an already-collected tick/slot are rejected (`BundlesRejected`); source IPv4/port must match the peer's
    announced UDP endpoint and session token.
  - host -> client ordered bundle: `slotMask` must equal the human roster mask (all human slots, no AI/extra
    slots), tick must equal the expected tick (the client stores only ticks in `[NextSimTick,
    NextSimTick + D + 32]`); late/duplicate/out-of-window bundles are rejected.
  - simulated client input is only ever consumed from the ordered bundle; local input is captured once per
    tick and transmitted as a single-slot bundle (`slotMask = 1 << localSlot`).

## 8.8 Fixed input delay D policy (integers only)

`NetProtocol::EvaluateInputDelay(rttMicroseconds, jitterMicroseconds, hasRttSample)`:

| Condition (integer microseconds) | Result |
|---|---|
| no RTT sample (loopback/LAN before first Pong) | `Ok`, D = **2** |
| RTT <= 30000 and jitter <= 10000 | `Ok`, D = **2** (LAN) |
| otherwise | D = `4 + floor((rtt + jitter) / 25000)` |
| D <= 12 | `Ok`, D = **4..12** (internet) |
| D > 12 (i.e. `rtt + jitter >= 225000`) | `AboveCap`, D = 0, visible typed reason `AboveCap` |

- `c_LanInputDelayTicks = 2`, `c_InternetMinInputDelayTicks = 4`, `c_InternetMaxInputDelayTicks = 12`,
  `c_MaxInputDelayTicks = 12`, `c_LanMaxRttMicroseconds = 30000`,
  `c_LanMaxJitterMicroseconds = 10000`, `c_DelayRttJitterQuantumMicroseconds = 25000`.
- Boundary examples: `(30000, 10000)` -> LAN 2; `(30001, 0)` -> `floor(30001/25000)=1` -> D = 5;
  `(0, 20001)` -> `floor(20001/25000)=0` -> D = 4; `(224999, 0)` -> `floor(224999/25000)=8` -> D = 12;
  `(225000, 0)` -> `floor(225000/25000)=9` -> D = 13 -> `AboveCap`.
- Host computes D from the maximum RTT/jitter sample across established non-rejected start participants
  (or no-sample LAN 2), records it in `StartConfig.delayTicks`, and aborts with visible reason
  `"input delay above cap (AboveCap)"` if rejected. All peers use the host-provided D identically.
- RTT/jitter sampling before D: `NetConnection` sends an immediate first `Ping` as soon as it reaches
  `Established` when heartbeats are enabled (tests with heartbeat interval 0 keep explicit Ping control).
  Before `BuildHostRosterAndConfig`/`StartConfig`, the host waits a bounded window (`c_HostRttSampleWaitMs =
  1000 ms`) for at least one sample from every start participant; on timeout it logs `rtt_sample_timeout`
  and falls back to LAN D=2. Pending/rejected/non-participant connections never contribute samples.

## 8.9 Input delay semantics, stall, checksum, host loss

- Local input for simulation tick `T+D` is captured once during tick `T` (local capture uses the Phase 2
  injected/scripted provider or the dedicated local hardware capture seam; simulation input getters always
  read `PlayerInputFrame`s and never hardware). Local hardware capture always uses the stable `PlayerOne`
  control scheme independent of the assigned logical network slot (Phase 6 may add local scheme UI); in
  lockstep hardware-capture mode SDL gamepads stay open when entering injected mode so capture can read them.
- At match start the host prefills ticks `0..D-1` for every human slot with neutral zero frames and sends
  bundles `0..D-1`; clients send their real frames starting at tick `D` (captured at tick 0) and the host
  collects frames D ticks ahead.
- Host builds an ordered bundle only when every human slot frame for tick `T` is present, broadcasts it via
  UDP, and makes it ready locally. No speculative tick is ever executed: `Main` polls network every outer
  iteration and skips the entire simulation body (TimerMan.UpdateSim/Scene/Lua/MovableMan/Activity/UInput)
  unless `MultiplayerMan::IsTickReady()` is true.
- Missing input bundle: host waits with deadline/status (no advance), broadcasts `TickWait`; all peers stall
  at the same tick and display `"Waiting for slot X"` (host) / mirrored mask (clients). Client UDP frames are
  retransmitted at 100 ms until a host bundle at or beyond that tick is observed. Host also keeps a bounded
  cache of the last ~8 built bundles (separate from consumed `HostReadyBundles`, never re-adding consumed
  ticks) and rebroadcasts them every ~100 ms while the match runs to established peers with valid UDP
  endpoints. Clients ignore duplicate/late bundles quietly (no fatal/rejection error). This is Phase 5
  best-effort UDP recovery; full NACK/adaptive D/AI takeover is Phase 7.
- UDP bundle source/token/slot/tick validation failures are counted/rejected and never applied; datagrams must
  match an `Established` peer's token and IPv4 source; TCP control payload decode failures fail closed (fatal
  session error).
- Checksums: every 60 completed ticks (`tick` field 60, 120, ...), computed with
  `DeterminismChecker::ComputeSimStateHash(true)`; clients send `ChecksumReport` over reliable TCP; host
  compares with its own hash for that boundary; first mismatch pauses all peers via `DesyncPause` and reports
  tick/slot/hashes; never silently continues. In a direct-IP lockstep session (`IsNetRequested()`), the
  shared routine canonicalizes only presentation-only roster fields: the roster `remote` flag and local
  `ScreenOfPlayer` are hashed as 0 (active/human/team remain covered). Existing per-team unseen/fog
  layers are created deterministically from scene config (`m_UnseenPixelSize` non-zero) and/or Lua
  `SceneMan:MakeAllUnseen`; all existing unseen layers are now hashed by `HashSceneLayers` for both
  offline and network checkpoints (only present layers contribute). Because there is no offline-specific
  branch, offline trace hashes change for scenes with unseen layers relative to pre-B3 recordings and
  older traces must be re-recorded. Both sides use the same routine so network checksum and determinism
  trace hashes match across peers.
- Seed contract (Phase 5): all peers MUST launch with the same `-seed`. The host validates its seed in
  `StartConfig`; each peer's Lua initializes from its local launch seed before host config arrives, and a
  client rejects a seed mismatch with a visible error naming host and local seeds. Reinitializing Lua from
  host config is deferred to Phase 6/7.
- Host loss/fatal: clients detect TCP connection close/timeout/protocol error after being `Established` ->
  match ends with visible `"Host lost - match ended"`; no migration. `SetFatal` marks the match ended
  (`MatchRunning=false`, tick/wait cleared), leaves lockstep input mode, stops accepting new peers, and sends
  a best-effort final Disconnect/detail to established peers (host desync relies on the already-flushed
  `DesyncPause`); transports close on poll/destroy. Headless and windowed network faults end the activity,
  surface the error (stderr + console in windowed), and exit cleanly with a non-zero exit code; no gated
  Escape requirement. A client disconnect mid-match leaves its slot missing and stalls all peers at the same
  tick (visible waiting for that slot; no AI takeover in Phase 5). Host `Destroy` uses a bounded (~3 s)
  graceful wait polling peers until their TCP connections close, then closes remaining sockets. `Destroy`
  also sends a best-effort Disconnect (`"host shutting down"` / `"client shutting down"`) only when
  `!MatchRunning` (pre-match/fatal/desync); on normal completion (peers exit at the same tick/update count
  while `MatchRunning` is still true) no Disconnect is sent so a client cannot misclassify it as host loss
  before its final tick, and TCP close happens after the host's grace wait.
- Phase 5 modal restriction (buy menu / inventory): in lockstep sessions (`IsNetRequested()`) the buy menu
  and full-inventory modal are disabled deterministically on every peer. `GameActivity::Start` forces
  `m_BuyMenuEnabled = false`; `PieSliceType::BuyMenu` and `PieSliceType::FullInventory` slices are removed
  from every controlled actor's pie menu and those pie commands are ignored; local `BuyMenuGUI` /
  `InventoryMenuGUI` pointer state never feeds shared controller/view-state decisions (`CreateDelivery`
  never reads the local buy GUI order path, and `PurchaseMade`-driven landing-zone selection is unavailable).
  Buy-menu purchases/deliveries and the inventory modal are deferred to a later phase with replicated
  state; override purchase lists remain the deterministic delivery path when populated, and the HUD and
  other gameplay features are unchanged. Note: `PieMenu` still uses real-time timers for hover/submenu/enable
  transitions (pre-existing DR-DET-1 risk), so the Phase 6 network-compatible scenario picker must exclude
  presets/scripts relying on local buy/inventory GUI or real-time pie-menu timers until audited (e.g.
  `BuyMenuSlowMo.lua`, which reads local `IsBuyGUIVisible(-1)` and changes `TimeScale`).
- Windowed pre-match cancel: while a net session is waiting before the match starts (`IsNetRequested() &&
  !IsMatchRunning()`), Escape/Back requests cancellation and exits cleanly (headless unaffected). Phase 6
  replaces this with the lobby.
- `-net-activity <type> <preset> <scenario>` is validated after data modules load and before host/client
  start: the preset must exist, be an `Activity`, report `GetNetworkCompatible() == true`, and its
  `SceneName` must equal `<scenario>`; otherwise startup is refused with a visible error and non-zero exit.
- Session/lobby state reuse (`NetProtocol::SessionState`): host `Idle -> WaitingForConfig` (listening) ->
  `ConfigAck` (StartConfig sent) -> `Ready` (all StartReady) -> `Started` (StartAck sent); client
  `Idle -> WaitingForConfig` (handshake Established) -> `ConfigAck` (StartConfig received) ->
  `Ready` (StartReady sent) -> `Started` (StartAck received).
- Local CLI (`-net-host [port]`, `-net-join <ip[:port]>`, `-net-port`, `-net-slots <2..16>`,
  `-net-humans <2..16>`, `-net-name <24 UTF-8 bytes>`, `-net-activity <type> <preset> <scenario>`) is direct
  IP only; headless host/join auto-starts the configured `NetGameActivity` preset when the start barrier
  completes. Headless lockstep runs as fast as bundles allow (fixed 60 Hz logical tick semantics; no
  wall-clock pacing dependence in simulation). Loopback tests use `-net-port` overrides and temp settings via
  `CCCP_SETTINGSPATH`.

## 8.10 Crossplay status

Crossplay remains blocked: Phase 5 runs only same-platform peers because `.context/DETERMINISM-GATE.md` has
not reached PASS (Linux x64 and Android arm64-v8a on-device runs pending). Do not enable desktop<->Android
lockstep or weaken the gate until a full recorded PASS exists.

## 9. LAN discovery (implemented Phase 6)

- Android holds `WifiManager.MulticastLock` via `AcquireMulticastLock()`/`ReleaseMulticastLock()` in
  `Source/System/AndroidStorage.*` (manifest permissions `CHANGE_WIFI_MULTICAST_STATE` and
  `ACCESS_WIFI_STATE`). `MultiplayerMan` is the single owner of the lock lifetime through one
  refcounted reason-flag helper (host-discovery lock and browser-discovery lock): it acquires only when
  at least one reason is active and not held (checking the acquire result before marking held), and
  releases only when neither reason is active and held. The lock is released on leave/destroy/match
  start/fatal; browser discovery stops before hosting (browser stop never releases a held host lock).
  The `AndroidStorage` helpers themselves are idempotent; desktop no-op helpers are provided.
- Transport: IPv4 UDP only. Browser binds an ephemeral UDP socket with `SO_BROADCAST`, sends a discovery
  query to the configured host port (default **47600**) via broadcast `255.255.255.255:<port>` and
  loopback `127.0.0.1:<port>` (loopback fallback for emulators/APs and local tests), repeating about
  once per second while active. Host answers unicast from its shared UDP socket bound to the configured
  port (same socket as the input lane) only when the source address is private (RFC1918: 10/8, 172.16/12,
  192.168/16) or loopback (127/8); public-source queries are ignored. The host handles discovery queries
  while in the lobby and while a match is running without affecting `InputPacket` validation (discovery
  datagrams are consumed before input processing and never counted as input).
- Both query and response use the Section 8 UDP packet header (`magic`, `protocolVersion`, `type`,
  `sessionToken`). Discovery types (`NetProtocol::UdpMessageType`): `0x0002` `DiscoveryQuery`,
  `0x0003` `DiscoveryResponse`. `sessionToken` carries the browser's non-zero query nonce and is echoed
  in the response. The browser keeps a bounded ring of the last 8 issued query nonces (each with a 10 s
  monotonic TTL, so up to 8 issued nonces are valid within the TTL; because queries repeat about once per
  second, an older nonce is overwritten after ~8 s in practice); a response is accepted only when its
  echoed nonce matches an unexpired issued nonce, so foreign/unsolicited or stale responses are dropped.
  Query payload is empty (0 bytes); larger/unknown payloads are ignored.
- `DiscoveryResponse` payload (all fixed-width little-endian, exact consumption, `<= 512` bytes):
```
offset  size  field
0       1     flags              u8 (bit0 passwordRequired; >1 rejected)
1       1     playerCount        u8 (1..maxPlayers)
2       1     maxPlayers         u8 (2..16)
3       2     gamePort           u16 (non-zero host TCP/UDP game port)
5       ...   gameVersion        str16 (<= 32)
...     ...   hostName           str16 (<= 24 UTF-8, normalized)
...     ...   activityType       str16 (<= 96)
...     ...   activityName       str16 (<= 96)
...     ...   scenarioName       str16 (<= 96)
...     32    modManifestDigest  bytes[32] (host active-module manifest SHA-256; Section 14.1)
```
- No secrets are carried. Responses are rate-limited (token bucket, burst 32 / refill 16 per second).
  Browsers dedupe hosts by address + game port and cap the discovered host list (32); discovered host
  entries expire after a 10 s monotonic TTL and are refreshed by each verified response. Discovery packets
  are bounded (receive buffer 2048; datagrams over the payload cap are ignored) and never allocate
  unbounded memory. Hosts advertise activity/scenario from the lobby selection (or the CLI launch
  configuration outside lobby mode) and slot-0 host name from the authoritative lobby roster. `passwordRequired`
  only advertises the flag; see Section 10.5.

## 10. Phase 6 lobby, roster and chat protocol

Lobby mode (`NetLaunchConfig.LobbyMode`) is used by `MultiplayerMenuGUI` and the headless lobby test.
Phase 5 CLI direct-IP auto-start behavior (`-net-host`/`-net-join` without lobby mode) is unchanged.
In lobby mode the host handshake admission defers activity/scenario identity (policy
`DeferActivitySelection = true`) because the host chooses the scenario inside the lobby; the client
learns and adopts the host selection from `StartConfig`/`LobbyRoster`. Game version, protocol version
and mod-manifest digest are still validated at handshake, and the client still verifies its local slot
and seed in `StartConfig`.

### 10.1 `LobbyRoster` (`0x0301`, host -> all clients)

```
offset  size  field
0       4     magic              u32 (0x504E4343)
4       2     protocolVersion    u16 (2)
6       4     revision           u32 (host increments on every roster/selection change)
10      1     flags              u8 (bit0 started (start barrier begun), bit1 passwordRequired, bit2 matchRunning; >0x07 rejected)
11      1     maxPlayers         u8 (2..16; max human players)
12      1     totalSlots         u8 (2..16; equals rosterCount; maxPlayers <= totalSlots)
13      ...   activityType       str16 (<= 96, non-empty)
...     ...   activityName       str16 (<= 96, non-empty)
...     ...   scenarioName       str16 (<= 96, non-empty)
...     1     rosterCount        u8 (== totalSlots)
...     ...   roster entries     repeated rosterCount times:
                u8 slot (0..totalSlots-1, unique, every slot present)
                u8 flags (bit0 active, bit1 human, bit2 remote, bit3 ready, bit4 spectator; >0x1F rejected)
                u8 team (0..15)
                u8 colorIndex (0..15)
                str16 playerName (<=24 UTF-8 bytes, normalized, non-empty for human slots)
```
Validation (`ValidateLobbyRoster`): magic/version exact; ranges/flags as above; unique slots covering
`0..totalSlots-1`; `remote` implies `human`, `spectator` implies `human`, `human` implies `active`;
names canonical normalized (control-stripped, valid UTF-8, <=24 bytes, non-empty and not
whitespace-only for human slots). Host slot 0 invariant is
enforced: slot 0 must exist, `active=true`, `human=true`, `remote=false`, `spectator=false`. Host builds
the full roster including AI slots (`human=false`, named `AI N`). Clients never mutate their local copy;
they only render host-sent state and send requests via `LobbyClientUpdate`.

Host authority rules: joined clients are assigned the lowest free slot `1..totalSlots-1`; remaining
slots are AI. Host controls any slot's team/color/ready/spectator/name (`HostUpdateLobbySlot`) and the
activity/scenario selection (`SetLobbyScenario`). Host updates to slot 0 sync the host player name
(`Config.PlayerName`, normalized), and discovery advertises the authoritative slot-0 roster name.
Client requests only change the requesting slot's ready/team/color/spectator/name; slots/host/human
flags are never client-mutable, and slot 0 is rejected for client updates (the host local-update path
uses an explicit host-authority flag). Color collisions are resolved by
`ResolveLobbyColorIndex(usedHumanColorMask, requested)` to the requested index when free, otherwise to
the lowest free index from `PlayerColorTable` (`0..15`); full palette is rejected. The host only counts
human active slots (excluding the slot itself) when resolving collisions. A spectator slot is a
lobby-only flag in Phase 6: live spectator semantics were deferred to Phase 10, whose risk gate chose
the restart-only rejoin fallback (Section 17) - spectator requests are refused with the visible
spectator-disabled detail (`LobbyError(InvalidRequest)` / `LobbyFailure`), the Phase 6 roster bit stays
on the wire but can no longer be set, and the host still refuses `StartMatchFromLobby` while any
remote human spectator is present. AI -> human conversion is unsupported in Phase 6
(`HostSetLobbySlotIsAI(slot, false)` on an AI slot returns false with a visible `LobbyFailure`/detail;
no silent success). Remaining/reconnecting clients become AI after leaving; no hot-join after match
start (mid-match joins are rejected with `ShuttingDown` + the visible rejoin-disabled detail,
Section 17). `Revision` increments on every actual roster/selection change and on lobby state
transitions (join/leave/start flags/matchRunning).

### 10.2 `LobbyClientUpdate` (`0x0302`, client -> host)

```
offset  size  field
0       4     magic              u32 (0x504E4343)
4       2     protocolVersion    u16 (2)
6       1     requestedFlags     u8 (bit0 ready, bit1 team, bit2 color, bit3 spectator, bit4 name; >0x1F rejected)
7       1     ready              u8 (0 or 1)
8       1     team               u8 (0..15)
9       1     colorIndex         u8 (0..15)
10      1     spectator          u8 (0 or 1)
11      ...   playerName         str16 (<=24 UTF-8 bytes; non-empty when name flag set)
```
Client sends all flags for full state; `requestedFlags == 0` is rejected as `InvalidRequest`. Host applies
only flagged fields to the sender's slot via `ApplyLobbyClientUpdate` (canonical name, color collision
resolution) after validating the sender is an established lobby human; failures return `LobbyError` and
leave state unchanged. A request whose resulting roster state equals the prior state is a no-op: it is
accepted without incrementing `Revision` or broadcasting `LobbyRoster`. Per-sender lobby-update token
bucket (burst 10, refill 10/s, integer microseconds) silently drops excess updates without broadcast or
error amplification. Host rebuilds and rebroadcasts `LobbyRoster` with incremented revision after every
accepted change or join/leave. Per-peer protocol violations never raise a host-wide fatal error: the
host sends a best-effort `LobbyError`/`Disconnect`, drops the offending peer, updates the roster (slot
becomes AI) and stays alive. This drop path applies to malformed frames, wrong-phase or host-only message
types, and `ChecksumReport`/`DesyncReport` decode failures or wrong reporter slot; semantic or
inconsistent checksum/desync reports (out-of-window or non-cadence ticks, matching/unknown tick hashes,
unknown or inactive offending slot) are ignored without pausing the match and without `LobbyError` or
disconnect.

### 10.3 `LobbyError` (`0x0303`, host -> client)

```
offset  size  field
0       4     magic              u32 (0x504E4343)
4       2     protocolVersion    u16 (2)
6       1     reason             u8 (LobbyErrorReason; 0..10, unknown rejected)
7       ...   detail             str16 (<=128 UTF-8 bytes, control-stripped)
```
`LobbyErrorReason` values: 0 None, 1 NotHost, 2 AlreadyStarted, 3 NoFreeSlot, 4 InvalidSlot, 5
InvalidTeam, 6 InvalidColor, 7 InvalidRequest, 8 StartFailed, 9 RateLimited, 10 ShuttingDown.
Errors are advisory/visible; malformed/oversized/rate-limited chat is ignored silently with bounded
counters (no unbounded allocation).

### 10.4 Chat (`0x0701` `ChatSend`, `0x0702` `ChatMessage`)

```
ChatSend payload (client -> host; host chat is local API):
offset  size  field
0       4     magic              u32
4       2     protocolVersion    u16
6       1     scope              u8 (0 all, 1 team; other rejected)
7       1     reserved           u8 (0; non-zero rejected)
8       ...   text               str16 (<=240 UTF-8 bytes, valid UTF-8, control characters stripped, non-empty)

ChatMessage payload (host -> clients; sender identity assigned by host):
offset  size  field
0       4     magic              u32
4       2     protocolVersion    u16
6       1     scope              u8 (0 all, 1 team; other rejected)
7       1     senderSlot         u8 (0..15)
8       ...   senderName         str16 (<=24 UTF-8 bytes, normalized, non-empty)
...     ...   text               str16 (<=240 UTF-8 bytes, valid UTF-8, control-stripped, non-empty)
```
Chat text is validated with `NormalizeChatText`: invalid UTF-8 is rejected (send returns false; relay
ignores the frame), control characters are stripped, and text over 240 UTF-8 bytes is rejected.
Rate limit: host keeps one token bucket per sender slot (burst 5, refill 5/s, integer microseconds);
over-limit frames are dropped silently. Client also applies a local bucket for UI friendliness; the
host bucket is authoritative. Host relays `all` to every established client and `team` only to clients
whose roster slot has the same team as the sender (including host slot 0 for host-sent team chat).
Host assigns sender slot/name from its authoritative roster (clients cannot spoof names). Chat is not
logged to files or persisted.

### 10.5 Password, rejects and start handoff

- Password is stored in host memory only (never logged, persisted, or put in argv). Phase 6 advertises
  `passwordRequired` (discovery flag and lobby roster flag). Phase 9 replaces the Phase 6 reject-all
  placeholder with the challenge-response flow of Section 16: clients without security capabilities get
  typed `PasswordRequired`; clients that advertise a password but send a wrong proof get typed
  `AuthFailed`; hosts requiring encryption reject plaintext clients with typed `EncryptionRequired`.
  The GUI Host Setup and Browser screens have masked, memory-only password fields (Phase 9) and the
  Host Setup `Require encryption` toggle; the password is never sent on the wire.
- Join/connect failure reasons are mapped to `MultiplayerMan::LobbyFailureReason` (typed: Timeout,
  VersionMismatch, GameVersionMismatch, ActivityMismatch, ScenarioMismatch, ModMismatch, Full,
  PasswordRequired, AuthFailed, Refused, ProtocolError, ShuttingDown, HostLost, StartFailed,
  EncryptionRequired) and shown visibly in the lobby UI. Rejects: no free slot or `maxPlayers` reached
  -> `Full`; start barrier begun or match started -> `ShuttingDown` with the fixed visible rejoin-
  disabled/restart-only detail (Phase 10 fallback, Section 17); wrong game version ->
  `GameVersionMismatch`; wrong protocol/magic -> `VersionMismatch`; mod digest mismatch -> `ModMismatch`;
  password required -> `PasswordRequired`; wrong password proof -> `AuthFailed`; plaintext client to an
  encryption-required host -> `EncryptionRequired`; connect timeout -> `Timeout`; unexpected close ->
  `Refused`/`HostLost`.
- Start handoff reuses Phase 5 `StartConfig`/`StartReady`/`StartAck` (`0x0401-0x0403`): host
  `StartMatchFromLobby()` builds `StartConfig` from the lobby roster (spectators disallowed; human
  slots from lobby, remaining slots AI), the host SimConfig, fixed D and seed; sends `StartConfig`
  (lobby roster flags switched to started), clients reply `StartReady`, host sends `StartAck` and both
  sides enter `StartMatchCommon` -> `Started` with identical activity/scenario/seed/SimConfig/D/roster
  -> Activity launch (`ConsumeStartActivityRequest`). Client `StartConfig` adopts the host's
  activity/scenario selection in lobby mode and still validates local slot human membership and local
  launch seed. Start failures return a visible error: in lobby mode a participant disconnect during the
  start barrier, a start-ready timeout or a SimConfig freeze failure calls `FailLobbyStart`, which resets
  the barrier, broadcasts the roster with `Started=false` and sends `LobbyError(StartFailed)` so the host
  stays in the lobby with a visible `StartFailed` failure (non-participant/spectator disconnects during
  the barrier remove the peer without failing the start); Phase 5 CLI mode (`!LobbyMode`) keeps its fatal
  barrier semantics. Recovery rules: a pending handshake that completes after the host requested start
  (`HostConfigSent`/`Started`) is never added to the roster or barrier and is rejected with
  `LobbyError(AlreadyStarted)` + disconnect; after a `FailLobbyStart` rollback the host sets an internal
  rollback flag so a late `StartReady` from the aborted attempt is consumed (ignored) instead of treated
  as a violation, and the client clears `HasStartConfig` on the `Started=false` roster/`LobbyError`
  `StartFailed` so a fresh `StartConfig` from the next start attempt is accepted (a new host start clears
  the rollback flag and resends `StartConfig`). A client that received a typed `LobbyError` and then sees
  the connection close keeps that failure reason/detail (visible Error) instead of reporting `HostLost`;
  normal host loss without a prior `LobbyError` still reports `HostLost`/connection closed. Player names
  that are empty or contain only ASCII whitespace are rejected by `NormalizePlayerName`. An Activity
  start failure is reported and keeps the user in the menu.

### 10.6 In-game overlay status

`NetGameActivity::RefreshNetworkOverlay` renders palette-safe 8bpp HUD text (`FrameMan::SetScreenText`)
and extends the Phase 5 message with ping/jitter and rejected bundle count (`BundlesRejected`, labelled
"rejected") from `MultiplayerMan::Status` while a match runs. Packet loss percentage is not tracked
separately in Phase 6; the counter reports rejected UDP bundles. Stall, desync, host-lost and fatal
messages remain as in Section 8.9.

### 10.7 Phase 6 known limits

- No resync/rejoin mid-match and no hot-join; Phase 10's risk gate selected the restart-only rejoin
  fallback (mid-match rejoin and spectators are disabled with visible typed reasons; a dropped slot
  stays deterministic AI; host restarts a fresh lobby/match; recorded input logs remain auditable via
  `-net-replay`) - see Section 17 and `.context/RESYNC-DECISION.md`. Phase 9 adds
  optional password challenge-response, AEAD control/UDP MAC secure mode, masked host/browser password
  fields and optional best-effort UPnP/NAT-PMP (`EnableUPnP` default false) - see Section 16; only
  `NetworkCompatible` activity presets whose scene matches and `GAScripted` excluded until audited;
  Phase 5 restrictions (buy/inventory modal disabled, same `-seed` required, crossplay deferred until
  determinism gate PASS) still apply.
- `-net-lobby-test <role>` headless scripted lobby harness (used by `Tools/net_lobby_test.py`) drives
  `MultiplayerMan` public lobby API on loopback with temp settings and no GUI; it runs after data
  modules are loaded (full startup path) and is a test-only CLI mode that never changes normal launch
  behavior. Roles: `host` (legacy alias `host-config`), `client`, `host-password`, `host-full`,
  `client-expect-password`, `client-expect-full`, `client-timeout`, `client-hold`. The harness covers
  happy-path roster/controls/color collision, all/team chat filtering, no-op update rejection, AI
  conversion failure visibility, chat validation/rate limit, start handoff + lockstep ticks, LAN
  discovery query/response, Full/PasswordRequired typed rejects (asserting `RejectedJoins > 0`),
  connect timeout, and non-logging of the test password value.

## 11. Selftest vectors (`-headless -netselftest`)

`NetSelfTest::Run()` exercises local loopback/ephemeral ports only (never requires Data modules or a
window; does not log payloads/player names) and exits 0 on pass, non-zero with detail on failure:

- Encode/decode fixed-width LE primitives, truncated/trailing reads, UTF-8 validation, control
  stripping, player-name 24-byte cap and empty/whitespace-only name rejection, chat 240-byte cap, frame
  header/limits, handshake request/response/reject round-trips, bad digest/slot/token/port/reason
  vectors.
- Admission validation for every reject reason (VersionMismatch, GameVersionMismatch,
  ActivityMismatch, ScenarioMismatch, ModMismatch, Full, PasswordRequired, AuthFailed, ProtocolError,
  Timeout, ShuttingDown).
- Token-bucket rate limiter integer refill/limits (including sub-second fractional carry at 100 ms
  and 60 Hz-style 16667 us polling, huge-elapsed saturation, and `Reset()` restoring a full burst
  while preserving the configured refill rate), session state machine transitions, ping/pong and UDP
  header vectors including bad-magic handshake response/reject.
- Address parsing (IPv4 direct IP:port, rejects IPv6/out-of-range), TCP listen/accept/connect/nonblocking
  send/recv, TCP+UDP same numeric ephemeral port binding, UDP bind/sendto/recvfrom/broadcast option.
- Loopback handshake accept + duplicate handshake reject, fragmented and coalesced TCP frames,
  truncated stream, oversize frame header, unknown message ID, bad UTF-8 handshake, rate-limit flood,
  handshake timeout expiry, heartbeat timeout expiry, bounded failure connecting to a closed loopback
  port, unsolicited/mismatched Pong rejection (outstanding-Ping flag cleared only by a matching Pong)
  and multi-sample RTT/jitter EWMA bounds, connection reuse/reset after reject/close (pending send
  bytes 0), send-queue backpressure bound.
- UDP input send/recv with session token binding plus token/source/unknown-type/malformed/oversize
  (1213-, 1400- and 3000-byte datagrams) rejections; terminal disconnect clearing the bound UDP
  endpoint and rejecting UDP send/poll; deterministic malformed/fuzz vectors (no crash/unbounded
  allocation); clean shutdown.
- Phase 5 lockstep pure checks (no Data/scene required): input bundle/frame round-trip (48-byte frames,
  <=776-byte bundle), truncation/trailing/oversize/frame-count/zero-mask rejection, peer ownership/forged
  slot/non-human slot/tick-window rejection, ordered host bundle full-mask/missing/extra/tick rejection,
  D policy boundaries (no sample=2, LAN edge (30000,10000)=2, 29999us=2, just-over (30001,0)=5,
  jitter-only 20001us=4, 224999us=12, 225000us=AboveCap, saturation),
  checksum comparator match/mismatch, desync pause-order helper (`None`/`Pause`/`AlreadyPaused`),
  StartConfig/StartReady/StartAck/ChecksumReport/DesyncReport/DesyncPause/TickWait round-trips and invalid
  value rejects (including non-zero `reserved`, non-zero `matchStartTick`, all-AI roster, non-cadence desync
  tick and slot >= 16), Phase 5 message ID known/range checks, closed-connection session identity/Token
  clearing while preserving reject diagnostics, and bounded inbound queue message-count/byte limits.
- Multiplayer loopback (`Tools/net_lockstep_test.py`) asserts two-process host + client lockstep exit 0 with
  matching traces/hashes; optional `--drop-client` observes visible stall/no advance.
- Phase 6 lobby protocol checks (pure, no Data required): lobby/chat message IDs and ranges plus
  `IsKnownMessageType` negatives for unassigned/reserved IDs, chat normalization (240-byte cap, invalid
  UTF-8, control stripping, empty), ChatSend/ChatMessage round-trips and malformed/truncated/trailing
  rejects, chat rate limiter burst 5/refill 5/s and lobby-update rate limiter burst 10/refill 10/s,
  whitespace-only lobby roster name rejection, color collision helper and ApplyLobbyClientUpdate
  lowest-free resolution/revision/authority/error cases (including host-slot invariant vectors,
  `RequestedFlags == 0` rejection, no-op updates without revision bump, slot-0 rejection without host
  authority and acceptance with host authority), LobbyRoster encode/decode validation and malformed
  vectors, LobbyClientUpdate flag/range/truncation/trailing validation, LobbyError round-trip/unknown
  reason, DiscoveryResponse encode/decode/bounds and discovery UDP query/response packet headers,
  `IsPrivateOrLoopbackIPv4` private/loopback/public boundary vectors, and `DeferActivitySelection`
  handshake admission behavior.
- Phase 6 headless lobby loopback (`Tools/net_lobby_test.py`, `-net-lobby-test <role>`): host+client
  happy path (join, host slot controls, client request, no-op update rejection, color collision, chat
  validation/rate, team chat filtering, AI conversion failure visibility, start handoff and few lockstep
  ticks), LAN discovery query/response responder, Full and PasswordRequired typed rejects (asserting
  rejected-join state, password value not logged), connect timeout typed failure, and `client-hold`
  observing the host close after the Full reject. The holder keeps the only remote slot until the host
  closes (90 s guard, well above the 17-24 s late-client cold data load), so the late client always
  arrives while the slot is occupied and the Full reject is deterministic. Scenarios are isolated by
  port/settings directory and run concurrently with generous startup budgets.
- Phase 8 checks (`-netselftest --manifest --modsync`, included by default): SHA-256 FIPS 180-4
  vectors (empty/"abc"/two-block/1,000,000 'a'/55-56-57-64 zero boundaries, hex conversion), manifest
  canonical ordering/digest stability/order independence/one-byte change/volatile exclusions/diff
  summary, new mod-sync codec round-trips and truncated/trailing/bounds rejects, path/module/chunk
  validation vectors, and real modular staging/install filesystem vectors as detailed in Section 14.5.
  `Tools/net_modsync_test.py` (run by `scripts/build.ps1 -RunTests`) additionally verifies loopback
  mismatch reject, decline, accept/install/enable/staging cleanup, overwrite consent refusal/acceptance,
  and unchanged official `Data/` tree hash.

## 12. Change control

- Protocol version bumps on any incompatible wire change (MAJOR SemVer impact). Reserved ranges are
  filled only by updating this document and the Phase cards; unknown IDs remain rejected until assigned.
- Phase 8 replaces only the placeholder digest contents (SHA-256 manifest digest); the 32-byte field
  layout stays stable.
- Phase 7 additions (`0x0410-0x0414`, input log format, structured log) are additive; existing
  Phase 4-6 payload layouts are unchanged. Phase 9 bumps the protocol version to **2** because clients
  always send `HandshakeCapabilities` (0x0104) and secure handshakes bind the new transcript.

## 13. Phase 7 hardening (internet/tournament + dedicated host)

### 13.1 Adaptive D confirmation and BundleNack/resend (`0x0410`)

- D is still computed once by `NetProtocol::EvaluateInputDelay(rtt, jitter, hasSample)` from integer
  monotonic RTT/jitter samples (LAN <= 30 ms RTT and <= 10 ms jitter -> D=2; otherwise
  `4 + floor((rtt+jitter)/25000)` clamped to 4..12; above 12 -> `AboveCap` reject; no sample -> D=2),
  recorded in `StartConfig.delayTicks`, and never changes per tick. All peers use the host-provided D.
- Host retains the last `c_MaxBundleCacheTicks = 120` built ordered bundles up to
  `c_MaxBundleCacheBytes = 100 KiB` (bounded map, oldest evicted). Periodic ~100 ms rebroadcast of the
  newest ~8 bundles remains; consumed `HostReadyBundles` ticks are never re-added.
- `BundleNack` (`0x0410`, client -> host, 12 bytes):
  `[u32 firstTick][u32 lastTick][u16 slot][u16 reserved=0]`. Validation: `slot < 16`, reserved 0,
  `firstTick <= lastTick`, span `lastTick - firstTick < c_NackMaxRangeTicks (32)`, `slot` equals the
  sender's assigned slot, exact consumption. Malformed payload/slot mismatch is a per-peer violation
  (`LobbyError`/`Disconnect`); valid-but-out-of-window ticks are ignored safely. Per-peer bucket burst 8,
  refill 8/s; excess is dropped and counted (`RateLimitedMessages`) + logged. Host retransmits each
  cached tick in range to that peer's bound UDP endpoint/token via `InputPacket`; duplicates/late/
  out-of-window are dropped safely by normal receiver rules.
- Client sends a NACK when stalled waiting for `NextSimTick` for >= 150 ms (at most one per 200 ms,
  range `[NextSimTick, NextSimTick + D + 2]`, own bucket burst 8/refill 8/s). Client `SendClientFrame`/
  resend behaviour and host periodic rebroadcast are unchanged.

### 13.2 Per-connection rate limits and abuse handling

- Inbound TCP frame bucket remains burst 128 / refill 240 frames/s (`NetConnection`); flood -> typed
  `RateLimited` state + `HandshakeReject(ProtocolError)` detail "rate limit exceeded" and connection close.
- Per-peer UDP input lane: bucket burst 512 / refill 1024 datagrams/s (`TokenBucketRateLimiter`,
  integer microseconds; sized so legitimate 60 Hz pipelining/resends and fast headless runs are not
  throttled while floods remain bounded). Excess datagrams are dropped, counted in `BundlesRejected` /
  `RateLimitedMessages`, and logged once per peer as `event=rate_limit kind=input_udp`.
- Per-Poll receive/accept caps: host accept loop <= 32 accepts per Poll; host and client UDP receive loops
  <= 64 datagrams per Poll; discovery receive <= 32 per Poll. Remaining datagrams stay queued for the next
  Poll (no unbounded work per frame; flood starvation guard).
- `BundleNack` bucket burst 8 / 8/s; `MatchControlRequest` bucket burst 4 / 2/s; chat bucket burst
  5 / 5/s; lobby update bucket burst 10 / 10/s; discovery response bucket burst 32 / 16/s. Excess
  requests are dropped without amplification and increment `RateLimitedMessages`; chat/lobby limits keep
  their Phase 6 silent-drop behaviour plus structured logging. Host never raises a host-wide fatal error
  for per-peer abuse; malformed control payloads drop the offending peer (`LobbyError` + `Disconnect`),
  host stays alive, all counters/logs bounded (no chat bodies/passwords).

### 13.3 Structured network log (`-net-log <path>`)

- `RTE::NetLog` writes one `key=value` line per event to stderr and (if configured) the `-net-log <path>`
  file: `ts_ms=<monotonic ms> tick=<n> event=<name> key=value ...`. Values are control-character
  sanitized, line length capped at 512 bytes, and sensitive keys (`password`, `secret`, `token`, `key`,
  `chat`, `auth`) are always rendered `<redacted>`. Chat bodies, passwords, and keys are never logged.
- File is bounded to 4 MiB and rotates to `<path>.1` (old `.1` replaced) before exceeding the bound.
- Key events: `host_start`, `client_start`, `handshake`, `state` (`side`, `state`; `Running` is emitted
  every 60-tick checksum boundary on Host/Client as a bounded liveness marker), `lobby_roster`, `start_config`,
  `order_issued`/`order_ack`/`order_received`/`slot_control`/`pause`/`resume`/`surrender`/`match_end`,
  `order_rejected` (`reason=late|window|cap`; client late/out-of-window/cap policy), `order_barrier_timeout`,
  `grace_timeout`, `handshake_reject` (includes the bounded reject `detail` for rejected late/mid-match
  joins), `rtt_sample_timeout`, `nack_request`/`nack_retransmit`, `rate_limit`, `checksum_mismatch`,
  `stall`, `error` (`kind=fatal|replay_start`), `input_log_start`/`input_log_limit`/`input_log_stop`,
  `replay_start`/`replay_end`/`replay_mismatch`, `net_metrics` (only Host/Client sessions; includes observed
  `max_udp_sent_bytes`/`max_bundle_payload_bytes` and `bytes_scope=udp_input_lane`),
  `dedicated_host_start`, `autostart`, `match_ended_exit`, plus legacy `net_message` lines. A mapper
  placeholder field (`mapper=placeholder`) is recorded on host start for later Phase 9 mapping.
- `NetLog::Log()` raw `key=value` text is parsed token-by-token and routed through the same sanitize/redact
  rules as `LogFields` (sensitive keys always `<redacted>`). The logger is single-threaded by design (main
  thread only, no internal mutex); signal handlers only set an async flag and never log. File lines are
  flushed per write for liveness/crash durability.

### 13.4 Deterministic grace-timeout AI takeover (`SlotControlOrder` `0x0411`)

- `SlotControlOrder` (host -> all, 12 bytes):
  `[u32 effectiveTick][u8 slot][u8 mode][u8 reason][u8 reserved=0][u32 orderSequence]`.
  `mode`: 0 Human, 1 AI, 2 NoInput; `reason`: 0 HostRequest, 1 GraceTimeout, 2 Departure; sequence
  non-zero host monotonic idempotency key. Unknown mode/reason/sequence 0/slot 0 or >= 16/truncation/
  trailing rejected (host slot 0 always stays human; encode, decode and host issue all reject slot 0).
- Host missing-input grace: while stalled on missing human slot frames for > `c_GraceTimeoutMs =
  10000 ms`, host issues a `SlotControlOrder(slot, AI, GraceTimeout, effectiveTick=NextHostBundleTick)`
  (one slot per poll), requiring acks from all currently established remote peers (see barrier below).
  The 10 s window preserves the Phase 5 `--drop-client` 3 s stall observation.
- Barrier timeout never proceeds without acks: `EvaluateOrderBarrier` returns `Wait` until every required
  peer acked, `Apply` on full acks, or `Timeout` after `c_OrderBarrierTimeoutMs = 5000 ms`. On `Timeout`
  the host logs `order_barrier_timeout` and flags every non-acking connected peer for removal
  (`Disconnect`, removed on the next poll) and does NOT apply the order in that pass; a later poll
  recomputes required peers without removed peers and applies only when all remaining required peers
  acked. A peer cannot remain connected with an old `HumanMask` while the host applies the new one.
- Apply-at-tick: at `NextSimTick >= effectiveTick` after acks, all peers apply identically: roster/
  `StartConfig.Roster` entry gets `active=true, human=false, remote=false`, name normalized to
  `AI <slot+1>`, control mode stored in the local roster (`ControlMode`: 0 Human/1 AI/2 NoInput);
  `HumanMask` is recomputed from `StartConfig.Roster` (no synthetic bit-0 fallback; slot 0 is invariant
  human so the mask is never forced inconsistently); `AiControlledMask` bit set; host stops waiting that
  slot and bundle validation uses the new `HumanMask`; pending frames from the slot are no longer
  required; the local peer's own slot no longer captures/resends local frames once removed. Both host and
  client apply pending orders only at the `NextSimTick >= effectiveTick` boundary (client `BeginSimTick`/
  poll-before-tick; host before building/executing `effectiveTick` bundles, blocking ticks `>= effectiveTick`).
- Real deterministic takeover semantics: `NetGameActivity::ApplyNetworkRosterStates()` runs inside the
  simulation tick `Update()` (never from the overlay poll), flips `m_IsHuman`/`m_IsRemote`, and on a
  mode transition applies the controller change to the slot's controlled actor exactly once on every
  peer: `AI` -> `CIM_AI` controller plus deterministic `AIMODE_SENTRY` for `AHuman`/`ACrab`;
  `NoInput` -> `CIM_DISABLED` (frozen no-input actor); `Human` -> `CIM_PLAYER`. `AiControlledMask`
  therefore reports both AI and NoInput takeovers; the overlay shows `AI/no-input slots`.
- Known limitation (takeover respawn): controller modes are applied once at the transition tick to the
  slot's currently controlled actor (`ApplySlotControlModeToActor`) and are not re-applied to later
  respawned/replacement actors. A `NoInput` slot's later actors are therefore not re-disabled and fall
  back to normal non-human/team-AI control; `AI` takeover follows the normal non-human team-AI path;
  `Human` restores `CIM_PLAYER` on the actor present at that tick. The replicated roster (`Human`,
  `HumanMask`, `ControlMode`, `AiControlledMask`) remains authoritative for input capture and bundle
  validation.
- Idempotency: host sequence non-zero; clients keep a bounded 64-entry `SeenHostOrders` set; duplicate
  order sequence is ignored (still re-acked). Client order validation requires
  `IsOrderEffectiveTickInWindow(effectiveTick, NextSimTick)` (lookahead <= 64; late/out-of-window orders
  are ignored without ack and logged `order_rejected reason=late|window`) and caps `ClientPendingOrders`
  at 32 (`order_rejected reason=cap`; no ack, host barrier times out and drops the peer). Host loss still
  ends match with no migration.

### 13.5 Tick-barriered match control (`MatchControlOrder` `0x0412`, `MatchControlRequest` `0x0413`, `OrderAck` `0x0414`)

- `MatchControlOrder` (host -> all, 12 bytes):
  `[u32 effectiveTick][u8 action][u8 sourceSlot][u8 reserved=0][u8 reserved2=0][u32 orderSequence]`.
  `action`: 0 Pause, 1 Resume, 2 Surrender, 3 End; `sourceSlot < 16`; sequence non-zero.
- `MatchControlRequest` (client -> host, 8 bytes):
  `[u8 action][u8 slot][u16 reserved=0][u32 clientSequence!=0]`; host validates slot == peer slot,
  per-peer bucket burst 4/2/s, ignores repeated clientSequence, then issues its own
  `MatchControlOrder` (host is trusted referee).
- `OrderAck` (client -> host, 8 bytes): `[u32 orderSequence][u8 kind (1 SlotControl, 2 MatchControl)]
  [u8 slot][u16 reserved=0]`; slot must equal sender slot; ack sets bit in the host required mask.
- Effective ticks (integer): Pause -> `NextSimTick + max(DelayTicks, 2)`; End -> same unless already
  paused (`NextSimTick`); Resume/Surrender -> `NextSimTick`. `IsOrderEffectiveTickInWindow` bounds
  future effective ticks to 64 ahead. Host blocks building and executing ticks `>= effectiveTick`
  until the order is acked by every established remote peer; the 5 s barrier timeout never proceeds
  without acks: non-acking peers are disconnected/removed and the order applies only when the remaining
  required peers acked (see 13.4). Clients ack immediately on receipt, queue the order by effective tick,
  and apply at the tick boundary before bundle validation/execution (`SeenHostOrders` idempotency).
- Clean End shutdown: an End order is a clean terminal on both sides. Peers do not send `Disconnect`
  after `MatchEnded`; a client treats a received/queued End as clean even if the host closes TCP before
  the effective tick; `NetConnection::HandleDisconnect` and the remote TCP EOF/error branches of
  `NetConnection::PollSocket` preserve already-queued inbound messages (only stream byte buffers are
  dropped). The host
  keeps servicing NACK/resend/cached-bundle traffic for a bounded post-End grace (`3 s`, last 32 cached
  bundles rebroadcast every 50 ms) until clients reach the End tick and close, then closes. Host loss
  without End still reports HostLost.
- Host `RequestMatchAction` issues orders directly; clients send `MatchControlRequest`. In a network match
  `Esc`/gamepad START/BACK (and Android Back) opens a local pause overlay in `Main` instead of a local
  Activity pause: the lockstep simulation and networking keep running, the local slot contributes a zeroed
  `PlayerInputFrame` to its bundles while the overlay is open, and the overlay consumes hardware input
  edges each frame (so held/wheel/text/mouse edges do not accumulate when no tick runs). The overlay has
  Resume, Settings, and Pause Match/Resume Match; the latter sends a host pause/resume request through
  the same `MatchControlRequest`/`MatchControlOrder` path. Surrender/End have a two-press keyboard
  confirmation in `Main`: `F8` then `F8` within 3 s requests Surrender; `F9` then `F9` requests End; the
  overlay shows the armed confirmation prompt. Touch/mouse confirmation buttons remain a documented
  DR-UI-2 follow-up (keyboard path implemented; API + overlay states implemented).

### 13.6 Input log format and replay (`-net-record-input <path>`, `-net-replay <path>`)

- Host writes a bounded binary log (max 64 MiB, max `c_MaxInputLogRecords = 2,000,000` records
  including the terminating End record; recording stops at the bound with `InputLogFailed` and
  `event=input_log_limit reason=max_records` and still writes a best-effort End record):
  `Header`: `[u32 magic "CCLG" (0x474C4343)][u16 version=1][u16 reserved=0][u32 startConfigLen]
  [startConfig payload (EncodeStartConfigPayload layout)][u32 totalTicks (0=unknown)]`.
  `Chunks` (exact **16-byte** header `c_InputLogChunkHeaderBytes`): `[u32 magic "CHNK" (0x4B4E4843)]
  [u16 version=1][u16 flags (bit0 RLE)][u32 uncompressedSize (<=4096)][u32 storedSize (<=8192)]
  [stored bytes]`. Optional RLE uses control byte: high bit 0 -> literal run `(ctrl+1)` bytes; high bit
  1 -> repeat `((ctrl&0x7F)+1)` copies of next byte. `Records` inside decompressed chunks:
  `[u8 type][u16 length (<=2048)][payload]`:
  1 `OrderedBundle` = encoded InputBundle payload; 2 `SlotControlOrder` = encoded order; 3
  `MatchControlOrder` = encoded order; 4 `Checksum` = `[u32 tick][u64 hash]` (multiple of 60);
  5 `End` = `[u32 finalTick][u64 finalHash]`. Truncated/malformed headers/chunks/records are rejected
  (including chunk headers shorter than 16 bytes); no chat bodies/secrets are stored.
- Host records: ordered bundles as built, applied slot/match orders, host checksum records every 60
  ticks, and an End record with final tick + `DeterminismChecker::ComputeSimStateHash(true)` at stop
  (including stop by `-sim-updates N`, which gives FinalTick=N).
- Replay (`-headless -net-replay <path>`): `Main` reads the header seed before RNG init, freezes the
  recorded `SimConfig`, starts the recorded activity, applies recorded slot orders at their effective
  ticks, feeds recorded ordered bundles sequentially, verifies every recorded 60-tick checksum, and
  stops exactly at `EndRecord.FinalTick` (recorded bundles at/after FinalTick are truncated; FinalTick is
  authoritative). It compares the final state hash at that tick, prints `NET REPLAY OK ticks=<n>
  finalHash=<h>` only when finished without mismatch, else `NET REPLAY FAILED ... detail=<reason>` and
  exits nonzero on any mismatch/missing bundle/empty log. No networking sockets are opened in replay
  mode.

### 13.7 Dedicated headless host CLI and `-require-encryption` (Phase 9 now implemented; see Section 16)

- `-host` implies `-headless` and starts the Phase 6 lobby in dedicated mode without menus/`RunMenuLoop`.
  Flags: `-port <1..65535>`, `-maxplayers <2..16>` (human peer cap only; never changes slots),
  `-net-slots <2..16>` (total logical slots; default 16 for dedicated `-host`; humans <= slots),
  `-activity <type> <preset> <scenario>`, `-autostart`, `-net-log <path>`, `-net-record-input <path>`,
  `-require-encryption`, `-net-replay <path>`. Phase 8 adds `-net-sync-mods` (host opt-in verified sync),
  `-net-modsync-test <role>` (headless loopback mod-sync test, conflicts with `-host`/`-net-host`/
  `-net-lobby-test`) and `-netselftest --manifest --modsync` (Phase 8 selftest flags; checks are on by default).
  `-maxplayers`/`-net-slots` parsing is order-independent and behaves identically in either order: an
  explicit `-net-slots` below `-maxplayers`/`-net-humans` is rejected as humans > slots (for example
  `-net-slots 4 -maxplayers 8` and `-maxplayers 8 -net-slots 4` both fail), while without an explicit
  `-net-slots` dedicated `-host` keeps its 16-slot default and non-dedicated modes grow slots to fit the
  requested humans.
  Conflicting CLI combinations fail clearly: `-host` with `-net-host`/`-net-join`/`-net-lobby-test`,
  `-net-host` with `-net-join`, `-autostart` without `-host`, `-net-replay` with host/join flags, humans
  greater than slots.
- `-activity` is never pre-armed into `ActivityMan` for net sessions/dedicated host/replay: those modes
  launch only through the network/replay start barrier (no local `RestartActivity()` before network
  match). Non-net `-activity` behavior is unchanged.
- Password: read ONLY from environment `CCCP_NET_PASSWORD` when hosting (dedicated host reads it in
  `Main`, non-dedicated `-net-host` and headless `-net-join` read it during early argument handling;
  clients may use `CCCP_NET_CLIENT_PASSWORD`, falling back to `CCCP_NET_PASSWORD`); the temporary string
  is zeroized after `Configure`/`StartHostingLobby` copies it into in-memory session state, never placed
  in argv/logs/files. Phase 9 implements challenge-response authentication and AEAD secure mode
  (Section 16). `-require-encryption` is implemented: it requires host mode (`-host` or `-net-host`) and
  makes the host reject plaintext clients with typed `EncryptionRequired`; `RequireEncryption`/`Password`
  are preserved through `LobbyHostConfig`/`LobbyJoinConfig`/`NetLaunchConfig`.
- `-autostart` in lobby mode starts `StartMatchFromLobby` once the configured remote human count
  (`-maxplayers - 1`, at least 1) has joined; clients using ordinary `-net-join` are accepted by a
  dedicated lobby host because non-lobby clients ignore `LobbyRoster`/`ChatMessage` and continue with
  Phase 5 direct handshake/start semantics when activity/scenario defaults match. Host logs structured
  `dedicated_host_start`, `autostart`, lobby/match/state events and `net_metrics`; ends cleanly on End
  order (exit 0), fatal error (nonzero) or process termination. Password/chat bodies are never logged.
- Signals: SIGINT/SIGTERM and Windows console ctrl events set an async-safe flag polled by the main
  loops; during a running net match `Main` requests a host End order (bounded 2 s) before quitting so
  the input log End record is flushed and peers receive a clean End; otherwise it quits cleanly.

### 13.8 Selftests, fuzz and load tools

- `-headless -netselftest` keeps all Phase 4-6 checks and adds Phase 7 pure checks (new IDs/ranges,
  BundleNack/SlotControlOrder/MatchControlOrder/MatchControlRequest/OrderAck round-trips and truncation/
  trailing/range/sequence/slot-0 rejects, effective-tick window/name/order-barrier helpers, input log
  header/record/checksum/end round-trips, 16-byte chunk header, RLE compress/decompress edges inc.
  max 4096-byte runs, NetLog FormatLine redaction/line cap/rotation/invalid-path controls, immediate
  Ping RTT sampling on Established). It prints a `[netselftest] checks=<n> passed=<n> failed=<n>` count.
- `-headless -netselftest --fuzz` adds 2048 deterministic bounded malformed/truncated/oversize/unknown-ID
  decoder vectors including input-log header/record/chunk/RLE decoders (no crash/hang/unbounded
  allocation). `Tools/net_fuzz.py --seconds 20` launches a loopback host AND one real headless
  `-net-join` client, waits for an established ticking lockstep match, sends bounded malformed TCP
  frames and UDP datagrams (pre-handshake and match-control/input handlers), and asserts both processes
  stay alive and keep ticking (`state=Running` markers grow) with no crash marker; it reports TCP and
  UDP packet counts separately. `--timeout` is an overall deadline covering startup, fuzz, and post-fuzz
  liveness: on expiry the tool stops host/client cleanly, prints log tails, and fails instead of hanging.
  `Tools/net_load_test.py --clients 16 --slots 16 --ticks 900` (16 total
  human peers = host + 15 clients, within the 16 logical slot cap) reports identical trace hashes,
  computed AND observed payload budget validation (<=1200 B bundle payload, <=1212 B UDP packet, 48
  B/player/tick), whole-process host CPU ms/tick (approximation), and host UDP input-lane tx/rx bytes
  plus observed maxima from the structured `net_metrics` log; missing/zero metrics fail the run.
  Results are recorded in `.context/NET-LOAD-RESULTS.md`.
- `Tools/net_lockstep_test.py --dedicated-host` launches the dedicated host and ordinary `-net-join`
  clients (`--record-replay <path>` records the host input log and verifies `-headless -net-replay`);
  `scripts/build.ps1 -RunTests` runs `-netselftest --fuzz --manifest --modsync --security`, a short
  `net_fuzz.py` smoke, a direct lockstep smoke, a secure (`--secure`) lockstep smoke, a
  dedicated-host + record/replay smoke, lobby smoke (`--timeout 240`) and the Phase 8
  `Tools/net_modsync_test.py` smoke (`--timeout 300`). Linux CI and the release smoke run
  `-netselftest --fuzz --manifest --modsync --security`.

## 14. Phase 8 mod/script manifest & verified sync

Phase 8 adds a deterministic SHA-256 content manifest over active data modules and an explicit opt-in,
host-initiated, verified TCP mod sync for non-official modules. No wire bytes change for existing
handshake/StartConfig/discovery layouts; only the 32-byte digest contents are now real. All sync
strings/paths/bounds are untrusted input and fail closed (DR-SEC-1).

### 14.1 Manifest format, canonicalization and cache

- Vendored implementation: `external/sources/sha256/` (public-domain/0BSD `amosnier/sha-2`, pinned
  commit `565f65009bdd98267361b17d50cddd7c9beb3e6c`; provenance/license in its `README.md`,
  `Licences/sha-256.txt`). Wrapped by `RTE::Sha256` (`Source/System/Sha256.{h,cpp}`) and selected by
  `--manifest`/`--modsync` (both always enabled by default in `-netselftest`; flags accepted);
  FIPS 180-4 vectors are verified. No platform crypto and no custom crypto beyond this vetted standard
  implementation (Monocypher is Phase 9 and separate). Cache format version `c_ManifestVersion = 1`.
- **Active modules** (`Source/System/ModManifest.*`): loaded official Data modules (`Data/<name>.rte`)
  plus enabled non-official modules (`Mods/<name>.rte`) that are loaded in `PresetMan` or present on
  disk and not disabled in `SettingsMan` (`IsModDisabled`). Generated userdata/save modules
  (`UserScenes.rte`, `UserSavedGames.rte`, `UserSavesConquest.rte`, any module flagged `IsUserdata()` /
  `IsModuleUserdata()`) are excluded. Module directories are enumerated by exact module name sorted
  byte-wise; official and user kinds are distinct.
- **Files**: recursive regular files under each module directory, sorted by canonical module-relative
  path (UTF-8 byte order), using generic `/` separators (no leading slash, backslashes normalized).
  Symlinks/reparse points are never followed or recorded. Volatile files are excluded: any path
  component starting with `.` (hidden dirs/files including `.DS_Store`, `.git`, `.staging`),
  `Thumbs.db`, `desktop.ini`, `!NEW`, and filenames ending `.log` (case-insensitive). Files without
  such exclusions are included in full (no `asset_manifest.txt` reuse). Limits: 64-byte module name,
  512-byte manifest relative path, 32 path components, 65536 files per module, 256 modules; exceeding
  a limit fails the manifest computation (never truncates silently). Sync offers only include user
  module files that additionally satisfy the tighter transfer caps (<=240-byte path, <=16 components).
- **Module digest** (`ComputeModuleDigest`): SHA-256 over:
  `"CCCMOD\0" || u32 manifestVersion || u8 kind (0 official, 1 user) || str16 moduleName ||
  u32 fileCount || repeated fileCount times { str16 relativePath || u64 length LE || bytes[32] fileSHA256 }`,
  where `str16` here is `u16 byte length LE + UTF-8 bytes`, file order is the sorted path order.
- **Overall manifest digest** (`ComputeManifestDigest`): SHA-256 over:
  `"CCCMAN\0" || u32 manifestVersion || u32 moduleCount || repeated moduleCount times
  { u8 kind || str16 moduleName || bytes[32] moduleDigest || u32 fileCount || u64 totalBytes LE }`,
  modules sorted by `(moduleName byte order, kind)`. Digests are 32 raw bytes; hex is diagnostics only.
- **Cache**: `Userdata/modmanifest.cache` (binary; magic `CCMC`, version, per-module kind/name/digest
  and per-file path/size/mtime/SHA-256). On load, cached hashes are reused only when the active module
  set and every file's path/size/mtime match the filesystem walk; any difference (or corrupt/missing
  cache, module add/remove/change, truncated/tampered/trailing bytes) recomputes affected modules.
  Writes are atomic (unique temp file + rename); concurrent processes tolerate rename/read races and
  fall back to the freshly computed manifest. Cache mtime itself is never hashed; cache invalidation
  metadata (file size/mtime) is not part of any digest. Digests depend only on module names/kinds,
  relative paths, sizes and file bytes (deterministic across Windows/Linux/Android). The cache is a
  local-trust optimization (a local attacker able to modify both `Mods/` and `Userdata/` already
  controls the local install); integrity is re-established against peer digests during sync.
  Force refresh: `MultiplayerMan::RefreshModManifest(true)`. Cache cap is 256 modules / 65536 files
  per module, aligned with `ModManifest::c_MaxModules`/`c_MaxFilesPerModule`.
- **Handshake/StartConfig/discovery wiring**: `HandshakeRequest.ModManifestDigest`,
  `AdmissionPolicy.ModManifestDigest`, `StartConfig.ModManifestDigest`, and
  `DiscoveryResponse.ModManifestDigest` all carry the local overall digest computed after data modules
  load (`MultiplayerMan` ensures it on Start/join; pre-flight scans use the cache). Replay paths do not
  require a live manifest.
- **Mismatch status/diff**: host admission compares digests at handshake. Without sync
  (`AllowModSync=false`) the host sends `HandshakeReject(ModMismatch)` with detail
  `handshake rejected: ModMismatch` (no host digest detail before authentication); the client maps this to
  `LobbyFailureReason::ModMismatch` and records a bounded mismatch summary from its local digest (`LobbySnapshot.ModMismatchDetail`,
  `ModMismatchCount`, `LocalManifestDigest`; host records per-peer mismatch lines on its lobby snapshot).
  Module/file-level `Diff(local, remote)` produces added/removed/changed/resized summaries for UI
  (`Format()` bounded; never includes file contents).

### 14.2 Manifest summary messages (`0x0501`, `0x0502`)

All Phase 8 payloads start with `[u32 magic][u16 protocolVersion]` (`CCNP`, version 2), use fixed-width
LE fields, validate exact payload consumption, and reject invalid module names/relative paths using
`ModSync` validation rules (single-component `.rte` module names <=64 bytes; relative paths <=240
bytes/16 components; no absolute/drive/UNC/`..`/control/Windows-invalid/reserved components).

- `ModManifestRequest` (`0x0501`, 11 bytes): `[magic][version][u32 requestId][u8 flags=0]`.
- `ModManifestResponse` (`0x0502`): `[magic][version][u32 requestId][u32 manifestVersion=1][u8 flags]
  [32 overallDigest][u8 moduleCount]` then `moduleCount` entries
  `[u8 kind (0 official, 1 user)][str16 name <=64][32 moduleDigest][u32 fileCount][u64 totalBytes]`.
  `flags` bit0 = truncated (more than 32 modules; only allowed when moduleCount==32); only bit0 allowed.
  Module names unique case-insensitively; `manifestVersion` must be 1; fileCount <= 65536; totalBytes <=
  4 GiB (`c_MaxManifestSummaryFilesPerModule` / `c_MaxManifestSummaryBytesPerModule`, matching the
  manifest scan limits and never the tighter sync-offer caps); payload <= 65536 bytes. Manifest
  summaries describe full active modules (including large stock official modules) and are not limited
  by sync transfer caps; only offered user modules are checked against the offer caps in 14.3.

### 14.3 Sync negotiation and consent (`0x0503`-`0x0506`, `0x050B`, `0x050C`)

Host sync is opt-in per session: `-net-sync-mods` CLI, `LobbyHostConfig.AllowModSync`, or
`MultiplayerMan::SetModSyncEnabled(true)`. With it enabled and a mismatched handshake, the host keeps
the TCP connection in `Handshaking` (`NetConnection::IsModSyncPending()`; policy
`AdmissionPolicy.AllowModSync=true`) instead of rejecting immediately; the peer is never added to the
lobby roster until/unless a later matching handshake succeeds. The pending window extends the
handshake timeout to 300 s with a 30 s inactivity timeout (`c_ModSyncIdleTimeoutMs`); truthy sync
frames extend the window and reset the idle timer. Once the consent UI is actionable (client:
`OfferPending` with every offered module's preview complete; host: offer previews sent and awaiting
the client decision), the 30 s idle window is replaced by a 300 s consent/decision window
(`c_ModSyncConsentTimeoutMs`) with the pending handshake extended 5 s beyond it, so a user can read
the preview list before Accept/Decline; an abandoned decision still fails with
`ModSyncError(Timeout)` ("mod sync consent timeout"). Handshakes without an active offer/preview
still time out at the 30 s idle window.

1. Host sends `ModManifestRequest(requestId=1)` to the client.
2. Client responds `ModManifestResponse` with its summary (and records host mismatch state).
3. Host diffs its active manifest against the client summary. Only host **user** modules (never
   official Data) that the client lacks or has with a different digest are offered. Official module
   differences or extra client-only user modules cannot be repaired by host sync and are rejected
   BEFORE any offer/install with `ModSyncError(NoSyncableModules)` (pre-reject avoids installing then
   failing the post-sync digest; truncated >32-module summaries still rely on the post-sync digest
   check for the unlisted remainder). Limits (16 modules, 4096 files, 256 MiB total, 64 MiB/file) are
   enforced; exceeding them yields `ModSyncError(LimitsExceeded)` and the pending connection closes
   (fail closed; a manifest summary never fails the whole response because of a large non-syncable
   file, while an offered module exceeding the sync file cap yields `LimitsExceeded`). Host
   manifest-response encode/send failures are logged and never silently ignored
   (`manifest_response_error` with stage encode/send); the client distinguishes `failed to encode
   ManifestResponse` from `failed to send ManifestResponse`. The host sends its own `ModManifestResponse`
   (requestId 0) for client diff UI, then `ModSyncOffer`:
   `[magic][version][u32 sessionId!=0][u32 offerId!=0][32 hostDigest][32 clientDigest][u32 totalFiles]
   [u64 totalBytes][u8 moduleCount 1..16]` then per module `[u8 kind=1 (user)][str16 name]
   [32 moduleDigest][u32 fileCount][u64 totalBytes][u8 flags (bit0 overwriteNeeded)]`. `totalFiles` and
   `totalBytes` must equal the sums; module names unique case-insensitively (Windows/Android FS
   safety); `overwriteNeeded` means the client manifest had the same-named user module with a
   different digest. After the offer and independent of Accept, the host pumps one bounded pre-consent
   `ModSyncModuleFiles` preview per offered module per poll (`StartIndex=0`, up to 16 entries, actual
   `TotalCount`, encoded payload <= 2048 bytes; host reduces entry count if long paths exceed the
   payload cap and the client shows a truncation indicator when rows < TotalCount) so the consent UI
   can show file paths/sizes before consent; preview messages carry no file contents and do not start
   transfer. Preview bursts fit the bounded inbound queue: `16 modules * 2048 bytes = 32 KiB` plus
   the offer/manifest summary stays below `c_MaxInboundQueuedBytes` (64 KiB). The client tracks
   per-module `PreviewReceived`/`PreviewComplete`; `AcceptModSync` (and the accept send path) rejects
   until every offered module's preview is complete, and `MultiplayerMenuGUI` disables the
   Accept/Overwrite buttons and shows `Loading file list...` until `ModSyncSnapshot.PreviewComplete`.
   `PreviewTruncated` is true only when received preview rows are fewer than `FileCount` (never for a
   zero-row/unreceived preview). Late previews arriving after Accept/Install are ignored safely.
   Manifest failures (host or client) fail closed and never substitute a zero digest: client offers
   are blocked, host `BuildHostRosterAndConfig` fails visibly instead of encoding a zero-digest
   StartConfig, discovery responses are skipped when the local manifest is unavailable, host
   completion compares fail closed, and admission forces a reject; mods are not enabled/persisted.
   Stray mod-sync frames outside a pending sync are ignored/rate-limited and never remove an
   established/lobby peer; pending-sync control frames use `ModSyncControlLimiter` and must reference
   the pending session id. Client `HandleClientSyncError` ignores errors whose session id differs
   from the active non-zero session.
4. Client (UI prompt `MultiplayerMenuGUI`, or headless role) explicitly decides. Client re-checks its
   local target `Mods/<module>`: a symlink/reparse target is rejected (`ModSyncError(BadPath)`); an
   existing target with a case-insensitive name collision is rejected; an existing differing target
   forces local overwrite-needed even if the host flag was false, and an identical existing target
   clears it. Accepted modules mask uses bit i for offer module i; overwrite-needed accepted modules
   also require an explicit `ModSyncOverwriteConsent(sessionId, moduleName, allow=1)` frame per module
   (`MultiplayerMan::AcceptModSync(true)` or `SetModSyncModuleDecision`). When the host flagged
   overwrite-needed but the client resolved an identical target (no overwrite needed), the client
   sends an explicit `allow=1` acknowledgement for that module too (N1) so the host never waits for a
   consent frame that would not arrive. If nothing is accepted the client sends `ModSyncDecline(sessionId,
   reason<=128)` and writes no files (`MultiplayerMan::DeclineModSync()`).
   - `ModSyncAccept` (`0x0505`, 14 bytes): `[magic][version][u32 sessionId!=0][u32 acceptedMask!=0]`;
     bits `>=16` rejected.
   - `ModSyncDecline` (`0x0506`): `[magic][version][u32 sessionId!=0][str16 reason<=128]`.
   - `ModSyncOverwriteConsent` (`0x050C`): `[magic][version][u32 sessionId!=0][str16 moduleName<=64]
     [u8 allow (0=decline, 1=allow)]`. Host accepts consent only for an offered+accepted module and only
     once (duplicates ignored); allow=0 drops that module from the accepted set. If no accepted module
     remains after consent decisions the host sends `ModSyncError(Declined)`.
   - `ModSyncError` (`0x050B`, either direction): `[magic][version][u32 sessionId][u8 code (0..16)]
     [str16 detail<=128]`; codes: 0 None, 1 NoSyncableModules, 2 LimitsExceeded, 3 BadRequest, 4 BadPath,
     5 NotOffered, 6 ConsentRequired, 7 SessionMismatch, 8 FileHashMismatch, 9 ChunkHashMismatch,
     10 SizeMismatch, 11 InstallFailed, 12 DigestMismatch, 13 Timeout, 14 Cancelled, 15 Declined,
     16 InternalError. Receiving an error closes the pending sync (staging cleaned).
5. After `ModSyncAccept` and all required consents resolve, host sends each accepted module's file list
   in one or more `ModSyncModuleFiles` (`0x0504`): `[magic][version][u32 sessionId!=0]
   [str16 moduleName<=64][u32 startIndex][u32 totalCount (1..4096)][u8 flags (bit0 preview)]
   [u32 count (1..16)]` then `count` entries `[str16 path<=240][u64 size <=64 MiB][32 fileSHA256]`.
   `startIndex + count <= totalCount`; `totalCount` equals the offered module's fileCount; per-message
   paths unique case-insensitively; chunks arrive in order (`startIndex` must equal the client's
   received count). Every `ModSyncModuleFiles` frame's encoded payload is <= 2048 bytes
   (`c_MaxSyncModuleFilesPayloadBytes`); the host reduces the entry count if long paths exceed the
   cap. The host paces file-list frames to at most one per `c_ModSyncFileListIntervalMs` (100 ms) per
   peer so a slow client's bounded 64 KiB inbound queue cannot overflow during list transfer. The
   client enforces total file-count limits, cross-message case-insensitive duplicate rejection, and
   file/directory prefix conflicts. Pre-consent preview messages set `flags` bit0, `startIndex=0`,
   `count<=16`, payload <=2048 bytes, are sent independently of Accept, complete per-module preview
   state, and are ignored safely when arriving after Accept/Install.

### 14.4 Chunk transfer and verification (`0x0507`-`0x0509`, `0x050E`)

- `ModSyncChunkRequest` (`0x0507`): `[magic][version][u32 sessionId!=0][str16 moduleName][str16 path]
  [u64 offset][u32 length]`; length 1..16384; `offset + length <= 64 MiB` (checked again against the
  actual offered file size). Client requests sequentially from offset 0, one chunk in flight; retries
  the identical request every 500 ms while waiting (never writes out of range). Duplicate retries are
  safe: the host caches the last chunk response keyed by (session, module, path, offset, length) and
  returns identical bytes/hash for a repeat request; the client's duplicate check (session/module/
  path/offset/length/hash identity) runs BEFORE the Transferring gate so an identical already-applied
  duplicate chunk is ignored in `Transferring`, `Installing`, and `CompletedRestartRequired` (a
  retried final-chunk duplicate can arrive after `CompleteClientSync`), while a mismatched
  hash/offset/bytes or a non-matching chunk is still rejected (hash-verified duplicate bytes; a
  tampered duplicate hash fails closed).
- Host validates module/path against its offered+accepted+consented file list (never reads `Data/`),
  enforces a per-peer ChunkRequest bucket (burst 64, refill 128/s), reads a bounded chunk from
  `Mods/<module>/<path>` rejecting symlinks/reparse components/out-of-range/large files, and replies
  `ModSyncChunk` (`0x0508`): `[magic][version][u32 sessionId!=0][str16 moduleName][str16 path]
  [u64 offset][u32 length 1..16384][length bytes][32 chunkSHA256]`.
- Client rejects unexpected session/path/offset/length (`SizeMismatch`), verifies the per-chunk
  SHA-256 before writing into `Mods/.staging/<sessionHex>/<module>/<path>` (sequential append under a
  safely created, non-symlink directory tree), then on the final chunk verifies the complete file size
  and SHA-256 (`FileHashMismatch` on mismatch). Zero-byte files are declared and staged as concrete
  empty files (created during `PrepareFile`, verified size 0 + empty SHA-256 by `FinishFile` and
  included in the module digest/install). Only after per-file verification does the client send
  `ModSyncFileComplete` (`0x0509`): `[magic][version][u32 sessionId!=0][str16 moduleName][str16 path]
  [32 fileSHA256]` (host checks it equals its offered file hash and ignores duplicate completions;
  progress is counted as verified files/bytes). Host emits `ModSyncProgress` (`0x050E`):
  `[magic][version][u32 sessionId!=0][u32 filesVerified][u32 filesTotal][u64 bytesVerified]
  [u64 bytesTotal]` with `verified <= total` and totals within limits.
- `ClientStaging::Begin` always starts from a fresh empty session directory (stale non-empty session
  dirs are removed safely; symlinks/reparse fail closed); the host seeds session ids uniquely per
  process; startup/reset `SweepStaleStaging` is bounded and age-gated: only plain directories under
  `Mods/.staging` whose `last_write_time` is older than `c_StaleStagingAgeSeconds` (3600 s) are
  removed, the caller's active session id directory is always skipped, stat/enumeration errors are
  skipped (fail closed preserve), and recent directories from another running game process are
  never deleted.
- After all files of a module verify, the client re-scans the staged module directory and verifies it
  contains exactly the expected file set/sizes/hashes AND directory set (fail closed on symlinks/
  reparse points, extra or missing files, unexpected empty/extra directories, or non-canonical
  paths), rebuilds the canonical module digest and compares it with the offered module digest
  (`DigestMismatch` on mismatch). Only then does it install atomically into `Mods/<module>`
  (`ClientStaging::FinalizeModule`): a target must be a plain directory or regular file (symlinks/
  reparse/other types fail closed); if the target is an identical-content directory it is left and
  reported `OkSameContent`; if differing and overwrite consent was not granted it returns
  `RequiresOverwriteConsent` without touching the target; with consent the old directory OR regular
  file is renamed to a backup OUTSIDE the staging cleanup root
  (`Mods/.backup/<sessionHex>/<module>.backup`), the staged directory renamed into place, and the
  backup removed on success (directory trees via safe recursive removal, regular-file backups via
  `fs::remove`, no residue). If install fails the backup is restored; if restore itself fails the
  backup is retained (never deleted by session cleanup) and its path is surfaced in the error.
  Official `Data/` is never a target (module names equal to official modules and paths outside
  `Mods/` are rejected; module names colliding case-insensitively are rejected in manifest
  summaries, offers, client accept, staging and target install). Path validation rejects
  hidden/volatile components consistent with manifest exclusions, reserved names (`CON`, `PRN`,
  `AUX`, `NUL`, `CONIN$`, `CONOUT$`, `COM0-9`, `LPT0-9`), C1 controls, backslashes and non-portable
  names. Case-insensitive child checks fail closed on parent stat/permission errors and when the
  4096-entry enumeration cap is reached before the directory ends (missing parent has no children).
  Declines/errors/failures remove the session staging directory (bounded, refusing
  symlinks/reparse) and leave prior target content untouched; staging is under `Mods/.staging/` and
  excluded from manifests. Module/module root/Mods entries use shared `IsSymlinkOrReparse` (symlink
  status + Windows `FILE_ATTRIBUTE_REPARSE_POINT`) and enumeration errors fail closed (never follow
  junctions; only explicit missing-module races are skipped).
- Memory/bounds: each frame is bounded by the 64 KiB control cap; chunk bytes <= 16 KiB; at most one
  in-flight chunk per client; host reads only requested bounded chunks; no unbounded allocation.

### 14.5 Completion and reload fallback (`0x050A`, `0x050D`)

- After all accepted modules are verified and installed, the client removes staging, temporarily
  enables each synced module in memory (`SettingsMan::EnableMod`, case-insensitive module map),
  recomputes its manifest (cache reuses unchanged official modules), and validates that every
  installed module is present with its offered digest and that the overall digest equals the host
  offer digest. Only after validation does it persist `UpdateSettingsFile()` and send `ModSyncComplete`
  (`0x050A`): `[magic][version][u32 sessionId!=0][u8 result (0 ok, 1 failed)][32 newManifestDigest]
  [str16 detail<=128]`. On manifest refresh/validation failure the prior disabled-map entries are
  restored (nothing newly enabled/persisted) and the failure detail states clearly that the installed
  files remain under `Mods/` (restart/cleanup required).
- Host recomputes/compares its manifest digest: mismatch yields `ModSyncError(DigestMismatch)`; a
  matching digest yields `ModSyncResult` (`0x050D`): `[magic][version][u32 sessionId!=0][u8 result
  (0 RestartRequired, 1 Failed)][32 hostDigest][str16 detail<=128]` with detail
  `"mods installed; restart and rejoin"`, then the host requests disconnect and keeps the connection
  in `Closing` until pending result/disconnect bytes flush (bounded by the closing timeout) without
  admitting the slot (never an unconditional immediate close that could drop the result frame).
  **Reload fallback**: in-process `PresetMan::LoadAllDataModules()` while in the lobby is
  intentionally not attempted in Phase 8 (not verified safe with live menu/UI pointers); the client
  shows `"Mods installed; restart and rejoin"` and the host keeps its lobby/slot policy. The client
  marks the sync state `CompletedRestartRequired` (`RestartRequired=true`) after the verified install;
  if the host result frame is lost the client still transitions to that state after a bounded 15 s
  wait, and a connection close while `Installing` with installed modules resolves as
  `CompletedRestartRequired` (not generic Failed). Client `ModSyncState` values: Idle,
  WaitingForOffer, OfferPending, Transferring, Installing, CompletedRestartRequired, Declined, Failed.
- If the client's post-install digest still differs (e.g. extra mods/official data mismatch not caught
  by the pre-offer check), the host rejects with `DigestMismatch`; nothing is admitted. Module-level
  vs file-level diff: the wire summary carries module digests/counts/bytes; `Diff(uint32)` reports
  module-level additions/removals/changes and computes file-level details only when full manifests
  are available locally (summary-only remote modules report module-level changes).
- UI: `MultiplayerMenuGUI` Room screen shows per-peer mismatch summary/diff (also in the Error state)
  and, for a client offer, a touch/mouse-operable overlay (module list with file counts/sizes/overwrite
  tags plus bounded pre-consent file path/size preview lines with truncation indicator; while the
  preview list is loading it shows `Loading file list...` and disables Accept/Overwrite; Accept/Decline,
  an explicit Overwrite toggle reset on every new offer/screen transition, progress counters, error and
  restart/rejoin result; Back/Esc/Leave declines an offer and cleans staging). HostSetup has an
  `AllowModSync` touch/mouse toggle (`ButtonAllowModSync` + explanation label in
  `MultiplayerMenuGUI.ini`, copied into `LobbyHostConfig.AllowModSync`; equivalent to `-net-sync-mods`).
  Host UI shows sync status/outcome in the room status/info labels. No transport headers are included
  by the menu.
- Headless/test tooling: `-net-modsync-test <role>` (validated early against allowed roles: `host`,
  `host-nosync`, `client-expect-mismatch`, `client-expect-manifest-fail`, `client-decline`,
  `client-accept`, `client-accept-overwrite`, `client-decline-overwrite`) is driven by
  `Tools/net_modsync_test.py` using isolated per-side working directories (Data junction/symlink +
  separate `Mods/`/`Userdata/`), temp settings, loopback only, and verifies Data tree hash unchanged
  (or explicitly prints SKIP with `--skip-data-hash`); host/client pass lines include equal manifest
  digests; the synced host module includes a zero-byte file. `-net-sync-mods` requires host mode
  (`-net-host`/`-host`) and fails early otherwise; manifest-failure role verifies a local manifest
  error fails visibly before a zero-digest handshake. `--manifest` and `--modsync` flags are accepted
  for forward compatibility but both self-test groups are always enabled by default in `-netselftest`
  (selective disable is not implemented; documented always-on). `-netselftest --manifest --modsync`
  covers SHA-256 FIPS vectors, canonical manifest ordering/digest stability/one-byte change, volatile
  exclusions, diff summary, manifest summary scale/limits (stock Base.rte 4418 files/183,550,055 bytes
  and max 65536/4 GiB accepted; >limits/version/flags/case-duplicate rejected), all Phase 8 message
  codecs (round-trip/truncation/trailing/bounds/unknown codes), path/module validation rejects
  (`../x`, `C:\x`, `/abs`, `//server`, `a/../../b`, `a//b`, `.`, hidden/volatile, C1 controls,
  reserved names incl. CONIN$/COM0/LPT0, trailing dot/space, control/invalid chars, too long/deep,
  case collisions), chunk range/hash validation, cache round-trip/corrupt/truncated/trailing
  rejection, and real filesystem staging/install vectors (official-target refusal,
  traversal/oversize/duplicate paths, wrong chunk hash, non-sequential offsets, truncated file,
  zero-byte file, stale staging cleanup, extra staged file rejection, unexpected empty/extra staged
  directory rejection, age-gated stale-staging sweep preserving recent and active-session directories,
  regular-file target overwrite with clean file-backup removal, missing-parent case-insensitive child
  check, 4096-entry scan-cap fail-closed child check, chunk duplicate identity helper vectors,
  file/module digest mismatch, overwrite consent
  requirement/refusal/acceptance, backup outside staging, same-content install, host chunk read
  rejects, cleanup; Phase 8 wire cap vectors cover 16-entry list/preview caps and the 2048-byte
  `ModSyncModuleFiles` payload cap plus the preview burst queue-bound check). Mod-sync loopback
  scenarios also assert the client reports a non-empty pre-consent preview list before Accept.
- Planned PC<->Android sync verification: Android uses the same Meson/CMake-built code; the Android
  on-device checklist is to install a debug APK, place a test mod in the app `Mods/` on a desktop host
  sharing a LAN, join from Android, accept the offer, confirm `Mods/<module>` under app storage, equal
  manifest digest, unchanged Data, and restart/rejoin. This cannot be executed in the Windows-only
  Phase 8 local session and is recorded as pending manual/device evidence.

## 15. Change control (Phase 8 addendum)

- Phase 8 fills the previously reserved `0x0500-0x05FF` range (`0x0501-0x050E`); `0x0500`,
  `0x050F-0x05FF` and `0x0800-0xFFFF` remain rejected. Reserved ranges are filled only by updating this
  document and the Phase cards; unknown IDs remain rejected until assigned.
- The 32-byte mod manifest digest field widened in meaning only (zero placeholder -> SHA-256 active
  manifest digest); layout/position unchanged, existing handshake/StartConfig/discovery codecs keep
  working for arbitrary 32-byte digests. Phase 4-7 payload layouts are unchanged; Phase 8 additions are
  additive. Phase 9 bumps the protocol version to 2.

## 16. Phase 9 tournament transport security and NAT convenience

Phase 9 bumps the protocol to version **2**: all Phase 4-8 plaintext handshakes, control payloads,
lobby/chat/mod-sync layouts and UDP input bundles are unchanged when the host does not require
encryption/password, but version 2 clients always send `HandshakeCapabilities` before
`HandshakeRequest` and secure handshakes bind the new transcript. Same-build peers are required: a v1
client (protocol version 1 in `HandshakeRequest`) is rejected by a v2 host with `VersionMismatch`,
while a v1 host fails fast on the unknown v2 `HandshakeCapabilities` message (`ProtocolError`) —
neither path silently downgrades. Secure mode is a host policy
(`RequireEncryption` and/or a non-empty password); no plaintext password and no custom crypto are on the
wire. Vendored library: Monocypher 4.0.2 (`external/sources/monocypher/`, BSD-2-Clause OR CC0-1.0; thin
wrapper `Source/System/NetCrypto.*`; single-TU `monocypher_impl.cpp`). Suite 1 = X25519 + BLAKE2b
(KDF/keyed MAC) + XChaCha20-Poly1305 AEAD + Argon2id password derivation.

### 16.1 Modes, labels and capability negotiation

- Host secure mode is active when `RequireEncryption` is set or the host password is non-empty. In
  secure mode both TCP control (AEAD) and UDP input (token-bound MAC) are protected. Plaintext sessions
  remain the default when neither is set and are visibly labeled `UNENCRYPTED` in the room UI, overlay
  and structured logs (`event=security encrypted=0|1 login=none|challenge host_auth=none|password|unauthenticated`).
- Configured policy vs active session facts are distinct: `PasswordRequired`/`EncryptionRequired` are
  host/offer configuration; `Encrypted`/`PasswordAuthenticated` only become true after a peer/self
  completes the secure handshake. Before any client authenticates the host lobby shows the secure
  handshake as pending/configured, not as an active encrypted session.
- Host authentication model: in **password mode** the host authenticates to the client because
  `PasswordKey` is mixed into session keys/HostConfirm (see 16.2); clients show `ENCRYPTED + PASSWORD`.
  In **encryption-only mode** (`RequireEncryption` without a password) there is no shared secret, so
  the host is **not authenticated** (a MITM with its own ephemeral keys can complete the exchange);
  clients show `ENCRYPTED (unauthenticated host)` and the log carries `host_auth=unauthenticated`.
  Confidentiality/integrity against passive observers and tampering remains, but not host authenticity.
- Client -> host `HandshakeCapabilities` (`0x0104`, 12 bytes): `[u32 magic][u16 version][u16 flags]
  [u16 cryptoSuite][u16 reserved]`. Flags: bit0 `AEAD control`, bit1 `password challenge`, bit2 `UDP
  MAC`. `MultiplayerMan` clients always send it before `HandshakeRequest`. `cryptoSuite` must be 1 and
  reserved must be 0; unknown bits/suite reject as malformed.
- If the host requires security and the peer sent no capabilities (a plaintext/legacy client):
  `RequireEncryption` -> `HandshakeReject(EncryptionRequired)`; password-only host ->
  `HandshakeReject(PasswordRequired)`. If capabilities were received but lack AEAD+UDP-MAC
  capability or suite 1, the host returns `HandshakeReject(EncryptionRequired)` ("required crypto
  capability missing") for both `RequireEncryption` and password-only hosts.
- `HandshakeSecurityOffer` (`0x0105`, host -> client, 94 bytes): `[u32 magic][u16 version][u16 flags]
  [u16 cryptoSuite][u16 reserved][u8 assignedSlot][u8 reserved2][u32 sessionToken][u16 udpPort]
  [u16 reserved3][u64 hostNonce][32 challenge][32 hostEphemeralPublicKey]`. Offer flags: bit0
  `EncryptionRequired`, bit1 `PasswordProtected`. Challenge is 32 CSPRNG bytes per connection; the
  server ephemeral key pair is generated per connection.
- `HandshakeAuth` (`0x0106`, client -> host, 80 bytes): `[u32 magic][u16 version][u16 flags][u64
  clientNonce][32 clientEphemeralPublicKey][32 authProof]`. Flags: bit0 password provided, bit1 key
  exchange (must be set). `clientNonce` must equal the `HandshakeRequest` nonce. The client sends a
  password proof only when the host offer requests password authentication (a configured password alone
  does not cause an unsolicited proof).
- `HandshakeKeyConfirm` (`0x0107`, client -> host, 42 bytes): `[u32 magic][u16 version][32
  clientConfirm][u32 reserved=0]`.
- `HandshakeSecurityAccept` (`0x0108`, host -> client, 40 bytes): `[u32 magic][u16 version][u16
  cryptoSuite][32 hostConfirm]`.
- Secure handshake remains in `Handshaking` until keys are confirmed; `HandshakeResponse` is not sent in
  secure mode (slot/token/udpPort/hostNonce come from the offer). Plaintext mode keeps the Phase 4
  `HandshakeResponse` flow unchanged.
- Downgrade protection: once a client has processed a `HandshakeSecurityOffer`, derived keys or sent a
  password proof, or when it was configured with a join password (expecting security), a plaintext
  `HandshakeResponse` is rejected (`HandshakeReject(EncryptionRequired)` / local reject); only clients
  with no security expectation may accept a plaintext response. A client configured with a join
  password also rejects a security offer that does not request password authentication (no flag
  stripping to unauthenticated encryption-only mode). `m_SecureSession`/negotiated suite are set only
  after the confirmed `HandshakeSecurityAccept`/`HandshakeKeyConfirm`.
- Nonces/tokens are CSPRNG-derived non-zero values (`NetCrypto::RandomBytes`): host/client nonces,
  session tokens, host challenge, ephemeral keys and mod-sync session/offer ids (no monotonic counter
  nonces).

### 16.2 Challenge-response and key exchange (no password on the wire)

1. Client sends `HandshakeCapabilities` then `HandshakeRequest` (unchanged layout).
2. Host validates admission (Phase 4/5/6/8 rules) and, in secure mode, sends `HandshakeSecurityOffer`
   with a 32-byte CSPRNG challenge and ephemeral X25519 public key. The password is never transmitted.
3. Client generates an ephemeral X25519 key pair and computes the auth proof only when the offer
   requests a password and a local password is present:
   - `PasswordKey = Argon2id(password, salt = challenge[0..15], nb_blocks=4096 (4 MiB), passes=3,
     lanes=1, out=32)` (Argon2id; password 1..64 bytes unified with UI/env cap; empty password sends no
     proof).
   - `AuthProof = BLAKE2b_keyed(out=32, key=PasswordKey, msg = "CCNP9PW1" || AuthContext || challenge)`
     where `AuthContext = "CCNP9AUT" || magic(u32) || version(u16) || suite(u16) || clientNonce(u64) ||
     hostNonce(u64) || slot(u8) || sessionToken(u32) || challenge(32) || offerFlags(u16) ||
     capabilitiesFlags(u16) || clientEphemeralPublicKey(32) || hostEphemeralPublicKey(32) ||
     udpPort(u16) || str16(playerName) || str16(activityName) || str16(scenarioName)` (N4: `udpPort`
     is the offer's UDP port; the three strings are the `HandshakeRequest` identity fields; the host
     uses the request it received and the offer it sent, the client uses the request it sent and the
     offer it received). Binding both ephemeral public keys, the offer/capability flags, the offer
     UDP port and the request identity means substituting a key, port or player/activity/scenario
     name while forwarding the proof invalidates it (H1/N4); host verifies the proof against the key
     it received. The client normalizes the request identity fields (control-character stripping and
     byte caps identical to `NetWriter::WriteString`) before encoding and storing them, so both sides
     build identical transcript bytes even when local input contains control characters (N4 residual).
   - Intermediate password keys/work buffers are zeroized.
4. Host rate-limits `HandshakeAuth` attempts with a per-IP token bucket (burst 16, refill 4/s) and a
   global bucket (burst 64, refill 16/s). The per-IP bucket is evaluated first and a per-IP failure
   returns without charging the global bucket (N1), so one flooding address cannot starve other
   peers; the global bucket is charged only when the per-IP attempt succeeds. Excess attempts fail
   closed with `AuthFailed` ("authentication rate limited") and `State::RateLimited`. Concurrent
   pending handshakes are capped per source IP (8 pending/unestablished peers for every host,
   plaintext or secure; established peers never count) and globally for secure hosts (16 pending);
   over-quota connections are closed at accept without a slot assignment (N2). The per-IP pending
   quota of 8 leaves headroom for all loopback clients in the 8-peer load smoke (127.0.0.1).
   The per-IP cap blocks single-IP pending exhaustion; a distributed multi-IP flood of unauthenticated
   TCP connections remains an inherent residual bounded by the global caps (16 secure pending, 20
   tracked host peers, 4 plaintext pending mod-sync reservations) and the 5 s handshake timeout;
   clients retry closed connections until the connect deadline. Over-quota rejections are logged as
   `event=handshake_quota` coalesced to at most one line per source address per 5 s window.
   Host verifies the proof in constant time (`crypto_verify32`) against its in-memory password and the
   received client ephemeral key: missing proof flag -> `HandshakeReject(PasswordRequired)`; mismatch ->
   `HandshakeReject(AuthFailed)`. Only the outcome (challenge/none) is logged; no secret values are
   logged/persisted/put in argv.
5. Both sides compute `Shared = BLAKE2b-256(X25519(mySecret, peerPublic))` (all-zero low-order shared
   secrets rejected with `AuthFailed`), then in password mode mix the password key:
   `Bound = BLAKE2b_keyed(32, key=PasswordKey, msg = "CCNP9PSK" || Shared)`, otherwise `Bound = Shared`.
   Directional keys are derived with BLAKE2b keyed by `Bound`:
   - `KeyContext = "CCNP9KEY" || magic(u32) || version(u16) || suite(u16) || sessionToken(u32) ||
     slot(u8) || 0(u8) || clientNonce(u64) || hostNonce(u64) || challenge(32) ||
     clientEphemeralPublic(32) || hostEphemeralPublic(32) || udpPort(u16) || str16(playerName) ||
     str16(activityName) || str16(scenarioName)` (same N4 offer-port + request-identity tail as
     `AuthContext`; both sides build the identical byte string in the same field order).
   - control keys: `BLAKE2b_keyed(out=64, key=Bound, "CCNP9CTL" || KeyContext)` -> c2h key (32) +
     h2c key (32).
   - UDP MAC keys: `BLAKE2b_keyed(out=64, key=Bound, "CCNP9UDP" || KeyContext)` -> c2h MAC key +
     h2c MAC key.
   - Ephemeral X25519 secret keys are zeroized immediately after key derivation.
6. Confirmation: client sends `HandshakeKeyConfirm` with `BLAKE2b_keyed(32, key=c2hControlKey,
   "CCNP9CCF" || KeyContext)`; host verifies constant-time and answers `HandshakeSecurityAccept` with
   `BLAKE2b_keyed(32, key=h2cControlKey, "CCNP9HCF" || KeyContext)`. Client verifies constant-time.
   Host enters `Established` and enables AEAD immediately after queueing the plaintext accept frame;
   client enables AEAD after verifying the accept. Wrong confirmation tag -> `AuthFailed`.
   In password mode the host confirm key is derived from the PasswordKey-mixed session key, so a valid
   `HostConfirm` proves the host knows the password (host authentication / fake host fails `AuthFailed`).
   In encryption-only mode `HostConfirm` only proves possession of the X25519 shared secret (no host
   authentication; see 16.1).
7. Mod-sync fail-closed (H2): `AllowModSync` cannot be combined with secure host mode
   (`RequireEncryption` or a password). CLI, GUI and `MultiplayerMan` reject that configuration with a
   typed visible error; a secure host never enters a plaintext pending mod-sync reservation or emits
   manifest/offer/preview/file-list frames before key confirmation, and a security-configured client
   rejects plaintext mod-sync frames before the security handshake. Plaintext hosts keep Phase 8 mod
   sync behavior unchanged. Pre-auth `ModMismatch` rejects from secure hosts omit the host manifest
   digest detail (no admission oracle before authentication).

### 16.3 AEAD control framing

After keys are active, every TCP control frame (Ping/Pong/Disconnect, lobby/chat, match control, mod
sync, etc.) uses the existing 6-byte frame header with outer type `EncryptedFrame = 0x0001`:
`[u32 payloadLength][u16 type=0x0001]` where payload is `[u64 sequence LE][ciphertext][16-byte
Poly1305 tag]`. The plaintext encrypted by XChaCha20-Poly1305 is `[u16 innerType LE][inner payload]`
and the AEAD additional data is `KeyContext`. Nonce is 24 bytes = 16 zero bytes + 8-byte big-endian
sequence; each direction uses its own key and starts at sequence 1 (monotonic, no reuse, overflow
refuses to send). Inner type must be a known non-handshake message type (HandshakeReject excepted);
plaintext frames after keys are active are rejected as `ProtocolError`; `EncryptedFrame` before keys is
`ProtocolError`. TCP ordering gives a strict expected-sequence replay window (any sequence != expected
is rejected as `ProtocolError`); buffered ciphertext remains bounded by the existing 64 KiB frame and
69638-byte receive caps (encrypted overhead 26 bytes: 8 sequence + 2 inner type + 16 tag). Failed
decryption/tamper closes the connection with `ProtocolError` (best-effort encrypted `HandshakeReject` if
keys are still valid). Handshake messages remain plaintext until confirmation; no double encryption.

### 16.4 UDP token-bound MAC and anti-replay

In secure mode, input UDP datagrams use `InputPacketSecure = 0x0004` (plaintext `InputPacket = 0x0001`
is rejected by a secure peer). Payload layout (after the 12-byte UDP header):
`[u8 direction][u8 slot][u32 tick][32 mac][inner InputBundle payload]` (38 bytes overhead; max bundle
776 + 38 = 814 bytes, within the 1200-byte UDP payload cap / 1212-byte packet cap). Named layout
constants in `NetProtocol.h` tie `c_SecureUdpMacOffset` (6) to direction/slot/tick offsets. Direction:
0 = client->host, 1 = host->client. `slot` is the sender's assigned slot (host->client uses the peer's
assigned slot). `MAC = BLAKE2b_keyed(out=32, key=DirectionalUdpMacKey,
"CCNP9UM1" || magic(u32) || version(u16) || suite(u16) || sessionToken(u32) || direction(u8) ||
slot(u8) || tick(u32) || innerPayload)`. Receivers verify direction, slot, MAC in constant time before
decoding/applying the bundle, require `bundle.Tick == tick`, and enforce a 64-tick sliding anti-replay
window per connection: ticks newer than the highest accepted tick are accepted (bitmap shifted), unseen
ticks within 64 allowed, duplicates and ticks older than 64 rejected. Tick comparison uses uint32
serial-number arithmetic, so the window stays correct across uint32 wrap (2^32 ticks ~ 828 days at
60 Hz relative to other traffic; a peer cannot legitimately jump more than 2^31 ticks). Rejected
packets increment `BundlesRejected` and never crash/apply. Plaintext sessions keep the Phase 5 bundle
layout unchanged.

### 16.5 Structured logs, labels and secrets

Security events (`event=security`) log only side, slot, encrypted (0/1), login (none/challenge),
host_auth (none/password/unauthenticated) and suite; handshake rejection events log reason names;
`event=port_mapper` logs enabled/attempted/mapped/method/detail and ports. NetLog's existing
sensitive-key redaction (`password`/`secret`/`token`/`key`/`auth`/`chat` substrings) still replaces
values, except the fixed non-secret status field `host_auth` (`none|password|unauthenticated`), which
is logged verbatim (sanitized) so the security event is actionable (N3); any other `auth*` key stays
redacted. Lines are capped at 512 bytes, files are bounded/rotated (4 MiB + `.1`), and chat bodies are
never logged.
Passwords live only in memory: GUI text boxes are wiped with `GUITextPanel::WipeText()` (best-effort
volatile overwrite before clear), config/launch copies are wiped with `NetCrypto::WipeString`
(`crypto_wipe` then clear), `NetConnection` copies are wiped on reset/close/auth completion/timeouts,
ephemeral X25519 secrets and password keys/digests are wiped after use. Zeroization is best-effort in
C++: allocator/OS copies and immutable environment storage cannot be guaranteed erased.
The test password (`CCCP_NET_PASSWORD` / `CCCP_NET_CLIENT_PASSWORD`, max 64 bytes, rejected early if
over-long) is read only from environment for headless runs and never from argv. Password proof is
single-round Argon2id (4 MiB, 3 passes) + keyed BLAKE2b; an attacker who captures a proof can still
attempt offline guessing hardened by Argon2id (see security review; strong passwords recommended).
Auth attempts are rate-limited per IP (evaluated first) and globally; concurrent pending handshakes
are capped per source IP (8, plaintext and secure) and globally for secure hosts (16); plaintext
pending mod-sync reservations are capped at 4. The per-IP cap blocks single-IP exhaustion; distributed
multi-IP unauthenticated pending connections remain an inherent residual bounded by those global caps
and the 5 s handshake timeout (see 16.2).

### 16.6 Optional UPnP/NAT-PMP port mapper

`NetPortMapper` is best-effort and called only by the host when `SettingsMan::EnableUPnP()` is true
(default false; persisted in Settings.ini; Host Setup toggle). The whole `Start()` call is bounded by a
single wall-clock budget (`TimeoutMs`, clamped 50..10000 ms, default 1000 ms; host start uses 800 ms);
`Start()` first calls `Stop()` so any previous mapping (including partial NAT-PMP/UPnP mappings) is
released before reconfiguring. `Stop()` is bounded to <= ~300 ms and unmaps every protocol that was
mapped (including partial TCP-only/UDP-only mappings); NAT-PMP unmaps use the external port(s) the
gateway actually assigned (from the NAT-PMP response), not only the suggested port. UPnP HTTP
requests start their deadline before the blocking connect and clamp to a 5 ms floor so the overall
`Start()` budget is not overshot on short remaining budgets. Failures never block/fail hosting beyond
that bound and log guidance to forward TCP+UDP 47600 manually.
It maps both TCP and UDP at `HostUdpPort`/`HostTcpPort` (same numeric port):
- NAT-PMP (RFC 6886): UDP 5351 to the default gateway (Linux/Android via `/proc/net/route`; Windows
  gateway auto-discovery not implemented in this minimal version; tests/injection use `GatewayIPv4`),
  request `[0][opcode 1=UDP/2=TCP][reserved u16][internalPort u16 BE][suggestedExternalPort u16 BE]
  [lifetime u32 BE]`, response 16 bytes validated (version/opcode/size/result code/internal port);
  responses accepted only from the gateway IP **and** the NAT-PMP port; retries bounded, lifetime 0
  request on stop. PCP (RFC 6887) is not separately implemented (gap).
- UPnP IGDv1 (local gateway only; no SSRF): SSDP `M-SEARCH` to 239.255.255.250:1900 (or injected
  test address/port), response <= 2048 bytes with strict HTTP/1.x 200 status and LOCATION; responses
  accepted only from LAN-private source IPv4 (loopback only with the explicit test-only
  `AllowLoopbackTestEndpoints` override). The LOCATION host must equal the SSDP responder source IP and
  pass the endpoint policy (RFC1918 private; loopback only test override; public/link-local/multicast
  rejected); bounded HTTP GET of the description (<= 64 KiB, strict status), bounded tag parsing for
  WANIPConnection/WANPPPConnection `<serviceType>` + `<controlURL>`; `serviceType` is validated against
  a strict WAN URN token whitelist and CR/LF/XML metacharacters are rejected in URLs/headers/tags. The
  controlURL host must match the description/responder host and the allowed-endpoint policy (relative
  URLs resolved against LOCATION). SOAP `AddPortMapping` (TCP + UDP) and `DeletePortMapping` on stop
  use XML-escaped fields, numeric IPv4 local client only, bounded 8 KiB responses and strict HTTP
  status; `<errorCode>` fails. No hostname/DNS/HTTPS URLs accepted (numeric IPv4 http only). This is a
  local-network-only mapper, not a general HTTP/URL fetcher; no external service is contacted.
Mock loopback tests cover success/failure/malformed/timeout/disabled, partial mapping unmap, LOCATION
host mismatch rejection and parser metachar rejection.

### 16.7 Change control (Phase 9 addendum)

- Protocol version **2**: new IDs `0x0001` (`EncryptedFrame`), `0x0104-0x0108` (security handshake),
  UDP `0x0004` (`InputPacketSecure`); `HandshakeRejectReason` adds 11 `EncryptionRequired`. All Phase
  4-8 plaintext layouts are unchanged; clients always send `HandshakeCapabilities`; same-build
  required (a v1 client is rejected by a v2 host with `VersionMismatch`; a v1 host fails fast on the
  unknown v2 `HandshakeCapabilities` message as `ProtocolError`).
- Security tests: `-headless -netselftest --security` runs crypto vectors (X25519 RFC 7748, BLAKE2b,
  XChaCha20-Poly1305 draft-irtf-cfrg-xchacha A.3.1), wrong-key/wrong-AD/wrong-nonce/tamper AEAD
  negatives, challenge-response/key-binding/fake-host rejects (incl. tampered offer `udpPort` and
  tampered `HandshakeRequest` `PlayerName`, N4, and control-character request identity normalization),
  post-offer downgrade, modsync-before-security,
  per-IP-first auth rate limiting with two-IP isolation (N1), pending-handshake quota helper (N2),
  `HandshakeSecurityAccept` decoder validation, AEAD tamper/replay/plaintext-after-key, UDP MAC
  binding/anti-replay/in-window out-of-order, log redaction (incl. visible `host_auth=password`,
  N3) and mock NAT-PMP/UPnP servers. `Tools/net_lockstep_test.py --secure` runs the loopback secure
  lockstep smoke with a per-run random env password and checks logs for
  `encrypted=1 login=challenge host_auth=password` events, no plaintext fallback and no password
  leak.

## 17. Phase 10 restart-only rejoin fallback (risk-gate decision)

Phase 10's risk gate (card 10, `.context/RESYNC-DECISION.md`) selected the card-allowed fallback:
**restart-only rejoin**. No snapshot/replay resync is implemented or advertised, no resync/spectator
message types are assigned, and the protocol version remains **2** (same-build required). The
speculative snapshot+replay design (Lua/RNG state serialization, complete simulation snapshot,
segmented input log, resync state machine) did not meet the determinism/bounds bar and is explicitly
deferred.

### 17.1 Observable behavior and policy

- **Dropped human slot:** unchanged Phase 7 behavior. The host stalls visibly ("waiting for slot X"),
  and after `c_GraceTimeoutMs = 10000 ms` issues the reliable tick-barriered
  `SlotControlOrder(slot, AI, GraceTimeout, effectiveTick)` (Section 13.4). All peers apply the same
  deterministic AI takeover at the explicit tick; the slot stays AI for the rest of the match. Logs:
  `event=grace_timeout`, `event=order_issued kind=slot mode=AI`, `event=slot_control mode=AI`.
- **Mid-match / late join:** disabled. The host accepts the TCP connection only far enough to answer
  the handshake with the existing typed `HandshakeReject` (`ShuttingDown`, no new message type or
  reason). The reject `detail` carries the fixed visible text
  `rejoin disabled: restart-only fallback (Phase 10); host must restart the match` (bounded by the
  existing 128-byte reject detail cap). No slot is assigned, no roster/start-participant state is
  mutated, and the rejected peer is dropped immediately after the reject flush is attempted
  (best-effort: `NetConnection::FlushSend` may stop early on `WouldBlock`; the peer is dropped
  regardless). Lobby mode uses
  the same reject reason/detail once `HostConfigSent`/`Started` is set; a pending handshake that
  completes after start still gets `LobbyError(AlreadyStarted)` + disconnect as before. The host logs
  `event=handshake_reject side=host reason=ShuttingDown detail=<...>`; the client fails fast with the
  same visible detail (`NET: headless quit reason=fatal ... detail=host rejected connection:
  ShuttingDown ...`; the lobby UI text for `LobbyFailureReason::ShuttingDown` also includes the
  rejoin-disabled/restart-only wording).
- **Spectators:** disabled. In an editable lobby, `LobbyClientUpdate` requests that set the spectator
  flag are refused with `LobbyError(InvalidRequest)` whose detail is `spectators are disabled
  (restart-only rejoin fallback; Phase 10)`; once `HostConfigSent`/`Started` is set the pre-existing
  `LobbyError(AlreadyStarted)` rejection takes precedence (Section 10.5). `HostUpdateLobbySlot`,
  `RequestLobbyUpdate` and `StartMatchFromLobby` refuse spectator requests with the same visible text
  (`LobbyFailure::Refused`/`StartFailed` + detail) in editable lobby states; post-start update calls
  return false without mutating lobby failure/detail. The Phase 6
  `LobbyRoster`/`LobbyClientUpdate` spectator bit remains on the wire but can no longer be set; the
  lobby UI disables the spectator toggle with visible text ("Spectator disabled" and the full-width
  room info line "rejoin/spectator disabled (restart-only fallback)"). Spectators are not accepted
  mid-match or at lobby start.
- **Host restart:** the supported recovery is to end/leave the current match and start a fresh
  lobby/match with the same activity, scenario, seed and SimConfig (`StartHostingLobby` /
  `StartMatchFromLobby` via the UI, or the dedicated `-host`/`-net-host` CLI). A fresh match is a new
  session (new session token/start tick); clients launch/join the new session normally.
- **In-game overlay / UI:** with `AiControlledMask != 0` the palette-safe HUD overlay appends
  `(rejoin disabled - restart match)` next to `AI/no-input slots`; a cleanly ended match shows
  `Match ended - rejoin disabled, restart match`. No dead snapshot/resync UI exists.
- **Offline audit:** the Phase 7 host input log (`-net-record-input`, Section 13.6) remains the audit
  artifact for a recorded match; `-headless -net-replay <path>` verifies recorded checkpoints and the
  final hash (`NET REPLAY OK ticks=<n> finalHash=<h>`), including applied `SlotControlOrder` AI
  takeovers. The log remains whole-match, version 1, tick-0..FinalTick only (no seek/tick-range
  resync API); bounds are 64 MiB file, 2,000,000 records, 4096 B uncompressed chunks, 8192 B stored
  chunks, 2048 B record payloads.

### 17.2 Implementation notes

- `AdmissionPolicy::ForcedRejectDetail` (in-memory only, never on the wire by itself) lets the host
  attach a fixed visible detail to an already-typed `ForcedReject`; `NetConnection::FailWithReject`
  normalizes/truncates it to `c_MaxRejectDetailBytes = 128`. The override is applied only when the
  rejection reason equals `*ForcedReject` and the detail is non-empty; every other rejection
  (including when `ForcedReject` is unset) keeps the existing generated detail
  `handshake rejected: <ReasonName>` unchanged (Phase 4-9 byte compatibility).
- Stable helpers: `MultiplayerMan::RejoinPolicyReasonText()` and
  `MultiplayerMan::SpectatorPolicyReasonText()`.
- No new message IDs, no new `HandshakeRejectReason`, no new `LobbyErrorReason`, no snapshot or
  input-log format change. Any future full resync must bump the protocol version and update this
  section (Section 12 change control).
- Known limits: no mid-match rejoin/spectator; no host migration; host loss still ends the match; a
  dropped human becomes AI and cannot reclaim the slot; a restart discards in-match state (only the
  recorded input log/replay remains).

### 17.3 Tests

- `-headless -netselftest --resync` (additive, 13 checks): protocol version stays 2 and no
  snapshot/resync/spectator message IDs are assigned; visible policy texts and `ShuttingDown`
  mapping; `ForcedReject` + `ForcedRejectDetail` delivers the exact detail to client and host; default
  reject detail unchanged; oversized detail truncated to 128 bytes; reject encode rejects oversize
  detail; `LobbyError` carries the spectator detail; 10 s grace constant; input log bounds/version.
  Plain/fuzz/`--manifest`/`--modsync`/`--security` check counts are unchanged.
- `Tools/net_rejoin_test.py --exe "<exe>" --fallback` (alias `--resync` prints the fallback decision
  note): loopback headless host + client A run an indefinite match; mid-match client B join is
  rejected fast with the visible rejoin-disabled detail while the host stays alive with no peer/slot
  change; client A kill -> 10 s grace -> `grace_timeout`/`slot_control mode=AI` -> host keeps
  advancing simulation ticks; restart-only flow starts a fresh host + client B with the same
  activity/scenario/seed and completes `--ticks` with exit 0 and identical traces; optional
  `--record-replay` records the restarted match input log and asserts `-headless -net-replay` prints
  `NET REPLAY OK`.
- `scripts/build.ps1 -RunTests` runs `--resync` in the network self-test and the rejoin fallback smoke
  (`Tools/net_rejoin_test.py --fallback --ticks 600 --timeout 360`; `--timeout` is a single overall
  deadline for the whole flow, tool default 300 s, normal run ~90-150 s); CI Linux and the release
  Linux self-test invocations include `--resync`.
