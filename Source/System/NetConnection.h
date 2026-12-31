#pragma once

#include "NetProtocol.h"
#include "NetSocket.h"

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

		/// Sends one UDP input packet with the bound session token.
		bool SendUdpMessage(uint16_t udpType, const uint8_t* payload, size_t payloadSize);

		/// Polls one UDP datagram, validating header bounds, known type, session token, and source endpoint.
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
		void CloseTcpSocket();
		bool EnqueueFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize);
		void FlushSend();
		bool PollSocket(uint64_t nowUs);
		bool ProcessFrames(uint64_t nowUs);
		bool ProcessFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeRequest(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeResponse(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
		bool HandleHandshakeReject(const uint8_t* payload, size_t payloadSize, uint64_t nowUs);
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
	};

} // namespace RTE
