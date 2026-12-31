# Cortex Command MP Network Protocol (v1)

> Status: **DRAFT — implemented by Phase 4 (card 4), Phase 5 lockstep slice (card 5), Phase 6 lobby/chat/discovery UX (card 6) and Phase 7 internet/tournament hardening + dedicated host (card 7)**. Normative
> wire specification for the versioned transport/handshake foundation, the lockstep match-control
> protocol and the RTS lobby/chat/discovery protocol. Keep this document in sync with `Source/System/NetProtocol.*`, `NetSocket.*`, `NetConnection.*`,
> and `Source/Managers/MultiplayerMan.*`. Legacy `NetworkMessages.h` IDs/structs are never used.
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

- Protocol version: **1** (`NetProtocol::c_ProtocolVersion`).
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
| `0x0000-0x00FF` | Reserved / invalid | Rejected |
| `0x0100-0x01FF` | Handshake and admission | Implemented (`0x0101-0x0103`) |
| `0x0200-0x02FF` | Control / heartbeat | Implemented (`0x0201-0x0203`) |
| `0x0300-0x03FF` | Lobby / session | Implemented Phase 6 (`0x0301-0x0303`); `0x0300` remains rejected |
| `0x0400-0x04FF` | Match control | Implemented Phase 5 (`0x0401-0x0407`) and Phase 7 (`0x0410-0x0414`); `0x0400`, `0x0408-0x040F`, others remain rejected |
| `0x0500-0x05FF` | Mod sync | Reserved for Phase 8 (rejected) |
| `0x0600-0x06FF` | Diagnostics | Reserved (rejected) |
| `0x0700-0x07FF` | Chat | Implemented Phase 6 (`0x0701-0x0702`); `0x0700` remains rejected |
| `0x0800-0xFFFF` | Unassigned | Rejected |

Implemented control message types (`NetProtocol::MessageType`):

| ID | Name | Payload |
|---|---|---|
| `0x0101` | `HandshakeRequest` | Client admission request (Section 4.1) |
| `0x0102` | `HandshakeResponse` | Host admission accept (Section 4.2) |
| `0x0103` | `HandshakeReject` | Typed fail-fast reject (Section 4.3) |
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
| Mod manifest digest | 32 raw bytes |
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
...     32    modManifestDigest  bytes[32]          // placeholder: 32 zero bytes until Phase 8
...     8     clientNonce        u64
```

Decoding validates bounds, UTF-8, and exact payload consumption (no trailing bytes). Magic and protocol
version are checked by admission validation (Section 5) so mismatches produce typed rejects.

### 4.2 HandshakeResponse payload

```
offset  size  field
0       4     magic              u32   (0x504E4343)
4       2     protocolVersion    u16   (1)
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

Typed reject reasons (`NetProtocol::HandshakeRejectReason`, 0..10):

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
| 10 | `ShuttingDown` | Host is shutting down |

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

The mod-manifest digest field is a stable 32-byte placeholder (all zero) in Phase 4; Phase 8 replaces
the placeholder with the SHA-256 content manifest digest without changing the field width/position.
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
4       2     protocolVersion u16 (1)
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
4       2     protocolVersion    u16 (1)
6       1     delayTicks         u8  (2..12; fixed D policy Section 8.8)
7       1     totalSlots         u8  (2..16)
8       4     seed               u32 (must equal SimConfig.SeedOffset)
12      22    simConfig          bytes[22] (SimConfig::Encode fixed layout)
34      32    modManifestDigest  bytes[32] (zeros placeholder until Phase 8)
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
...     32    modManifestDigest  bytes[32] (all zero placeholder until Phase 8)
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
4       2     protocolVersion    u16 (1)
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
lobby-only flag in Phase 6: live spectator semantics are Phase 10, and the host refuses
`StartMatchFromLobby` while a remote human spectator is present (spectators must clear the flag or
leave). AI -> human conversion is unsupported in Phase 6 (`HostSetLobbySlotIsAI(slot, false)` on an AI
slot returns false with a visible `LobbyFailure`/detail; no silent success). Remaining/reconnecting
clients become AI after leaving; no hot-join after match start. `Revision` increments on every actual
roster/selection change and on lobby state transitions (join/leave/start flags/matchRunning).

### 10.2 `LobbyClientUpdate` (`0x0302`, client -> host)

