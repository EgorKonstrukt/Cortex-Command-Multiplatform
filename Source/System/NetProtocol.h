#pragma once

#include "PlayerInputFrame.h"
#include "SimConfig.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace RTE {

	/// Versioned, bounds-checked wire protocol primitives for the new multiplayer transport.
	/// No GUI/gameplay dependencies, no packed structs, no floats; see .context/NET-PROTOCOL.md.
	namespace NetProtocol {

		inline constexpr uint32_t c_ProtocolMagic = 0x504E4343U; //!< ASCII "CCNP" bytes 43 43 4E 50 in little-endian order.
		inline constexpr uint16_t c_ProtocolVersion = 2; //!< Protocol version (2: Phase 9 security handshake; same-build required).
		inline constexpr uint16_t c_DefaultPort = 47600; //!< Default shared numeric TCP/UDP port.

		inline constexpr size_t c_FrameHeaderBytes = 6; //!< [u32 payloadLength][u16 type].
		inline constexpr uint32_t c_MaxMessagePayloadBytes = 65536; //!< 64 KiB maximum frame payload.
		inline constexpr size_t c_MaxFrameBytes = c_FrameHeaderBytes + c_MaxMessagePayloadBytes; //!< Total maximum wire frame.
		inline constexpr size_t c_MaxReceiveBufferBytes = c_MaxFrameBytes + 4096; //!< Reassembly buffer cap.

		inline constexpr size_t c_MaxPlayerNameBytes = 24; //!< Player name UTF-8 byte cap.
		inline constexpr size_t c_MaxChatBytes = 240; //!< Chat message UTF-8 byte cap (Phase 6).
		inline constexpr size_t c_MaxGameVersionBytes = 32;
		inline constexpr size_t c_MaxActivityNameBytes = 96;
		inline constexpr size_t c_MaxScenarioNameBytes = 96;
		inline constexpr size_t c_MaxRejectDetailBytes = 128;
		inline constexpr size_t c_MaxDisconnectDetailBytes = 128;
		inline constexpr size_t c_DigestBytes = 32;
		inline constexpr uint8_t c_MaxPlayers = 16;

		inline constexpr size_t c_UdpHeaderBytes = 12;
		inline constexpr size_t c_MaxUdpPayloadBytes = 1200;
		inline constexpr size_t c_MaxUdpPacketBytes = c_UdpHeaderBytes + c_MaxUdpPayloadBytes;

		// Phase 9 tournament transport security constants (see NET-PROTOCOL.md Section 16).
		inline constexpr uint16_t c_SupportedCryptoSuite = 1; //!< Suite 1: X25519 + BLAKE2b + XChaCha20-Poly1305 + Argon2id.
		inline constexpr size_t c_SecureControlSequenceBytes = 8; //!< Outer encrypted frame sequence prefix.
		inline constexpr size_t c_SecureControlTagBytes = 16; //!< Poly1305 AEAD tag.
		inline constexpr size_t c_SecureControlInnerTypeBytes = 2; //!< Encrypted inner u16 message type.
		inline constexpr size_t c_SecureControlOverheadBytes = c_SecureControlSequenceBytes + c_SecureControlInnerTypeBytes + c_SecureControlTagBytes; //!< 26 bytes.
		inline constexpr size_t c_SecureUdpMacBytes = 32; //!< Keyed BLAKE2b-256 UDP token MAC.
		inline constexpr size_t c_SecureUdpDirectionOffset = 0; //!< Secure UDP payload byte offsets tied to the layout below.
		inline constexpr size_t c_SecureUdpSlotOffset = 1;
		inline constexpr size_t c_SecureUdpTickOffset = 2;
		inline constexpr size_t c_SecureUdpMacOffset = 6; //!< 1 direction + 1 slot + 4 tick bytes precede the MAC.
		static_assert(c_SecureUdpMacOffset == c_SecureUdpDirectionOffset + 1 + 1 + 4, "Secure UDP MAC offset must match the payload layout");
		inline constexpr size_t c_SecureUdpOverheadBytes = 1 + 1 + 4 + c_SecureUdpMacBytes; //!< [u8 direction][u8 slot][u32 tick][32 mac].
		inline constexpr uint32_t c_UdpTickReplayWindowTicks = 64; //!< Anti-replay tick window bitmap size.
		inline constexpr uint16_t c_SecurityCapabilityAeadControl = 0x0001;
		inline constexpr uint16_t c_SecurityCapabilityPasswordChallenge = 0x0002;
		inline constexpr uint16_t c_SecurityCapabilityUdpMac = 0x0004;
		inline constexpr uint16_t c_SecuritySupportedCapabilities = c_SecurityCapabilityAeadControl | c_SecurityCapabilityPasswordChallenge | c_SecurityCapabilityUdpMac;
		inline constexpr uint16_t c_SecurityOfferFlagEncryptionRequired = 0x0001;
		inline constexpr uint16_t c_SecurityOfferFlagPasswordRequired = 0x0002;
		inline constexpr uint16_t c_SecurityAuthFlagPasswordProvided = 0x0001;
		inline constexpr uint16_t c_SecurityAuthFlagKeyExchange = 0x0002;
		inline constexpr uint8_t c_UdpDirectionClientToHost = 0;
		inline constexpr uint8_t c_UdpDirectionHostToClient = 1;

		inline constexpr size_t c_InputBundleHeaderBytes = 8; //!< [u32 tick][u16 slotMask][u8 frameCount][u8 reserved].
		inline constexpr size_t c_MaxInputBundleFrames = c_MaxPlayers; //!< At most one 48-byte frame per player slot.
		inline constexpr size_t c_MaxInputBundleBytes = c_InputBundleHeaderBytes + c_MaxInputBundleFrames * PlayerInputFrame::c_SerializedSize; //!< 776 bytes.
		inline constexpr uint16_t c_ValidSlotMask = 0xFFFFU; //!< Bits 0..15 are valid player slots.

		inline constexpr uint8_t c_LanInputDelayTicks = 2; //!< Fixed input delay D for LAN matches.
		inline constexpr uint8_t c_InternetMinInputDelayTicks = 4; //!< Minimum internet input delay D.
		inline constexpr uint8_t c_InternetMaxInputDelayTicks = 12; //!< Maximum internet input delay D; above this is rejected.
		inline constexpr uint8_t c_MaxInputDelayTicks = 12; //!< Hard cap on fixed input delay D.
		inline constexpr uint32_t c_LanMaxRttMicroseconds = 30000; //!< RTT at or below 30 ms may use LAN delay if jitter is also LAN-bound.
		inline constexpr uint32_t c_LanMaxJitterMicroseconds = 10000; //!< Jitter at or below 10 ms may use LAN delay.
		inline constexpr uint32_t c_DelayRttJitterQuantumMicroseconds = 25000; //!< Each 25 ms of RTT+jitter adds one tick above the 4-tick internet base.
		inline constexpr uint32_t c_ChecksumIntervalTicks = 60; //!< Simulation state checksum cadence in sim ticks.
		inline constexpr uint16_t c_MaxInputBundleLookaheadTicks = 32; //!< Maximum future tick lookahead accepted for pipelined input frames.
		inline constexpr size_t c_MaxStallWaitMs = 5000; //!< Visible stall deadline before the host reports a stuck wait (never advances).

		// Phase 7 hardening constants (no floats; bounded caches/queues).
		inline constexpr uint32_t c_MaxBundleCacheTicks = 120; //!< Host NACK/resend bundle cache window in ticks.
		inline constexpr size_t c_MaxBundleCacheBytes = 100 * 1024; //!< Host NACK/resend bundle cache byte cap.
		inline constexpr uint32_t c_NackMaxRangeTicks = 32; //!< Max tick span in one BundleNack request.
		inline constexpr uint32_t c_NackRateBurst = 8; //!< Per-peer BundleNack token bucket burst.
		inline constexpr uint32_t c_NackRatePerSecond = 8; //!< Per-peer BundleNack token bucket refill.
		inline constexpr uint32_t c_InputUdpRateBurst = 512; //!< Per-peer UDP input datagram bucket burst (covers pipelined/headless bursts).
		inline constexpr uint32_t c_InputUdpRatePerSecond = 1024; //!< Per-peer UDP input datagram bucket refill (legitimate 60 Hz + resend bursts; abuse still bounded).
		inline constexpr uint32_t c_OrderRequestRateBurst = 4; //!< Per-peer MatchControlRequest bucket burst.
		inline constexpr uint32_t c_OrderRequestRatePerSecond = 2; //!< Per-peer MatchControlRequest bucket refill.
		inline constexpr uint64_t c_GraceTimeoutMs = 10000; //!< Missing-human grace window before deterministic AI/no-input takeover.
		inline constexpr uint64_t c_OrderBarrierTimeoutMs = 5000; //!< Tick-barrier order ack timeout before the host drops non-acking peers (never proceeds without acks).
		inline constexpr uint64_t c_HostRttSampleWaitMs = 1000; //!< Bounded host wait for an RTT sample from every start participant before computing D.
		inline constexpr uint32_t c_OrderEffectiveTickMarginTicks = 2; //!< Minimum effective-tick margin for issued orders.
		inline constexpr uint32_t c_MaxOrderEffectiveAheadTicks = 64; //!< Maximum allowed effectiveTick ahead of NextSimTick.
		inline constexpr size_t c_MaxPendingOrders = 32; //!< Host pending tick-barrier order bound; also client pending order cap.
		inline constexpr size_t c_OrderHistoryCount = 64; //!< Bounded processed order sequence history per peer.
		inline constexpr uint16_t c_NetLogMaxLineBytes = 512; //!< Max structured log line length written to disk/stderr.
		inline constexpr uint32_t c_InputLogVersion = 1; //!< Input log format version.
		inline constexpr uint32_t c_InputLogMagic = 0x474C4343U; //!< ASCII "CCLG" bytes 43 43 4C 47 in file order.
		inline constexpr uint32_t c_InputLogChunkMagic = 0x4B4E4843U; //!< ASCII "CHNK" bytes 43 48 4E 4B in file order.
		inline constexpr size_t c_InputLogChunkHeaderBytes = 16; //!< [u32 magic][u16 version][u16 flags][u32 uncompressedSize][u32 storedSize].
		inline constexpr size_t c_InputLogMaxChunkUncompressedBytes = 4096;
		inline constexpr size_t c_InputLogMaxStoredChunkBytes = 8192;
		inline constexpr uint64_t c_InputLogMaxFileBytes = 64ULL * 1024ULL * 1024ULL;
		inline constexpr size_t c_MaxInputLogRecordBytes = 2048;
		inline constexpr uint32_t c_MaxInputLogRecords = 2000000; //!< Hard cap on records per input log (record and replay sides).

		// Phase 9 host admission / authentication abuse limits (per-IP + global token buckets, pending caps).
		inline constexpr uint32_t c_AuthAttemptRateBurst = 16; //!< Per-IP HandshakeAuth attempt bucket burst.
		inline constexpr uint32_t c_AuthAttemptRatePerSecond = 4; //!< Per-IP HandshakeAuth attempt refill.
		inline constexpr uint32_t c_GlobalAuthAttemptRateBurst = 64; //!< Global HandshakeAuth attempt bucket burst.
		inline constexpr uint32_t c_GlobalAuthAttemptRatePerSecond = 16; //!< Global HandshakeAuth attempt refill.
		inline constexpr size_t c_MaxPendingSecureHandshakes = 16; //!< Concurrent unauthenticated secure handshakes cap.
		// N2 per-source-IP pending (unestablished) handshake cap. Pending handshakes are short-lived (the
		// plaintext handshake completes in one host poll; a secure handshake in a few round trips), so a
		// single IP may hold 8 concurrent pending handshakes: enough for the 8-peer loopback load smoke
		// (all loopback clients share 127.0.0.1) while reserving half of the 16 global pending secure
		// budget and 12 of the 20 tracked host peer slots for other addresses.
		inline constexpr size_t c_MaxPendingHandshakesPerIp = 8;
		inline constexpr size_t c_MaxPendingModSyncReservations = 4; //!< Concurrent pending mod-sync reservation cap (plaintext hosts only).

		inline constexpr uint32_t c_DefaultRateLimitBurst = 128;
		inline constexpr uint32_t c_DefaultRateLimitPerSecond = 240;
		inline constexpr uint64_t c_ConnectTimeoutMs = 5000;
		inline constexpr uint64_t c_HandshakeTimeoutMs = 5000;
		inline constexpr uint64_t c_HeartbeatIntervalMs = 1000;
		inline constexpr uint64_t c_HeartbeatTimeoutMs = 10000;
		inline constexpr uint64_t c_ClosingTimeoutMs = 1000;
		inline constexpr size_t c_MaxSendQueueBytes = 256 * 1024;
		inline constexpr size_t c_MaxInboundQueuedMessages = 64;
		inline constexpr size_t c_MaxInboundQueuedBytes = 65536; //!< Max total queued match-control payload bytes (64 KiB).

		inline constexpr uint32_t c_ChatRateBurst = 5; //!< Chat token bucket burst (messages per sender).
		inline constexpr uint32_t c_ChatRatePerSecond = 5; //!< Chat token bucket refill (messages/second per sender).
		inline constexpr uint32_t c_LobbyUpdateRateBurst = 10; //!< LobbyClientUpdate token bucket burst per sender.
		inline constexpr uint32_t c_LobbyUpdateRatePerSecond = 10; //!< LobbyClientUpdate token bucket refill per sender.
		inline constexpr size_t c_MaxDiscoveryResponseBytes = 512; //!< Discovery response payload cap.
		inline constexpr uint8_t c_LobbyUpdateReady = 0x01; //!< LobbyClientUpdate requestedFlags bit: ready.
		inline constexpr uint8_t c_LobbyUpdateTeam = 0x02; //!< LobbyClientUpdate requestedFlags bit: team.
		inline constexpr uint8_t c_LobbyUpdateColor = 0x04; //!< LobbyClientUpdate requestedFlags bit: color.
		inline constexpr uint8_t c_LobbyUpdateSpectator = 0x08; //!< LobbyClientUpdate requestedFlags bit: spectator.
		inline constexpr uint8_t c_LobbyUpdateName = 0x10;

		// Phase 8 mod manifest/sync limits and constants (see NET-PROTOCOL.md Section 14).
		inline constexpr size_t c_MaxModModuleNameBytes = 64; //!< Module name UTF-8 byte cap.
		inline constexpr size_t c_MaxModRelativePathBytes = 240; //!< Module-relative path byte cap.
		inline constexpr size_t c_MaxSyncOfferModules = 16; //!< Max modules per offer/consent/sync session.
		inline constexpr size_t c_MaxManifestResponseModules = 32; //!< Max module summaries in one ManifestResponse.
		// Manifest summaries describe full active modules (e.g. stock Data/Base.rte has 4418 files / ~183.5 MB),
		// so they use manifest scan limits and are NEVER clamped to the tighter sync-offer transfer caps below.
		inline constexpr uint32_t c_MaxManifestSummaryFilesPerModule = 65536; //!< Matches ModManifest::c_MaxFilesPerModule.
		inline constexpr uint64_t c_MaxManifestSummaryBytesPerModule = 4ULL * 1024ULL * 1024ULL * 1024ULL; //!< Max bytes in one manifest module summary (4 GiB).
		inline constexpr size_t c_MaxSyncFilesPerListMessage = 16; //!< Max file entries in one SyncModuleFiles message.
		inline constexpr size_t c_MaxSyncModulePreviewEntries = 16; //!< Max pre-consent file-list preview entries per module.
		inline constexpr size_t c_MaxSyncModuleFilesPayloadBytes = 2048; //!< Max encoded SyncModuleFiles payload (bounded preview/file-list frames).
		inline constexpr uint64_t c_ModSyncFileListIntervalMs = 100; //!< Per-peer pacing interval between ModSyncModuleFiles file-list frames.
		inline constexpr uint32_t c_MaxSyncFilesPerModule = 4096; //!< Max files per offered module (sync transfer cap).
		inline constexpr uint32_t c_MaxSyncTotalFiles = 4096; //!< Max files per sync session (sync transfer cap).
		inline constexpr uint64_t c_MaxSyncFileBytes = 64ULL * 1024ULL * 1024ULL; //!< Max syncable file size (64 MiB).
		inline constexpr uint64_t c_MaxSyncTotalBytes = 256ULL * 1024ULL * 1024ULL; //!< Max total sync bytes (256 MiB).
		inline constexpr uint32_t c_MaxSyncChunkBytes = 16384; //!< Max bytes per ChunkRequest/Chunk.
		inline constexpr uint64_t c_ModSyncHandshakeTimeoutMs = 300000; //!< Extended pending-sync handshake window (5 min).
		inline constexpr uint64_t c_ModSyncIdleTimeoutMs = 30000; //!< Client sync inactivity timeout.
		inline constexpr uint64_t c_ModSyncConsentTimeoutMs = 300000; //!< Consent/decision window (5 min): replaces the 30 s idle timeout while the client preview is complete in OfferPending or the host awaits the client decision after previews are sent.
		inline constexpr uint32_t c_ModSyncChunkRateBurst = 64; //!< Per-peer ChunkRequest bucket burst.
		inline constexpr uint32_t c_ModSyncChunkRatePerSecond = 128; //!< Per-peer ChunkRequest bucket refill.
		inline constexpr uint32_t c_ModSyncControlRateBurst = 64; //!< Per-peer mod-sync control message bucket burst (fits offer acceptance + 16 per-module consents).
		inline constexpr uint32_t c_ModSyncControlRatePerSecond = 64; //!< Per-peer mod-sync control message bucket refill.
		inline constexpr uint8_t c_ModSyncKindOfficial = 0; //!< Module summary kind: official Data module.
		inline constexpr uint8_t c_ModSyncKindUser = 1; //!< Module summary kind: user/mod module.
		inline constexpr uint16_t c_MaxModManifestRequestPayload = 11; //!< ManifestRequest fixed payload bytes ([u32 magic][u16 version][u32 requestId][u8 flags]).

		/// Control-lane message type IDs (u16 LE). See .context/NET-PROTOCOL.md Section 3.
		enum class MessageType : uint16_t {
			Invalid = 0x0000,
			EncryptedFrame = 0x0001, //!< Phase 9 outer AEAD-encrypted control frame (not a plaintext application message).
			HandshakeRequest = 0x0101,
			HandshakeResponse = 0x0102,
			HandshakeReject = 0x0103,
			HandshakeCapabilities = 0x0104,
			HandshakeSecurityOffer = 0x0105,
			HandshakeAuth = 0x0106,
			HandshakeKeyConfirm = 0x0107,
			HandshakeSecurityAccept = 0x0108,
			Ping = 0x0201,
			Pong = 0x0202,
			Disconnect = 0x0203,
			LobbyRoster = 0x0301,
			LobbyClientUpdate = 0x0302,
			LobbyError = 0x0303,
			StartConfig = 0x0401,
			StartReady = 0x0402,
			StartAck = 0x0403,
			ChecksumReport = 0x0404,
			DesyncReport = 0x0405,
			DesyncPause = 0x0406,
			TickWait = 0x0407,
			BundleNack = 0x0410,
			SlotControlOrder = 0x0411,
			MatchControlOrder = 0x0412,
			MatchControlRequest = 0x0413,
			OrderAck = 0x0414,
			ModManifestRequest = 0x0501,
			ModManifestResponse = 0x0502,
			ModSyncOffer = 0x0503,
			ModSyncModuleFiles = 0x0504,
			ModSyncAccept = 0x0505,
			ModSyncDecline = 0x0506,
			ModSyncChunkRequest = 0x0507,
			ModSyncChunk = 0x0508,
			ModSyncFileComplete = 0x0509,
			ModSyncComplete = 0x050A,
			ModSyncError = 0x050B,
			ModSyncOverwriteConsent = 0x050C,
			ModSyncResult = 0x050D,
			ModSyncProgress = 0x050E,
			ChatSend = 0x0701,
			ChatMessage = 0x0702
		};

		/// UDP input-lane message type IDs (u16 LE).
		enum class UdpMessageType : uint16_t {
			Invalid = 0x0000,
			InputPacket = 0x0001,
			DiscoveryQuery = 0x0002,
			DiscoveryResponse = 0x0003,
			InputPacketSecure = 0x0004 //!< Phase 9 token-bound MAC + anti-replay UDP input packet.
		};

		/// Typed lobby error reasons carried by LobbyError (0x0303).
		enum class LobbyErrorReason : uint8_t {
			None = 0,
			NotHost = 1,
			AlreadyStarted = 2,
			NoFreeSlot = 3,
			InvalidSlot = 4,
			InvalidTeam = 5,
			InvalidColor = 6,
			InvalidRequest = 7,
			StartFailed = 8,
			RateLimited = 9,
			ShuttingDown = 10,
			Count = 11
		};

		/// Chat scopes (ChatSend/ChatMessage).
		enum class ChatScope : uint8_t {
			All = 0,
			Team = 1
		};

		/// Typed fail-fast handshake reject reasons. See NET-PROTOCOL.md Section 4.3.
		enum class HandshakeRejectReason : uint8_t {
			VersionMismatch = 0,
			GameVersionMismatch = 1,
			ActivityMismatch = 2,
			ScenarioMismatch = 3,
			ModMismatch = 4,
			Full = 5,
			PasswordRequired = 6,
			AuthFailed = 7,
			ProtocolError = 8,
			Timeout = 9,
			ShuttingDown = 10,
			EncryptionRequired = 11,
			Count = 12
		};

		/// Lobby/session state machine states. See NET-PROTOCOL.md Section 6.2.
		enum class SessionState : uint8_t {
			Idle = 0,
			WaitingForConfig = 1,
			ConfigAck = 2,
			Ready = 3,
			Started = 4
		};

		/// 32-byte mod-manifest digest (Phase 8 SHA-256 active-module manifest digest; codecs accept any 32 bytes).
		using ModManifestDigest = std::array<uint8_t, c_DigestBytes>;

		struct HandshakeRequest {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			std::string GameVersion;
			std::string ActivityName;
			std::string ScenarioName;
			std::string PlayerName;
			ModManifestDigest ModManifestDigest{};
			uint64_t ClientNonce = 0;
		};

		struct HandshakeResponse {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint8_t AssignedSlot = 0;
			uint8_t Flags = 0;
			uint32_t SessionToken = 0;
			uint16_t UdpPort = c_DefaultPort;
			uint16_t Reserved = 0;
			uint64_t HostNonce = 0;
		};

		struct HandshakeReject {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			HandshakeRejectReason Reason = HandshakeRejectReason::ProtocolError;
			std::string Detail;
		};

		/// Phase 9 client -> host capability advertisement sent before HandshakeRequest (0x0104).
		struct HandshakeCapabilities {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint16_t Flags = 0; //!< c_SecurityCapability* bits.
			uint16_t CryptoSuite = c_SupportedCryptoSuite;
			uint16_t Reserved = 0;
		};

		/// Phase 9 host -> client security offer/challenge (0x0105), sent instead of HandshakeResponse when
		/// the host requires encryption or password authentication. Contains the host ephemeral X25519 public
		/// key and the per-connection challenge; the password itself is never sent on the wire.
		struct HandshakeSecurityOffer {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint16_t Flags = 0; //!< c_SecurityOfferFlag* bits.
			uint16_t CryptoSuite = c_SupportedCryptoSuite;
			uint16_t Reserved = 0;
			uint8_t AssignedSlot = 0;
			uint8_t Reserved2 = 0;
			uint32_t SessionToken = 0;
			uint16_t UdpPort = c_DefaultPort;
			uint16_t Reserved3 = 0;
			uint64_t HostNonce = 0;
			std::array<uint8_t, 32> Challenge{};
			std::array<uint8_t, 32> HostEphemeralPublicKey{};
		};

		/// Phase 9 client -> host authentication/key-exchange response (0x0106).
		struct HandshakeAuth {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint16_t Flags = 0; //!< c_SecurityAuthFlag* bits.
			uint64_t ClientNonce = 0;
			std::array<uint8_t, 32> ClientEphemeralPublicKey{};
			std::array<uint8_t, 32> AuthProof{}; //!< Zero when no password was provided.
		};

		/// Phase 9 client -> host key confirmation tag (0x0107).
		struct HandshakeKeyConfirm {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			std::array<uint8_t, 32> ClientConfirm{};
			uint32_t Reserved = 0;
		};

		/// Phase 9 host -> client key confirmation/accept (0x0108).
		struct HandshakeSecurityAccept {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint16_t CryptoSuite = c_SupportedCryptoSuite;
			std::array<uint8_t, 32> HostConfirm{};
		};

		struct PingMessage {
			uint32_t Sequence = 0;
			uint64_t SentTimestampUs = 0;
		};

		struct PongMessage {
			uint32_t Sequence = 0;
			uint64_t EchoedTimestampUs = 0;
		};

		struct DisconnectMessage {
			uint8_t Reason = 0;
			std::string Detail;
		};

		struct UdpHeader {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint16_t Type = 0;
			uint32_t SessionToken = 0;
		};

		/// One player's input frame for one simulation tick, carried inside an InputBundle.
		struct InputBundle {
			uint32_t Tick = 0; //!< Simulation tick the frames apply to.
			uint16_t SlotMask = 0; //!< Bits set for slots present in Frames.
			std::array<PlayerInputFrame, c_MaxPlayers> Frames{}; //!< Per-slot frames (only bits set in SlotMask are meaningful).
		};

		/// Structural/ownership/tick rejection reasons for UDP input bundles.
		enum class InputBundleRejectReason : uint8_t {
			None = 0,
			Malformed,
			Oversize,
			FrameCountMismatch,
			SlotMaskInvalid,
			SlotNotOwned,
			TickOutOfWindow,
			DuplicateSlot,
			MissingHumanSlot
		};

		/// Fixed slot roster entry in StartConfig. Presentation color is metadata only, never simulation.
		struct RosterEntry {
			uint8_t Slot = 0;
			bool Active = false;
			bool Human = false;
			bool Remote = false;
			uint8_t Team = 0;
			uint8_t ColorIndex = 0;
			std::string PlayerName;
		};

		/// Host match start configuration (start handshake payload 0x0401).
		struct StartConfigMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint8_t DelayTicks = c_LanInputDelayTicks;
			uint8_t TotalSlots = 0;
			uint32_t Seed = 0;
			SimConfig MatchSimConfig;
			ModManifestDigest ModManifestDigest{};
			uint32_t MatchStartTick = 0;
			std::string ActivityType;
			std::string ActivityName;
			std::string ScenarioName;
			std::vector<RosterEntry> Roster;
		};

		struct StartReadyMessage {
			uint8_t Slot = 0;
			uint16_t UdpPort = 0; //!< Client's local UDP input port (non-zero) for host bundle delivery.
		};

		struct StartAckMessage {
			uint32_t StartTick = 0;
			uint8_t DelayTicks = c_LanInputDelayTicks;
			uint16_t ActiveHumanMask = 0;
		};

		struct ChecksumReportMessage {
			uint32_t Tick = 0; //!< Completed tick count (multiple of c_ChecksumIntervalTicks).
			uint8_t Slot = 0;
			uint8_t Reserved = 0;
			uint64_t Hash = 0; //!< DeterminismChecker::ComputeSimStateHash() value.
		};

		/// Shared payload for DesyncReport (peer -> host) and DesyncPause (host -> all).
		struct DesyncNotice {
			uint32_t Tick = 0; //!< Checksum tick boundary (completed tick count).
			uint8_t ReporterSlot = 0;
			uint8_t OffendingSlot = 0;
			uint64_t HostHash = 0;
			uint64_t PeerHash = 0;
			std::string Detail;
		};

		struct TickWaitMessage {
			uint32_t Tick = 0;
			uint16_t WaitingSlotMask = 0;
		};

		/// Phase 7 deterministic slot control modes (SlotControlOrder).
		/// Human: player slot; AI: deterministic AI controller takeover (CIM_AI + deterministic AI mode);
		/// NoInput: deterministic no-input takeover (controller disabled/frozen). Host slot 0 stays Human.
		enum class SlotControlMode : uint8_t {
			Human = 0,
			AI = 1,
			NoInput = 2,
			Count = 3
		};

		/// Reason carried by a SlotControlOrder (diagnostics/logging only; never changes hash semantics).
		enum class SlotControlReason : uint8_t {
			HostRequest = 0,
			GraceTimeout = 1,
			Departure = 2,
			Count = 3
		};

		/// Phase 7 reliable match control actions (MatchControlOrder / MatchControlRequest).
		enum class MatchControlAction : uint8_t {
			Pause = 0,
			Resume = 1,
			Surrender = 2,
			End = 3,
			Count = 4
		};

		/// Which order kind an OrderAck acknowledges.
		enum class OrderKind : uint8_t {
			SlotControl = 1,
			MatchControl = 2
		};

		/// Client -> host retransmit request for missing ordered input bundles (0x0410).
		struct BundleNackMessage {
			uint32_t FirstTick = 0;
			uint32_t LastTick = 0;
			uint16_t Slot = 0;
			uint16_t Reserved = 0;
		};

		/// Host -> all deterministic slot control order applied at an explicit tick (0x0411).
		struct SlotControlOrderMessage {
			uint32_t EffectiveTick = 0;
			uint8_t Slot = 0;
			uint8_t Mode = 0; //!< SlotControlMode value.
			uint8_t Reason = 0; //!< SlotControlReason value.
			uint8_t Reserved = 0;
			uint32_t OrderSequence = 0; //!< Host monotonic idempotency key (non-zero).
		};

		/// Host -> all reliable tick-barriered match control order (0x0412).
		struct MatchControlOrderMessage {
			uint32_t EffectiveTick = 0;
			uint8_t Action = 0; //!< MatchControlAction value.
			uint8_t SourceSlot = 0;
			uint8_t Reserved = 0;
			uint8_t Reserved2 = 0;
			uint32_t OrderSequence = 0; //!< Host monotonic idempotency key (non-zero).
		};

		/// Client -> host request for a host-issued match control order (0x0413).
		struct MatchControlRequestMessage {
			uint8_t Action = 0; //!< MatchControlAction value.
			uint8_t Slot = 0;
			uint16_t Reserved = 0;
			uint32_t ClientSequence = 0; //!< Non-zero client request sequence (idempotency/logging).
		};

		/// Client -> host acknowledgement for a received SlotControlOrder/MatchControlOrder (0x0414).
		struct OrderAckMessage {
			uint32_t OrderSequence = 0;
			uint8_t Kind = 0; //!< OrderKind value.
			uint8_t Slot = 0;
			uint16_t Reserved = 0;
		};

		/// Input log record types stored inside a bounded (optionally RLE-compressed) chunk.
		enum class InputLogRecordType : uint8_t {
			OrderedBundle = 1,
			SlotControlOrder = 2,
			MatchControlOrder = 3,
			Checksum = 4,
			End = 5
		};

		/// Input log header (magic/version/encoded StartConfig/total ticks).
		struct InputLogHeader {
			StartConfigMessage StartConfig;
			uint32_t TotalTicks = 0; //!< 0 when unknown (end record terminates stream).
		};

		struct InputLogChecksumRecord {
			uint32_t Tick = 0;
			uint64_t Hash = 0;
		};

		struct InputLogEndRecord {
			uint32_t FinalTick = 0;
			uint64_t FinalHash = 0;
		};

		/// One slot entry in the host-authoritative Phase 6 lobby roster.
		struct LobbyRosterEntry {
			uint8_t Slot = 0;
			bool Active = false;
			bool Human = false;
			bool Remote = false;
			bool Ready = false;
			bool Spectator = false;
			uint8_t Team = 0;
			uint8_t ColorIndex = 0;
			std::string PlayerName;
		};

		/// Host-authoritative lobby roster/selection snapshot (LobbyRoster 0x0301, Section 10.1).
		struct LobbyRosterStateMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t Revision = 0;
			bool Started = false;
			bool PasswordRequired = false;
			bool MatchRunning = false;
			uint8_t MaxPlayers = 2;
			uint8_t TotalSlots = 2;
			std::string ActivityType;
			std::string ActivityName;
			std::string ScenarioName;
			std::vector<LobbyRosterEntry> Roster;
		};

		/// Client -> host lobby slot request (LobbyClientUpdate 0x0302, Section 10.2).
		struct LobbyClientUpdateMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint8_t RequestedFlags = 0;
			uint8_t Ready = 0;
			uint8_t Team = 0;
			uint8_t ColorIndex = 0;
			uint8_t Spectator = 0;
			std::string PlayerName;
		};

		/// Host -> client typed lobby error (LobbyError 0x0303, Section 10.3).
		struct LobbyErrorMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			LobbyErrorReason Reason = LobbyErrorReason::InvalidRequest;
			std::string Detail;
		};

		/// Client -> host chat request (ChatSend 0x0701, Section 10.4).
		struct ChatSendMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint8_t Scope = 0;
			uint8_t Reserved = 0;
			std::string Text;
		};

		/// Host -> all/team chat message (ChatMessage 0x0702, Section 10.4).
		struct ChatMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint8_t Scope = 0;
			uint8_t SenderSlot = 0;
			std::string SenderName;
			std::string Text;
		};

		/// Typed mod-sync error codes carried by ModSyncError (0x050B). Unknown values are rejected.
		enum class ModSyncErrorCode : uint8_t {
			None = 0,
			NoSyncableModules = 1,
			LimitsExceeded = 2,
			BadRequest = 3,
			BadPath = 4,
			NotOffered = 5,
			ConsentRequired = 6,
			SessionMismatch = 7,
			FileHashMismatch = 8,
			ChunkHashMismatch = 9,
			SizeMismatch = 10,
			InstallFailed = 11,
			DigestMismatch = 12,
			Timeout = 13,
			Cancelled = 14,
			Declined = 15,
			InternalError = 16,
			Count = 17
		};

		enum class ModSyncResultCode : uint8_t {
			RestartRequired = 0, //!< Mods installed and enabled; restart and rejoin (documented reload fallback).
			Failed = 1,
			Count = 2
		};

		/// Client -> host manifest summary request (0x0501).
		struct ModManifestRequestMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t RequestId = 0;
			uint8_t Flags = 0; //!< Must be 0.
		};

		/// One module summary in ModManifestResponse.
		struct ModManifestModuleSummary {
			uint8_t Kind = c_ModSyncKindOfficial; //!< 0 official, 1 user mod.
			std::string Name;
			ModManifestDigest Digest{};
			uint32_t FileCount = 0;
			uint64_t TotalBytes = 0;
		};

		/// Host -> client manifest summary (0x0502), bounded module list for mismatch diff/UI.
		struct ModManifestResponseMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t RequestId = 0;
			uint32_t ManifestVersion = 1;
			uint8_t Flags = 0; //!< Bit0 truncated (module list cap).
			ModManifestDigest OverallDigest{};
			std::vector<ModManifestModuleSummary> Modules;
		};

		/// One offered module entry in ModSyncOffer.
		struct ModSyncOfferModule {
			uint8_t Kind = c_ModSyncKindUser;
			std::string Name;
			ModManifestDigest Digest{};
			uint32_t FileCount = 0;
			uint64_t TotalBytes = 0;
			bool OverwriteNeeded = false; //!< A differing target module exists (host diff + client check).
		};

		/// Host -> client sync offer (0x0503), sent only after a manifest-mismatch handshake with sync enabled.
		struct ModSyncOfferMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0; //!< Non-zero host-generated sync session id.
			uint32_t OfferId = 0; //!< Non-zero offer id.
			ModManifestDigest HostManifestDigest{};
			ModManifestDigest ClientManifestDigest{};
			uint32_t TotalFiles = 0;
			uint64_t TotalBytes = 0;
			std::vector<ModSyncOfferModule> Modules; //!< 1..c_MaxSyncOfferModules, unique names.
		};

		struct ModSyncFileEntry {
			std::string Path;
			uint64_t Size = 0;
			ModManifestDigest Hash{};
		};

		/// Host -> client file list chunk for one offered module (0x0504).
		struct ModSyncModuleFilesMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string ModuleName;
			uint32_t StartIndex = 0;
			uint32_t TotalCount = 0;
			uint8_t Flags = 0; //!< bit0 = pre-consent preview (StartIndex=0, <=16 entries, actual TotalCount).
			std::vector<ModSyncFileEntry> Files; //!< 1..c_MaxSyncFilesPerListMessage entries (encoded payload <= c_MaxSyncModuleFilesPayloadBytes).
		};

		/// Client -> host accept decision (0x0505); a bit per offered module index (bit i = accept module i).
		struct ModSyncAcceptMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			uint32_t AcceptedMask = 0;
		};

		/// Client -> host explicit decline (0x0506).
		struct ModSyncDeclineMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string Reason;
		};

		/// Client -> host chunk request (0x0507).
		struct ModSyncChunkRequestMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string ModuleName;
			std::string Path;
			uint64_t Offset = 0;
			uint32_t Length = 0;
		};

		/// Host -> client chunk response (0x0508) with per-chunk SHA-256.
		struct ModSyncChunkMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string ModuleName;
			std::string Path;
			uint64_t Offset = 0;
			std::vector<uint8_t> Bytes;
			ModManifestDigest ChunkHash{};
		};

		/// Client -> host per-file completion/progress acknowledgement (0x0509).
		struct ModSyncFileCompleteMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string ModuleName;
			std::string Path;
			ModManifestDigest FileHash{};
		};

		/// Client -> host sync completion with post-install manifest digest (0x050A).
		struct ModSyncCompleteMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			uint8_t Result = 0; //!< 0 ok, 1 failed.
			ModManifestDigest NewManifestDigest{};
			std::string Detail;
		};

		/// Either direction sync error/abort (0x050B).
		struct ModSyncErrorMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			ModSyncErrorCode Code = ModSyncErrorCode::InternalError;
			std::string Detail;
		};

		/// Client -> host explicit per-module overwrite consent (0x050C).
		struct ModSyncOverwriteConsentMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			std::string ModuleName;
			uint8_t Allow = 0; //!< 0 = decline module, 1 = allow overwrite.
		};

		/// Host -> client final sync result (0x050D).
		struct ModSyncResultMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			uint8_t Result = 0; //!< ModSyncResultCode value.
			ModManifestDigest HostManifestDigest{};
			std::string Detail;
		};

		/// Host -> client bounded progress counters (0x050E).
		struct ModSyncProgressMessage {
			uint32_t Magic = c_ProtocolMagic;
			uint16_t ProtocolVersion = c_ProtocolVersion;
			uint32_t SessionId = 0;
			uint32_t FilesVerified = 0;
			uint32_t FilesTotal = 0;
			uint64_t BytesVerified = 0;
			uint64_t BytesTotal = 0;
		};

		/// LAN discovery response payload (UDP type DiscoveryResponse 0x0003, Section 9).
		struct DiscoveryResponse {
			uint8_t Flags = 0; //!< bit0 passwordRequired.
			uint8_t PlayerCount = 1;
			uint8_t MaxPlayers = 2;
			uint16_t GamePort = 0;
			std::string GameVersion;
			std::string HostName;
			std::string ActivityType;
			std::string ActivityName;
			std::string ScenarioName;
			ModManifestDigest ModManifestDigest{};
		};

		/// Fixed input-delay policy decision. Integer arithmetic only; no floats.
		enum class DelayPolicyStatus : uint8_t {
			Ok = 0,
			AboveCap = 1
		};

		struct DelayDecision {
			uint8_t DelayTicks = 0;
			DelayPolicyStatus Status = DelayPolicyStatus::Ok;
		};

		/// Result of comparing a peer checksum report with the host hash.
		struct ChecksumComparison {
			bool Match = false;
			uint32_t Tick = 0;
			uint8_t Slot = 0;
			uint64_t HostHash = 0;
			uint64_t PeerHash = 0;
		};

		enum class DesyncAction : uint8_t {
			None = 0,
			Pause = 1,
			AlreadyPaused = 2
		};

		/// Host admission policy used to validate a HandshakeRequest.
		struct AdmissionPolicy {
			uint16_t ProtocolVersion = c_ProtocolVersion;
			std::string GameVersion;
			std::string ActivityName;
			std::string ScenarioName;
			ModManifestDigest ModManifestDigest{};
			uint8_t CurrentPlayerCount = 0;
			uint8_t MaxPlayers = c_MaxPlayers;
			bool PasswordRequired = false;
			bool RequireEncryption = false; //!< Phase 9: require AEAD control + UDP MAC; reject plaintext clients with EncryptionRequired.
			std::string Password; //!< Phase 9 host password (in memory only; never logged/persisted; zeroized by NetConnection reset).
			bool DeferActivitySelection = false; //!< Phase 6 lobby mode: activity/scenario chosen in lobby, not at handshake.
			bool AllowModSync = false; //!< Phase 8: keep ModMismatch handshakes pending so the host can offer verified mod sync.
			std::optional<HandshakeRejectReason> ForcedReject;
			std::string ForcedRejectDetail; //!< Phase 10: optional visible reject detail used when ForcedReject is set (normalized/truncated to c_MaxRejectDetailBytes by NetConnection::FailWithReject).
		};

		/// Bounds-checked little-endian reader over untrusted bytes. Every read fails closed.
		class NetReader {

		public:
			NetReader(const uint8_t* data, size_t size);
			explicit NetReader(std::span<const uint8_t> data);

			size_t Remaining() const { return m_Size - m_Offset; }
			bool Ok() const { return m_Ok; }
			bool ReadU8(uint8_t& outValue);
			bool ReadU16(uint16_t& outValue);
			bool ReadU32(uint32_t& outValue);
			bool ReadU64(uint64_t& outValue);
			bool ReadBytes(uint8_t* outBuffer, size_t count);
			bool ReadDigest(ModManifestDigest& outDigest);

			/// Reads a str16 field (u16 length LE + UTF-8 bytes), enforcing maxBytes, valid UTF-8, and control stripping.
			bool ReadString(std::string& outValue, size_t maxBytes);

			/// Returns whether the reader is still valid and all bytes were consumed.
			bool ExpectEnd() const { return m_Ok && m_Offset == m_Size; }

		private:
			const uint8_t* m_Data = nullptr;
			size_t m_Size = 0;
			size_t m_Offset = 0;
			bool m_Ok = true;
		};

		/// Little-endian writer for protocol payloads/frames. No untrusted-size allocation.
		class NetWriter {

		public:
			bool WriteU8(uint8_t value);
			bool WriteU16(uint16_t value);
			bool WriteU32(uint32_t value);
			bool WriteU64(uint64_t value);
			bool WriteBytes(const uint8_t* data, size_t count);
			bool WriteDigest(const ModManifestDigest& digest);

			/// Writes a str16 field: valid UTF-8, control characters stripped, rejects strings over maxBytes.
			bool WriteString(std::string_view value, size_t maxBytes);

			const std::vector<uint8_t>& GetData() const { return m_Data; }
			std::vector<uint8_t> TakeData();
			size_t GetSize() const { return m_Data.size(); }
			void Clear() { m_Data.clear(); }

		private:
			std::vector<uint8_t> m_Data;
		};

		/// Integer token-bucket rate limiter (microsecond timestamps, no floats).
		class TokenBucketRateLimiter {

		public:
			TokenBucketRateLimiter(uint32_t burstCapacity = c_DefaultRateLimitBurst, uint32_t refillPerSecond = c_DefaultRateLimitPerSecond);
			bool Consume(uint64_t nowUs, uint32_t cost = 1);

			/// Restores a full burst at the next Consume timestamp, clearing fractional carry and timestamp;
			/// the configured burst capacity and refill rate are preserved.
			void Reset();

		private:
			void Refill(uint64_t nowUs);

			uint32_t m_Capacity = 1;
			uint32_t m_RefillPerSecond = 0;
			uint32_t m_Tokens = 0;
			uint64_t m_LastRefillUs = 0;
			uint64_t m_CarryUnits = 0; //!< Fractional token numerator in 1e-6 token units (always < 1000000).
			bool m_Initialized = false;
		};

		/// Returns monotonic time in microseconds (network timers/RTT only; never simulation).
		uint64_t GetMonotonicTimeMicroseconds();

		/// UTF-8 helpers. Invalid UTF-8 is always rejected.
		bool IsValidUtf8(std::string_view input);
		bool StripControlCharacters(std::string_view input, std::string& outValue);
		bool NormalizeUtf8Text(std::string_view input, size_t maxBytes, std::string& outValue);
		bool NormalizePlayerName(std::string_view input, std::string& outValue);

		/// Reject reason / session state names for diagnostics and user-visible messages.
		const char* HandshakeRejectReasonName(HandshakeRejectReason reason);
		const char* SessionStateName(SessionState state);
		bool IsValidSessionTransition(SessionState from, SessionState to);
		bool AdvanceSessionState(SessionState& state, SessionState next);

		/// Control frame encoding/decoding. Payload length excludes the 6-byte header.
		bool EncodeFrame(uint16_t type, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outFrame);
		bool DecodeFrameHeader(const uint8_t* data, size_t size, uint16_t& outType, uint32_t& outPayloadLength);
		bool IsKnownMessageType(uint16_t type);

		/// Handshake/message payload encode/decode. Decoders require exact payload consumption.
		bool EncodeHandshakeRequestPayload(const HandshakeRequest& request, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeRequestPayload(std::span<const uint8_t> payload, HandshakeRequest& outRequest);
		bool EncodeHandshakeResponsePayload(const HandshakeResponse& response, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeResponsePayload(std::span<const uint8_t> payload, HandshakeResponse& outResponse);
		bool EncodeHandshakeRejectPayload(const HandshakeReject& reject, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeRejectPayload(std::span<const uint8_t> payload, HandshakeReject& outReject);
		bool EncodeHandshakeCapabilitiesPayload(const HandshakeCapabilities& capabilities, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeCapabilitiesPayload(std::span<const uint8_t> payload, HandshakeCapabilities& outCapabilities);
		bool EncodeHandshakeSecurityOfferPayload(const HandshakeSecurityOffer& offer, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeSecurityOfferPayload(std::span<const uint8_t> payload, HandshakeSecurityOffer& outOffer);
		bool EncodeHandshakeAuthPayload(const HandshakeAuth& auth, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeAuthPayload(std::span<const uint8_t> payload, HandshakeAuth& outAuth);
		bool EncodeHandshakeKeyConfirmPayload(const HandshakeKeyConfirm& confirm, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeKeyConfirmPayload(std::span<const uint8_t> payload, HandshakeKeyConfirm& outConfirm);
		bool EncodeHandshakeSecurityAcceptPayload(const HandshakeSecurityAccept& accept, std::vector<uint8_t>& outPayload);
		bool DecodeHandshakeSecurityAcceptPayload(std::span<const uint8_t> payload, HandshakeSecurityAccept& outAccept);
		bool IsHandshakeSecurityMessageType(uint16_t type);
		bool EncodePingPayload(const PingMessage& ping, std::vector<uint8_t>& outPayload);
		bool DecodePingPayload(std::span<const uint8_t> payload, PingMessage& outPing);
		bool EncodePongPayload(const PongMessage& pong, std::vector<uint8_t>& outPayload);
		bool DecodePongPayload(std::span<const uint8_t> payload, PongMessage& outPong);
		bool EncodeDisconnectPayload(const DisconnectMessage& disconnect, std::vector<uint8_t>& outPayload);
		bool DecodeDisconnectPayload(std::span<const uint8_t> payload, DisconnectMessage& outDisconnect);

		/// Admission validation; returns true on accept, false with a typed reason on reject.
		bool ValidateHandshakeRequest(const HandshakeRequest& request, const AdmissionPolicy& policy, HandshakeRejectReason& outReason);

		/// Host-side bounded peer view used by the pending-handshake quota (N2).
		struct PendingHandshakePeer {
			uint32_t AddressNetworkOrder = 0; //!< Peer IPv4 in network byte order.
			bool Established = false; //!< True once the handshake completed (no longer pending).
		};

		/// Result of EvaluatePendingHandshakeQuota.
		struct PendingHandshakeQuota {
			size_t PendingFromAddress = 0; //!< Non-established peers from the candidate address.
			size_t PendingTotal = 0; //!< Non-established peers across all addresses.
			bool Allowed = false; //!< True when accepting one more pending handshake stays within both quotas.
		};

		/// Pure quota evaluation for accepting one more host peer (N2): rejects when the candidate IP
		/// already holds perIpQuota pending (unestablished) peers or the host reaches globalPendingQuota
		/// pending peers. A zero quota disables that limit. Established peers never count as pending, so
		/// already-admitted loopback players do not consume the pending per-IP quota.
		PendingHandshakeQuota EvaluatePendingHandshakeQuota(std::span<const PendingHandshakePeer> peers, uint32_t candidateAddressNetworkOrder, size_t perIpQuota, size_t globalPendingQuota = 0);

		/// UDP packet encoding/decoding. Payload max 1200 bytes; total packet max 1212 bytes.
		bool EncodeUdpPacket(uint16_t type, uint32_t sessionToken, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outPacket);
		bool DecodeUdpPacket(std::span<const uint8_t> packet, UdpHeader& outHeader, const uint8_t*& outPayload, size_t& outPayloadSize);
		bool IsKnownUdpMessageType(uint16_t type);

		/// UDP input bundle encode/decode. Layout: [u32 tick][u16 slotMask][u8 frameCount][u8 reserved][48*N frames].
		bool EncodeInputBundlePayload(const InputBundle& bundle, std::vector<uint8_t>& outPayload);
		bool DecodeInputBundlePayload(std::span<const uint8_t> payload, InputBundle& outBundle);

		/// Phase 9 secure UDP input payload layout: [u8 direction][u8 slot][u32 tick][32 mac][inner bundle payload].
		bool EncodeSecureInputPayload(uint8_t direction, uint8_t slot, uint32_t tick, const uint8_t mac[c_SecureUdpMacBytes], const uint8_t* innerPayload, size_t innerSize, std::vector<uint8_t>& outPayload);
		bool DecodeSecureInputPayload(std::span<const uint8_t> payload, uint8_t& outDirection, uint8_t& outSlot, uint32_t& outTick, const uint8_t*& outMac, const uint8_t*& outInnerPayload, size_t& outInnerSize);

		/// Pure bundle validation helpers (no transport dependencies).
		uint8_t GetInputBundleFrameCount(const InputBundle& bundle);
		bool ValidateInputBundleStructure(const InputBundle& bundle, InputBundleRejectReason& outReason);
		bool ValidateInputBundleFromPeer(const InputBundle& bundle, uint8_t peerAssignedSlot, uint16_t rosterHumanMask, uint32_t minTickInclusive, uint32_t maxTickInclusive, InputBundleRejectReason& outReason);
		bool ValidateOrderedBundleFromHost(const InputBundle& bundle, uint16_t expectedHumanMask, uint32_t expectedTick, InputBundleRejectReason& outReason);
		bool IsTickInWindow(uint32_t tick, uint32_t minTickInclusive, uint32_t maxTickInclusive);
		const char* InputBundleRejectReasonName(InputBundleRejectReason reason);
		uint16_t GetHumanSlotMask(const std::vector<RosterEntry>& roster);

		/// Input-delay policy: integer RTT/jitter -> fixed D ticks or typed above-cap rejection.
		DelayDecision EvaluateInputDelay(uint32_t rttMicroseconds, uint32_t jitterMicroseconds, bool hasRttSample);
		const char* DelayPolicyStatusName(DelayPolicyStatus status);

		/// Match control payload encode/decode (0x0401-0x0407), all bounds-checked and exact-consumption.
		bool EncodeStartConfigPayload(const StartConfigMessage& config, std::vector<uint8_t>& outPayload);
		bool DecodeStartConfigPayload(std::span<const uint8_t> payload, StartConfigMessage& outConfig);
		bool EncodeStartReadyPayload(const StartReadyMessage& ready, std::vector<uint8_t>& outPayload);
		bool DecodeStartReadyPayload(std::span<const uint8_t> payload, StartReadyMessage& outReady);
		bool EncodeStartAckPayload(const StartAckMessage& ack, std::vector<uint8_t>& outPayload);
		bool DecodeStartAckPayload(std::span<const uint8_t> payload, StartAckMessage& outAck);
		bool EncodeChecksumReportPayload(const ChecksumReportMessage& report, std::vector<uint8_t>& outPayload);
		bool DecodeChecksumReportPayload(std::span<const uint8_t> payload, ChecksumReportMessage& outReport);
		bool EncodeDesyncNoticePayload(const DesyncNotice& notice, std::vector<uint8_t>& outPayload);
		bool DecodeDesyncNoticePayload(std::span<const uint8_t> payload, DesyncNotice& outNotice);
		bool EncodeTickWaitPayload(const TickWaitMessage& wait, std::vector<uint8_t>& outPayload);
		bool DecodeTickWaitPayload(std::span<const uint8_t> payload, TickWaitMessage& outWait);

		/// Phase 7 hardening payload encode/decode (0x0410-0x0414), exact-consumption and bounds-checked.
		bool EncodeBundleNackPayload(const BundleNackMessage& nack, std::vector<uint8_t>& outPayload);
		bool DecodeBundleNackPayload(std::span<const uint8_t> payload, BundleNackMessage& outNack);
		bool EncodeSlotControlOrderPayload(const SlotControlOrderMessage& order, std::vector<uint8_t>& outPayload);
		bool DecodeSlotControlOrderPayload(std::span<const uint8_t> payload, SlotControlOrderMessage& outOrder);
		bool EncodeMatchControlOrderPayload(const MatchControlOrderMessage& order, std::vector<uint8_t>& outPayload);
		bool DecodeMatchControlOrderPayload(std::span<const uint8_t> payload, MatchControlOrderMessage& outOrder);
		bool EncodeMatchControlRequestPayload(const MatchControlRequestMessage& request, std::vector<uint8_t>& outPayload);
		bool DecodeMatchControlRequestPayload(std::span<const uint8_t> payload, MatchControlRequestMessage& outRequest);
		bool EncodeOrderAckPayload(const OrderAckMessage& ack, std::vector<uint8_t>& outPayload);
		bool DecodeOrderAckPayload(std::span<const uint8_t> payload, OrderAckMessage& outAck);

		const char* SlotControlModeName(SlotControlMode mode);
		const char* MatchControlActionName(MatchControlAction action);
		uint32_t ComputeOrderEffectiveTick(uint32_t nextRelevantTick, uint32_t marginTicks = c_OrderEffectiveTickMarginTicks);
		bool IsOrderEffectiveTickInWindow(uint32_t effectiveTick, uint32_t nextSimTick, uint32_t lookaheadTicks = c_MaxOrderEffectiveAheadTicks);

		/// Pure tick-barrier ack evaluation. Timeout never returns Apply: the host must drop non-acking
		/// peers (drop their bits from requiredMask on the next poll) before applying the order.
		enum class OrderBarrierDecision : uint8_t {
			Wait = 0,
			Apply = 1,
			Timeout = 2
		};
		OrderBarrierDecision EvaluateOrderBarrier(uint16_t ackMask, uint16_t requiredMask, uint64_t elapsedUs, uint64_t timeoutMs = c_OrderBarrierTimeoutMs);

		/// Input log format helpers (pure, bounded; no compression dependency).
		bool EncodeInputLogHeader(const InputLogHeader& header, std::vector<uint8_t>& outBytes);
		bool DecodeInputLogHeader(std::span<const uint8_t> bytes, InputLogHeader& outHeader, size_t& outConsumed);
		bool EncodeInputLogChecksumRecord(const InputLogChecksumRecord& record, std::vector<uint8_t>& outPayload);
		bool DecodeInputLogChecksumRecord(std::span<const uint8_t> payload, InputLogChecksumRecord& outRecord);
		bool EncodeInputLogEndRecord(const InputLogEndRecord& record, std::vector<uint8_t>& outPayload);
		bool DecodeInputLogEndRecord(std::span<const uint8_t> payload, InputLogEndRecord& outRecord);
		bool EncodeInputLogRecord(InputLogRecordType type, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outRecord);
		bool DecodeInputLogRecordHeader(std::span<const uint8_t> data, uint8_t& outType, uint16_t& outPayloadLength, size_t& outHeaderBytes);
		bool CompressInputLogChunkRle(const uint8_t* data, size_t size, std::vector<uint8_t>& outCompressed);
		bool DecompressInputLogChunkRle(std::span<const uint8_t> compressed, size_t expectedSize, std::vector<uint8_t>& outData);
		bool EncodeInputLogChunkHeader(bool compressed, uint32_t uncompressedSize, uint32_t storedSize, std::vector<uint8_t>& outHeader);
		bool DecodeInputLogChunkHeader(std::span<const uint8_t> data, bool& outCompressed, uint32_t& outUncompressedSize, uint32_t& outStoredSize);

		/// Pure checksum comparison / desync pause-order helpers.
		bool IsChecksumTickInWindow(uint32_t checksumTick, uint32_t completedSimTicks);
		bool CompareChecksumReports(uint32_t checksumTick, uint8_t peerSlot, uint64_t hostHash, uint64_t peerHash, ChecksumComparison& outComparison);
		DesyncAction EvaluateDesyncPause(uint32_t checksumTick, uint64_t hostHash, uint8_t hostSlot, uint8_t peerSlot, uint64_t peerHash, bool alreadyDesynced, DesyncNotice& outNotice);

		/// Returns whether the message type is a Phase 5 match-control message queued by NetConnection.
		bool IsMatchControlMessageType(uint16_t type);

		/// Returns whether the message type is a Phase 6 lobby/chat message queued by NetConnection.
		bool IsLobbyControlMessageType(uint16_t type);

		/// Returns whether the message type is a Phase 8 mod-manifest/mod-sync control message (0x0501-0x050E),
		/// accepted in Handshaking (pending sync) as well as Established, queued by NetConnection.
		bool IsModSyncControlMessageType(uint16_t type);

		/// Phase 8 mod-manifest/mod-sync payload encode/decode (exact consumption, bounds-checked).
		/// Module names/relative paths are validated with ModSync rules; session ids are non-zero.
		bool EncodeModManifestRequestPayload(const ModManifestRequestMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModManifestRequestPayload(std::span<const uint8_t> payload, ModManifestRequestMessage& outMessage);
		bool EncodeModManifestResponsePayload(const ModManifestResponseMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModManifestResponsePayload(std::span<const uint8_t> payload, ModManifestResponseMessage& outMessage);
		bool EncodeModSyncOfferPayload(const ModSyncOfferMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncOfferPayload(std::span<const uint8_t> payload, ModSyncOfferMessage& outMessage);
		bool EncodeModSyncModuleFilesPayload(const ModSyncModuleFilesMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncModuleFilesPayload(std::span<const uint8_t> payload, ModSyncModuleFilesMessage& outMessage);
		bool EncodeModSyncAcceptPayload(const ModSyncAcceptMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncAcceptPayload(std::span<const uint8_t> payload, ModSyncAcceptMessage& outMessage);
		bool EncodeModSyncDeclinePayload(const ModSyncDeclineMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncDeclinePayload(std::span<const uint8_t> payload, ModSyncDeclineMessage& outMessage);
		bool EncodeModSyncChunkRequestPayload(const ModSyncChunkRequestMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncChunkRequestPayload(std::span<const uint8_t> payload, ModSyncChunkRequestMessage& outMessage);
		bool EncodeModSyncChunkPayload(const ModSyncChunkMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncChunkPayload(std::span<const uint8_t> payload, ModSyncChunkMessage& outMessage);
		bool EncodeModSyncFileCompletePayload(const ModSyncFileCompleteMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncFileCompletePayload(std::span<const uint8_t> payload, ModSyncFileCompleteMessage& outMessage);
		bool EncodeModSyncCompletePayload(const ModSyncCompleteMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncCompletePayload(std::span<const uint8_t> payload, ModSyncCompleteMessage& outMessage);
		bool EncodeModSyncErrorPayload(const ModSyncErrorMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncErrorPayload(std::span<const uint8_t> payload, ModSyncErrorMessage& outMessage);
		bool EncodeModSyncOverwriteConsentPayload(const ModSyncOverwriteConsentMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncOverwriteConsentPayload(std::span<const uint8_t> payload, ModSyncOverwriteConsentMessage& outMessage);
		bool EncodeModSyncResultPayload(const ModSyncResultMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncResultPayload(std::span<const uint8_t> payload, ModSyncResultMessage& outMessage);
		bool EncodeModSyncProgressPayload(const ModSyncProgressMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeModSyncProgressPayload(std::span<const uint8_t> payload, ModSyncProgressMessage& outMessage);
		const char* ModSyncErrorCodeName(ModSyncErrorCode code);
		const char* ModSyncResultCodeName(ModSyncResultCode code);

		/// Returns whether the UDP message type is a discovery query/response.
		bool IsDiscoveryUdpMessageType(uint16_t type);

		/// Validates/strips a chat message: valid UTF-8, controls stripped, <=240 bytes, non-empty.
		bool NormalizeChatText(std::string_view input, std::string& outValue);
		bool IsValidChatScope(uint8_t scopeValue);

		/// Phase 6 lobby/chat payload encode/decode (exact consumption, bounds-checked).
		bool EncodeLobbyRosterPayload(const LobbyRosterStateMessage& state, std::vector<uint8_t>& outPayload);
		bool DecodeLobbyRosterPayload(std::span<const uint8_t> payload, LobbyRosterStateMessage& outState);
		bool EncodeLobbyClientUpdatePayload(const LobbyClientUpdateMessage& update, std::vector<uint8_t>& outPayload);
		bool DecodeLobbyClientUpdatePayload(std::span<const uint8_t> payload, LobbyClientUpdateMessage& outUpdate);
		bool EncodeLobbyErrorPayload(const LobbyErrorMessage& error, std::vector<uint8_t>& outPayload);
		bool DecodeLobbyErrorPayload(std::span<const uint8_t> payload, LobbyErrorMessage& outError);
		bool EncodeChatSendPayload(const ChatSendMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeChatSendPayload(std::span<const uint8_t> payload, ChatSendMessage& outMessage);
		bool EncodeChatMessagePayload(const ChatMessage& message, std::vector<uint8_t>& outPayload);
		bool DecodeChatMessagePayload(std::span<const uint8_t> payload, ChatMessage& outMessage);
		bool EncodeDiscoveryResponsePayload(const DiscoveryResponse& response, std::vector<uint8_t>& outPayload);
		bool DecodeDiscoveryResponsePayload(std::span<const uint8_t> payload, DiscoveryResponse& outResponse);

		/// Pure Phase 6 lobby helpers (no Data/PresetMan required; PlayerColorTable lives in System).
		const char* LobbyErrorReasonName(LobbyErrorReason reason);
		int ResolveLobbyColorIndex(uint16_t usedColorMask, int requestedColorIndex);
		bool ValidateLobbyRoster(const LobbyRosterStateMessage& state);
		bool ValidateLobbyClientUpdate(const LobbyClientUpdateMessage& update);
		/// Applies a client slot request. Host slot 0 requires hostAuthority=true; no-op requests leave
		/// state/Revision untouched and return true. outError is set only on rejection.
		bool ApplyLobbyClientUpdate(LobbyRosterStateMessage& state, uint8_t slot, const LobbyClientUpdateMessage& update, LobbyErrorReason& outError, bool hostAuthority = false);

		/// Returns whether a network-order IPv4 address is private (RFC1918) or loopback (127/8).
		/// Used to restrict LAN discovery responders to local/private sources.
		bool IsPrivateOrLoopbackIPv4(uint32_t networkOrderAddress);

	} // namespace NetProtocol

} // namespace RTE
