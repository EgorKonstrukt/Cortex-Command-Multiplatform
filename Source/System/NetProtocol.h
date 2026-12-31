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
		inline constexpr uint16_t c_ProtocolVersion = 1; //!< Protocol version.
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

		/// Control-lane message type IDs (u16 LE). See .context/NET-PROTOCOL.md Section 3.
		enum class MessageType : uint16_t {
			Invalid = 0x0000,
			HandshakeRequest = 0x0101,
			HandshakeResponse = 0x0102,
			HandshakeReject = 0x0103,
			Ping = 0x0201,
			Pong = 0x0202,
			Disconnect = 0x0203,
			StartConfig = 0x0401,
			StartReady = 0x0402,
			StartAck = 0x0403,
			ChecksumReport = 0x0404,
			DesyncReport = 0x0405,
			DesyncPause = 0x0406,
			TickWait = 0x0407
		};

		/// UDP input-lane message type IDs (u16 LE).
		enum class UdpMessageType : uint16_t {
			Invalid = 0x0000,
			InputPacket = 0x0001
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
			Count = 11
		};

		/// Lobby/session state machine states. See NET-PROTOCOL.md Section 6.2.
		enum class SessionState : uint8_t {
			Idle = 0,
			WaitingForConfig = 1,
			ConfigAck = 2,
			Ready = 3,
			Started = 4
		};

		/// 32-byte mod-manifest digest placeholder (all zero until Phase 8 replaces the contents).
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
			std::optional<HandshakeRejectReason> ForcedReject;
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
		bool EncodePingPayload(const PingMessage& ping, std::vector<uint8_t>& outPayload);
		bool DecodePingPayload(std::span<const uint8_t> payload, PingMessage& outPing);
		bool EncodePongPayload(const PongMessage& pong, std::vector<uint8_t>& outPayload);
		bool DecodePongPayload(std::span<const uint8_t> payload, PongMessage& outPong);
		bool EncodeDisconnectPayload(const DisconnectMessage& disconnect, std::vector<uint8_t>& outPayload);
		bool DecodeDisconnectPayload(std::span<const uint8_t> payload, DisconnectMessage& outDisconnect);

		/// Admission validation; returns true on accept, false with a typed reason on reject.
		bool ValidateHandshakeRequest(const HandshakeRequest& request, const AdmissionPolicy& policy, HandshakeRejectReason& outReason);

		/// UDP packet encoding/decoding. Payload max 1200 bytes; total packet max 1212 bytes.
		bool EncodeUdpPacket(uint16_t type, uint32_t sessionToken, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outPacket);
		bool DecodeUdpPacket(std::span<const uint8_t> packet, UdpHeader& outHeader, const uint8_t*& outPayload, size_t& outPayloadSize);
		bool IsKnownUdpMessageType(uint16_t type);

		/// UDP input bundle encode/decode. Layout: [u32 tick][u16 slotMask][u8 frameCount][u8 reserved][48*N frames].
		bool EncodeInputBundlePayload(const InputBundle& bundle, std::vector<uint8_t>& outPayload);
		bool DecodeInputBundlePayload(std::span<const uint8_t> payload, InputBundle& outBundle);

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

		/// Pure checksum comparison / desync pause-order helpers.
		bool IsChecksumTickInWindow(uint32_t checksumTick, uint32_t completedSimTicks);
		bool CompareChecksumReports(uint32_t checksumTick, uint8_t peerSlot, uint64_t hostHash, uint64_t peerHash, ChecksumComparison& outComparison);
		DesyncAction EvaluateDesyncPause(uint32_t checksumTick, uint64_t hostHash, uint8_t hostSlot, uint8_t peerSlot, uint64_t peerHash, bool alreadyDesynced, DesyncNotice& outNotice);

		/// Returns whether the message type is a Phase 5 match-control message queued by NetConnection.
		bool IsMatchControlMessageType(uint16_t type);

	} // namespace NetProtocol

} // namespace RTE
