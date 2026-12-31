#pragma once

#include "NetCrypto.h"
#include "NetProtocol.h"
#include "NetSocket.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace RTE {

	/// TCP control connection state machine with bounds-checked frame reassembly, handshake admission,
	/// heartbeat/RTT tracking, rate limiting, bounded send queue, and token-bound UDP input endpoint.
	/// No GUI/gameplay dependencies; suitable for polling from headless tests and MultiplayerMan.
	class NetConnection {

	public:
		enum class State : uint8_t {
			Created = 0,
			Handshaking,
			Established,
			Rejected,
			TimedOut,
			RateLimited,
			ProtocolError,
			Closing,
			Closed
		};

		enum class UdpReceiveStatus : uint8_t {
			None = 0,
			Received,
			RejectedMalformed,
			RejectedUnknownType,
			RejectedToken,
			RejectedSource,
			Error
		};

		/// Phase 9 token-bound UDP MAC and anti-replay verification outcome.
		enum class UdpSecurityStatus : uint8_t {
			Ok = 0,
			NotSecure,
			WrongDirection,
			WrongSlot,
			BadMac,
			ReplayOrTooOld
		};

		NetConnection();
		~NetConnection();
		NetConnection(const NetConnection&) = delete;
		NetConnection& operator=(const NetConnection&) = delete;
		NetConnection(NetConnection&&) = delete;
		NetConnection& operator=(NetConnection&&) = delete;

		/// Connects a non-blocking TCP client control socket with a bounded connect timeout (ms).
		bool Connect(const NetAddress& remoteAddress, uint32_t timeoutMs = static_cast<uint32_t>(NetProtocol::c_ConnectTimeoutMs));

		/// Adopts an accepted TCP socket as a host-side connection awaiting a handshake request.
		void AttachAcceptedSocket(std::unique_ptr<NetSocket> socket, const NetAddress& remoteAddress = NetAddress());

		/// Configures host-side admission policy and response identity (call after AttachAcceptedSocket and before Update).
		void ConfigureHostHandshake(const NetProtocol::AdmissionPolicy& policy, uint8_t assignedSlot, uint32_t sessionToken, uint16_t udpPort, uint64_t hostNonce);

		/// Sends the HandshakeRequest on a connected client connection (state must be Handshaking).
		bool SendHandshakeRequest(const NetProtocol::HandshakeRequest& request);

		/// Phase 9: sets the client password used for challenge-response proof (in-memory only, zeroized on close/reset).
		void SetClientPassword(const std::string& password);

		/// Phase 9: sends HandshakeCapabilities before HandshakeRequest (plaintext, Handshaking only).
		bool SendHandshakeCapabilities(uint16_t flags = NetProtocol::c_SecuritySupportedCapabilities, uint16_t cryptoSuite = NetProtocol::c_SupportedCryptoSuite);

		/// Phase 9: true after AEAD control keys are active (all subsequent TCP frames encrypted/authenticated).
		bool IsSecureControlActive() const { return m_SecureControlActive; }
		bool IsSecureSession() const { return m_SecureSession; }
		bool WasPasswordAuthenticated() const { return m_PasswordAuthenticated; }
		bool IsSecurityHandshakeActive() const { return m_SecurityHandshakeActive || m_SecurityOfferSent || m_SecurityOfferReceived || m_SecureControlActive; }
		bool IsPasswordRequiredByHost() const { return m_SecurityPasswordRequired; }
		bool IsEncryptionRequiredByHost() const { return m_SecurityEncryptionRequired; }
		uint16_t GetNegotiatedCryptoSuite() const { return (m_SecureControlActive && m_SecureSession) ? NetProtocol::c_SupportedCryptoSuite : 0; }

		/// Resets the process-wide password authentication attempt rate limiter (tests/diagnostics only).
		static void ResetAuthAttemptRateLimiter();
		uint8_t GetOutboundUdpDirection() const { return m_IsHost ? NetProtocol::c_UdpDirectionHostToClient : NetProtocol::c_UdpDirectionClientToHost; }
		uint8_t GetInboundUdpDirection() const { return m_IsHost ? NetProtocol::c_UdpDirectionClientToHost : NetProtocol::c_UdpDirectionHostToClient; }

		/// Phase 9: computes the token-bound UDP MAC for an outbound input payload (secure sessions only).
		bool ComputeOutboundUdpMac(uint32_t tick, const uint8_t* payload, size_t payloadSize, uint8_t outMac[NetProtocol::c_SecureUdpMacBytes]) const;

		/// Phase 9: verifies an inbound secure UDP payload MAC (constant time) and enforces the
		/// anti-replay tick window (64 ticks). Records the tick on success.
		UdpSecurityStatus VerifyInboundUdp(uint32_t tick, const uint8_t* payload, size_t payloadSize, const uint8_t mac[NetProtocol::c_SecureUdpMacBytes]);

		/// Polls the connection using the current monotonic clock.
		void Update();

		/// Polls the connection using an explicit monotonic microsecond timestamp.
		void UpdateAt(uint64_t nowUs);

		/// Queues one framed control message, enforcing the bounded pending send queue.
		bool SendControlMessage(uint16_t messageType, const uint8_t* payload, size_t payloadSize);
		bool SendControlMessage(uint16_t messageType, const std::vector<uint8_t>& payload);

		/// Pops one queued application message (reserved for future control message types).
		bool PopMessage(uint16_t& outType, std::vector<uint8_t>& outPayload);

		/// Sends a Ping control message with the given sequence; RTT/jitter update on Pong.
		bool SendPing(uint32_t sequence);

		/// Status getters.
		State GetState() const { return m_State; }
		bool IsEstablished() const { return m_State == State::Established; }
		bool IsClosed() const { return m_State == State::Closed || m_State == State::Rejected || m_State == State::TimedOut || m_State == State::RateLimited || m_State == State::ProtocolError; }
		uint8_t GetAssignedSlot() const { return m_AssignedSlot; }
		uint32_t GetSessionToken() const { return m_SessionToken; }
		uint16_t GetUdpPort() const { return m_UdpPort; }
		uint64_t GetHostNonce() const { return m_HostNonce; }
		NetProtocol::HandshakeRejectReason GetRejectReason() const { return m_RejectReason; }
		bool HasReject() const { return m_HasReject; }
		const std::string& GetRejectDetail() const { return m_RejectDetail; }
		/// Phase 8: host kept a ModMismatch handshake pending for mod-sync negotiation (state stays Handshaking).
		bool IsModSyncPending() const { return m_ModSyncPending; }
		const NetProtocol::ModManifestDigest& GetRemoteManifestDigest() const { return m_RemoteManifestDigest; }
		/// Resets the handshake timeout window (used while pending mod sync / sync progress is active).
		void ExtendHandshakeTimeout(uint64_t timeoutMs);
		const std::string& GetRemotePlayerName() const { return m_RemotePlayerName; }
		const NetAddress& GetRemoteAddress() const { return m_RemoteAddress; }
		uint32_t GetRttMicroseconds() const { return m_RttMicroseconds; }
		uint32_t GetJitterMicroseconds() const { return m_JitterMicroseconds; }
		bool HasRttSample() const { return m_HasRttSample; }
		bool HasOutstandingPing() const { return m_HasOutstandingPing; }
		size_t GetPendingSendBytes() const { return m_SendBuffer.size() - m_SendOffset; }

		/// Binds a local UDP socket for the input lane (port 0 picks an ephemeral port; default matches 47600).
		bool BindUdpSocket(uint16_t localPort, bool reuseAddress = true);
		uint16_t GetLocalUdpPort() const { return m_LocalUdpPort; }

		/// Binds the accepted UDP endpoint to a peer IPv4 endpoint and session token (requires Established state).
		/// v1 LAN model: peer is the client's TCP source IP at the fixed UDP port 47600; see NET-PROTOCOL.md Section 8.
		bool BindUdpEndpoint(const NetAddress& peerAddress, uint32_t sessionToken);
		bool HasUdpEndpointBinding() const { return m_UdpEndpointBound; }
		const NetAddress& GetUdpPeerAddress() const { return m_UdpPeerAddress; }

		/// Legacy plaintext UDP helper (Phase 4/5 tests): sends one UDP input packet with the bound session
		/// token. Fails closed (returns false) once a secure session is active; secure sessions use
		/// ComputeOutboundUdpMac/VerifyInboundUdp with the token-bound InputPacketSecure layout instead.
		bool SendUdpMessage(uint16_t udpType, const uint8_t* payload, size_t payloadSize);

		/// Legacy plaintext UDP helper: polls one UDP datagram, validating header bounds, known type,
		/// session token, and source endpoint. Returns UdpReceiveStatus::Error when a secure session is
		/// active (secure UDP is handled by MultiplayerMan via VerifyInboundUdp).
		UdpReceiveStatus PollUdp(uint16_t& outType, std::vector<uint8_t>& outPayload);

		/// Bounded timeout/rate-limit configuration (defaults from NetProtocol; tests use short values).
		void SetHandshakeTimeoutMs(uint64_t timeoutMs);
		void SetHeartbeatTimeoutMs(uint64_t timeoutMs);
		void SetHeartbeatIntervalMs(uint64_t intervalMs);
		void SetInboundRateLimit(uint32_t burstCapacity, uint32_t refillPerSecond);
		void SetMaxPendingSendBytes(size_t maxBytes);

		/// Attempts a clean disconnect (flush best-effort, bounded by the closing timeout).
		void RequestDisconnect(uint8_t reason = 0, const std::string& detail = std::string());

		/// Immediately closes TCP/UDP sockets and clears buffers (sets state Closed).
		void Close();

	private:
		struct QueuedMessage {
			uint16_t Type = 0;
			std::vector<uint8_t> Payload;
		};

		bool IsActiveState() const { return m_State == State::Handshaking || m_State == State::Established; }
		void ResetBuffers();
		void ResetStreamBuffers();
		void ResetSessionState();
		void ClearSessionIdentity();
		void ClearUdpEndpoint();
		void ClearTransientState();
		void ClearSecurityState();
		void WipePasswords();
		void CloseTcpSocket();
		bool ConsumeAuthAttempt(uint64_t nowUs);
		bool BuildOutboundFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outFrame);
		bool AppendFrameToSendBuffer(const std::vector<uint8_t>& frame);
		bool EnqueueFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize);
		void FlushSend();
		bool PollSocket(uint64_t nowUs);
		bool ProcessFrames(uint64_t nowUs);
		bool ProcessEncryptedFrame(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool ProcessFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeRequest(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeResponse(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeReject(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeCapabilities(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeSecurityOffer(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeAuth(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeKeyConfirm(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeSecurityAccept(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		std::vector<uint8_t> BuildSecurityContext() const;
		std::vector<uint8_t> BuildAuthContext() const;
		bool ComputeKeyConfirmation(const NetCrypto::Key& key, const char domain[8], NetCrypto::Digest& outTag) const;
		bool DeriveKeysFromShared(const NetCrypto::Key& sharedKey);
		bool HandlePing(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandlePong(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleDisconnect(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		void UpdateTimeouts(uint64_t nowUs);
		void FailWithReject(NetProtocol::HandshakeRejectReason reason, const std::string& detail, State finalState, uint64_t nowUs);
		bool SendPingAt(uint32_t sequence, uint64_t nowUs);

		State m_State = State::Created;
		std::unique_ptr<NetSocket> m_Socket;
		NetAddress m_RemoteAddress;
		bool m_IsHost = false;

		NetProtocol::AdmissionPolicy m_AdmissionPolicy;
		uint8_t m_AssignedSlot = 0;
		uint32_t m_SessionToken = 0;
		uint16_t m_UdpPort = NetProtocol::c_DefaultPort;
		uint64_t m_HostNonce = 0;

		NetProtocol::HandshakeRejectReason m_RejectReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		bool m_HasReject = false;
		std::string m_RejectDetail;
		std::string m_RemotePlayerName; //!< Player name from an accepted handshake request (host side).
		std::string m_RemoteActivityName; //!< Activity name from the peer HandshakeRequest (host side, transcript binding).
		std::string m_RemoteScenarioName; //!< Scenario name from the peer HandshakeRequest (host side, transcript binding).
		std::string m_SentPlayerName; //!< Player name sent in our HandshakeRequest (client side, transcript binding).
		std::string m_SentActivityName; //!< Activity name sent in our HandshakeRequest (client side, transcript binding).
		std::string m_SentScenarioName; //!< Scenario name sent in our HandshakeRequest (client side, transcript binding).
		NetProtocol::ModManifestDigest m_RemoteManifestDigest{}; //!< Manifest digest from the peer HandshakeRequest (Host).
		bool m_ModSyncPending = false; //!< Host awaiting mod-sync negotiation for a ModMismatch handshake.
		uint8_t m_ModSyncAttempts = 0; //!< Bounded ModMismatch pending retries (fails closed after 2).

		std::vector<uint8_t> m_ReceiveBuffer;
		std::vector<uint8_t> m_SendBuffer;
		size_t m_SendOffset = 0;
		size_t m_MaxPendingSendBytes = NetProtocol::c_MaxSendQueueBytes;
		std::vector<QueuedMessage> m_InboundQueue;
		size_t m_InboundQueueBytes = 0;

		uint64_t m_StateStartUs = 0;
		uint64_t m_LastReceiveUs = 0;
		uint64_t m_NextHeartbeatUs = 0;
		uint64_t m_HandshakeTimeoutUs = NetProtocol::c_HandshakeTimeoutMs * 1000ULL;
		uint64_t m_HeartbeatTimeoutUs = NetProtocol::c_HeartbeatTimeoutMs * 1000ULL;
		uint64_t m_HeartbeatIntervalUs = NetProtocol::c_HeartbeatIntervalMs * 1000ULL;
		uint64_t m_ClosingTimeoutUs = NetProtocol::c_ClosingTimeoutMs * 1000ULL;

		uint32_t m_RttMicroseconds = 0;
		uint32_t m_JitterMicroseconds = 0;
		bool m_HasRttSample = false;
		uint32_t m_NextPingSequence = 1;
		uint32_t m_LastPingSequence = 0;
		uint64_t m_LastPingSentUs = 0;
		bool m_HasOutstandingPing = false;

		NetProtocol::TokenBucketRateLimiter m_RateLimiter;

		std::unique_ptr<NetSocket> m_UdpSocket;
		NetAddress m_UdpPeerAddress;
		uint32_t m_UdpSessionToken = 0;
		bool m_UdpEndpointBound = false;
		uint16_t m_LocalUdpPort = 0;

		// Phase 9 tournament transport security state.
		bool m_PeerCapabilitiesReceived = false;
		uint16_t m_PeerCapabilitiesFlags = 0;
		uint16_t m_PeerCryptoSuite = 0;
		bool m_SecurityOfferSent = false;
		bool m_SecurityOfferReceived = false;
		bool m_SecurityAuthReceived = false;
		bool m_SecurityHandshakeActive = false;
		bool m_SecureSession = false;
		bool m_SecureControlActive = false;
		bool m_PasswordAuthenticated = false;
		bool m_SecurityPasswordRequired = false;
		bool m_SecurityEncryptionRequired = false;
		bool m_ClientSecurityKeysDerived = false;
		bool m_ClientPasswordSentProof = false;
		uint16_t m_LocalCapabilitiesFlags = 0;
		uint64_t m_ClientNonce = 0;
		std::string m_ClientPassword;
		std::vector<uint8_t> m_SecurityContext;
		std::array<uint8_t, 32> m_HostChallenge{};
		NetCrypto::PublicKey m_LocalEphemeralPublic{};
		NetCrypto::SecretKey m_LocalEphemeralSecret{};
		NetCrypto::PublicKey m_PeerEphemeralPublic{};
		NetCrypto::Key m_TxKey{};
		NetCrypto::Key m_RxKey{};
		NetCrypto::Key m_TxUdpMacKey{};
		NetCrypto::Key m_RxUdpMacKey{};
		uint64_t m_TxSequence = 1;
		uint64_t m_RxSequence = 1;
		uint32_t m_UdpReplayHighest = 0;
		uint64_t m_UdpReplayBitmap = 0;
		bool m_UdpHasReplayHighest = false;
	};

} // namespace RTE
