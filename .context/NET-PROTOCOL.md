# Cortex Command MP Network Protocol (v1)

> Status: **DRAFT — implemented by Phase 4 (card 4)**. Normative wire specification for the new
> versioned transport/handshake foundation. Keep this document in sync with `Source/System/NetProtocol.*`,
> `NetSocket.*`, and `NetConnection.*`. Legacy `NetworkMessages.h` IDs/structs are never used.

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

| Range | Purpose | Status in Phase 4 |
|---|---|---|
| `0x0000-0x00FF` | Reserved / invalid | Rejected |
| `0x0100-0x01FF` | Handshake and admission | Implemented (`0x0101-0x0103`) |
| `0x0200-0x02FF` | Control / heartbeat | Implemented (`0x0201-0x0203`) |
| `0x0300-0x03FF` | Lobby / session | Reserved for Phase 6 (rejected in Phase 4) |
| `0x0400-0x04FF` | Match control | Reserved for Phase 5 (rejected in Phase 4) |
| `0x0500-0x05FF` | Mod sync | Reserved for Phase 8 (rejected in Phase 4) |
| `0x0600-0x06FF` | Diagnostics | Reserved (rejected in Phase 4) |
| `0x0700-0x07FF` | Chat | Reserved for Phase 6 (rejected in Phase 4) |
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
| Max pending outbound send queue | 262144 bytes (256 KiB) |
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
  outstanding-Ping tracking, and clears send/receive buffers so pending send bytes return to 0.
  UDP receive/send calls additionally require the `Established` state, so a connection that is
  closing or terminal never accepts or emits UDP input. Reusing a `NetConnection` object
  (`Connect`/`AttachAcceptedSocket`) resets session identity, RTT/jitter, ping tracking, UDP endpoint,
  the inbound token-bucket rate limiter (restored to a full burst while preserving the configured
  burst/refill rate), and buffers.

### 6.2 Lobby/session state (`NetProtocol::SessionState`)

```
Idle -> WaitingForConfig -> ConfigAck -> Ready -> Started
```

- `Idle`: no session/config; initial state.
- `WaitingForConfig`: host has opened the session and awaits/configures lobby state.
- `ConfigAck`: host match config (activity/scenario/mods/input delay) acknowledged by peers.
- `Ready`: all slots ready; host may start.
- `Started`: match running; no hot-join in v1.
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
- Intended v1 endpoint model (no NAT traversal): LAN peers use the fixed shared UDP port **47600**.
  The host binds the client's UDP endpoint to the client's TCP source IPv4 address at port 47600 and
  advertises its own UDP port in `HandshakeResponse` so the client can address the host. Clients behind
  NAT are not guaranteed to work in v1; only manual port forwarding that exposes/aligns port 47600 may
  work, and no NAT punch-through, relay, or address rebinding is implemented. Phase 7/9 may add an
  opt-in TOFU binding learned from the first token-valid packet with a documented spoofing caveat
  (the session token is not a secret and does not authenticate the source).
- Tokens are per-session non-zero 32-bit values generated by the host; they are not secrets/crypto.
- UDP is unreliable/unordered; a missing input bundle stalls lockstep per DR-NET-9 (Phase 5).

## 9. LAN discovery outline (Phase 6, not implemented in Phase 4)

- Android holds `WifiManager.MulticastLock` via `AcquireMulticastLock()`/`ReleaseMulticastLock()` in
  `Source/System/AndroidStorage.*` (manifest permission `CHANGE_WIFI_MULTICAST_STATE`); lock released on
  all exit paths. Desktop no-op helpers are provided.
- Discovery uses IPv4 UDP broadcast (best-effort; port 47600) with its own discovery magic/version and
  small bounded request/offer records (nonce, host name/lobby summary, game/protocol version, game
  port), reusing the same bounds/UTF-8 caps. Discovery packets are ignored by input validation and
  never allocate unbounded buffers; no real-world scanning in tests.

## 10. Selftest vectors (`-headless -netselftest`)

`NetSelfTest::Run()` exercises local loopback/ephemeral ports only (never requires Data modules or a
window; does not log payloads/player names) and exits 0 on pass, non-zero with detail on failure:

- Encode/decode fixed-width LE primitives, truncated/trailing reads, UTF-8 validation, control
  stripping, player-name 24-byte cap, chat 240-byte cap, frame header/limits, handshake request/
  response/reject round-trips, bad digest/slot/token/port/reason vectors.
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

## 11. Change control

- Protocol version bumps on any incompatible wire change (MAJOR SemVer impact). Reserved ranges are
  filled only by updating this document and the Phase cards; unknown IDs remain rejected until assigned.
- Phase 8 replaces only the placeholder digest contents (SHA-256 manifest digest); the 32-byte field
  layout stays stable.