```
offset  size  field
0       4     magic              u32 (0x504E4343)
4       2     protocolVersion    u16 (1)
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
4       2     protocolVersion    u16 (1)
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
  `passwordRequired` (discovery flag and lobby roster flag) and admission policy rejects clients with
  the typed `HandshakeRejectReason::PasswordRequired` when a password is set by the API or headless
  test role. The GUI Host Setup screen has no active password input in Phase 6: it shows the note
  `"Password protection arrives in Phase 9"` and starts joinable lobbies with an empty password; the
  typed PasswordRequired path is exercised via the headless `host-password` role/API. Challenge-response
  authentication is deferred to Phase 9; no plaintext password and no custom cryptography exist on the
  wire. The UI shows `"Password required (authentication arrives in Phase 9)"`.
- Join/connect failure reasons are mapped to `MultiplayerMan::LobbyFailureReason` (typed: Timeout,
  VersionMismatch, GameVersionMismatch, ActivityMismatch, ScenarioMismatch, ModMismatch, Full,
  PasswordRequired, AuthFailed, Refused, ProtocolError, ShuttingDown, HostLost, StartFailed) and shown
  visibly in the lobby UI. Rejects: no free slot or `maxPlayers` reached -> `Full`; start barrier begun
  or match started -> `ShuttingDown`; wrong game version -> `GameVersionMismatch`; wrong protocol/magic
  -> `VersionMismatch`; mod digest mismatch -> `ModMismatch`; password set -> `PasswordRequired`;
  connect timeout -> `Timeout`; unexpected close -> `Refused`/`HostLost`.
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

- No resync/rejoin mid-match and no hot-join; no live spectator semantics (Phase 10); password
  challenge-response (Phase 9; GUI password field inactive until then, typed PasswordRequired tested
  via headless role); mod sync (Phase 8); no UPnP/NAT-PMP (Phase 9; `EnableUPnP` setting
  reserved/persisted default false); only `NetworkCompatible` activity presets whose scene matches and
  `GAScripted` excluded until audited; Phase 5 restrictions (buy/inventory modal disabled, same `-seed`
  required, crossplay deferred until determinism gate PASS) still apply.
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
  observing the host close after the Full reject. Scenarios are isolated by port/settings directory and
  run concurrently with generous startup budgets.

## 12. Change control

- Protocol version bumps on any incompatible wire change (MAJOR SemVer impact). Reserved ranges are
  filled only by updating this document and the Phase cards; unknown IDs remain rejected until assigned.
- Phase 8 replaces only the placeholder digest contents (SHA-256 manifest digest); the 32-byte field
  layout stays stable.
- Phase 7 additions (`0x0410-0x0414`, input log format, structured log) are additive within protocol
  version 1; existing Phase 4-6 payload layouts are unchanged.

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
  `grace_timeout`, `rtt_sample_timeout`, `nack_request`/`nack_retransmit`, `rate_limit`, `checksum_mismatch`,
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
- Host `RequestMatchAction` issues orders directly; clients send `MatchControlRequest`; `Esc`/Pause in
  a network match in `Main` requests host pause/resume instead of local-only pause when no replay is
  active. Surrender/End have a two-press keyboard confirmation in `Main`: `F8` then `F8` within 3 s
  requests Surrender; `F9` then `F9` requests End; the overlay shows the armed confirmation prompt.
  Touch/mouse confirmation buttons remain a documented DR-UI-2 follow-up (keyboard path implemented;
  API + overlay states implemented).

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

### 13.7 Dedicated headless host CLI and `-require-encryption`

- `-host` implies `-headless` and starts the Phase 6 lobby in dedicated mode without menus/`RunMenuLoop`.
  Flags: `-port <1..65535>`, `-maxplayers <2..16>` (human peer cap only; never changes slots),
  `-net-slots <2..16>` (total logical slots; default 16 for dedicated `-host`; humans <= slots),
  `-activity <type> <preset> <scenario>`, `-autostart`, `-net-log <path>`, `-net-record-input <path>`,
  `-require-encryption`, `-net-replay <path>`.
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
- Password: read ONLY from environment `CCCP_NET_PASSWORD` when dedicated hosting; the temporary string
  is zeroized after `StartHostingLobby` copies it into in-memory lobby state, never placed in argv/logs
  or files. Phase 9 authentication is deferred: a set password advertises `passwordRequired=true` and
  admission rejects with typed `PasswordRequired` (fail closed). `-require-encryption` fails closed
  whenever the flag is present (even without other net flags) with a visible "not supported until Phase
  9" error and nonzero exit; `RequireEncryption`/`InputLogPath` are preserved through
  `LobbyHostConfig`/`StartHostingLobby`.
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
  `scripts/build.ps1 -RunTests` runs `-netselftest --fuzz`, a short `net_fuzz.py` smoke, a direct
  lockstep smoke, a dedicated-host + record/replay smoke, and lobby smoke (`--timeout 240`).
