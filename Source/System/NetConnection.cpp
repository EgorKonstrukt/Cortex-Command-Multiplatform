#include "NetConnection.h"

#include <algorithm>
#include <limits>
#include <span>
#include <utility>

namespace RTE {

	NetConnection::NetConnection() = default;

	NetConnection::~NetConnection() {
		Close();
	}

	void NetConnection::ResetBuffers() {
		ResetStreamBuffers();
		m_InboundQueue.clear();
		m_InboundQueueBytes = 0;
	}

	void NetConnection::ResetStreamBuffers() {
		m_ReceiveBuffer.clear();
		m_SendBuffer.clear();
		m_SendOffset = 0;
	}

	void NetConnection::ClearSessionIdentity() {
		// Session identity is cleared on close/terminal transitions; reject diagnostics remain readable.
		m_AssignedSlot = 0;
		m_SessionToken = 0;
		m_UdpPort = NetProtocol::c_DefaultPort;
		m_HostNonce = 0;
		m_RemotePlayerName.clear();
	}

	void NetConnection::ClearUdpEndpoint() {
		m_UdpEndpointBound = false;
		m_UdpSessionToken = 0;
		m_UdpPeerAddress = NetAddress();
	}

	void NetConnection::ClearTransientState() {
		ClearUdpEndpoint();
		m_LastPingSequence = 0;
		m_LastPingSentUs = 0;
		m_HasOutstandingPing = false;
		m_ModSyncPending = false;
	}

	void NetConnection::ResetSessionState() {
		m_AssignedSlot = 0;
		m_SessionToken = 0;
		m_UdpPort = NetProtocol::c_DefaultPort;
		m_HostNonce = 0;
		m_RejectReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		m_HasReject = false;
		m_RejectDetail.clear();
		m_RemotePlayerName.clear();
		m_RemoteManifestDigest.fill(0);
		m_ModSyncPending = false;
		m_ModSyncAttempts = 0;
		m_StateStartUs = 0;
		m_LastReceiveUs = 0;
		m_NextHeartbeatUs = 0;
		m_RttMicroseconds = 0;
		m_JitterMicroseconds = 0;
		m_HasRttSample = false;
		m_NextPingSequence = 1;
		ClearTransientState();
		m_RateLimiter.Reset();
		ResetBuffers();
	}

	void NetConnection::CloseTcpSocket() {
		if (m_Socket) {
			m_Socket->Close();
			m_Socket.reset();
		}
	}

	bool NetConnection::Connect(const NetAddress& remoteAddress, uint32_t timeoutMs) {
		Close();
		ResetSessionState();
		m_RemoteAddress = NetAddress();
		if (!remoteAddress.IsValid()) {
			return false;
		}
		auto socket = std::make_unique<NetSocket>();
		if (!socket->Connect(remoteAddress, timeoutMs)) {
			m_State = State::Closed;
			return false;
		}
		m_Socket = std::move(socket);
		m_RemoteAddress = m_Socket->GetPeerAddress();
		if (!m_RemoteAddress.IsValid()) {
			m_RemoteAddress = remoteAddress;
		}
		m_IsHost = false;
		m_State = State::Handshaking;
		const uint64_t nowUs = NetProtocol::GetMonotonicTimeMicroseconds();
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
		return true;
	}

	void NetConnection::AttachAcceptedSocket(std::unique_ptr<NetSocket> socket, const NetAddress& remoteAddress) {
		Close();
		ResetSessionState();
		m_RemoteAddress = NetAddress();
		if (!socket) {
			m_State = State::Closed;
			return;
		}
		m_Socket = std::move(socket);
		m_IsHost = true;
		if (remoteAddress.IsValid()) {
			m_RemoteAddress = remoteAddress;
		} else {
			m_RemoteAddress = m_Socket->GetPeerAddress();
		}
		m_State = State::Handshaking;
		const uint64_t nowUs = NetProtocol::GetMonotonicTimeMicroseconds();
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
	}

	void NetConnection::ConfigureHostHandshake(const NetProtocol::AdmissionPolicy& policy, uint8_t assignedSlot, uint32_t sessionToken, uint16_t udpPort, uint64_t hostNonce) {
		m_IsHost = true;
		m_AdmissionPolicy = policy;
		m_AssignedSlot = assignedSlot;
		m_SessionToken = sessionToken;
		m_UdpPort = udpPort;
		m_HostNonce = hostNonce;
	}

	bool NetConnection::SendHandshakeRequest(const NetProtocol::HandshakeRequest& request) {
		if (m_IsHost || m_State != State::Handshaking) {
			return false;
		}
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodeHandshakeRequestPayload(request, payload)) {
			return false;
		}
		if (!SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), payload.data(), payload.size())) {
			return false;
		}
		const uint64_t nowUs = NetProtocol::GetMonotonicTimeMicroseconds();
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		return true;
	}

	void NetConnection::Update() {
		UpdateAt(NetProtocol::GetMonotonicTimeMicroseconds());
	}

	void NetConnection::UpdateAt(uint64_t nowUs) {
		if (m_State == State::Created || IsClosed()) {
			return;
		}
		if (m_State == State::Closing) {
			FlushSend();
			if (GetPendingSendBytes() == 0) {
				CloseTcpSocket();
				ResetBuffers();
				ClearTransientState();
				ClearSessionIdentity();
				m_State = State::Closed;
				return;
			}
			if (nowUs >= m_StateStartUs && nowUs - m_StateStartUs >= m_ClosingTimeoutUs) {
				CloseTcpSocket();
				ResetBuffers();
				ClearTransientState();
				ClearSessionIdentity();
				m_State = State::Closed;
			}
			return;
		}
		if (!m_Socket || !m_Socket->IsValid()) {
			ResetBuffers();
			ClearTransientState();
			ClearSessionIdentity();
			m_State = State::Closed;
			return;
		}
		if (!PollSocket(nowUs)) {
			return;
		}
		if (!IsActiveState()) {
			return;
		}
		UpdateTimeouts(nowUs);
		if (!IsActiveState()) {
			return;
		}
		FlushSend();
	}

	bool NetConnection::SendControlMessage(uint16_t messageType, const uint8_t* payload, size_t payloadSize) {
		if (!m_Socket || !m_Socket->IsValid()) {
			return false;
		}
		if (!IsActiveState()) {
			return false;
		}
		return EnqueueFrame(messageType, payload, payloadSize);
	}

	bool NetConnection::SendControlMessage(uint16_t messageType, const std::vector<uint8_t>& payload) {
		return SendControlMessage(messageType, payload.data(), payload.size());
	}

	bool NetConnection::PopMessage(uint16_t& outType, std::vector<uint8_t>& outPayload) {
		if (m_InboundQueue.empty()) {
			return false;
		}
		outType = m_InboundQueue.front().Type;
		const size_t payloadBytes = m_InboundQueue.front().Payload.size();
		outPayload = std::move(m_InboundQueue.front().Payload);
		m_InboundQueue.erase(m_InboundQueue.begin());
		m_InboundQueueBytes = payloadBytes <= m_InboundQueueBytes ? m_InboundQueueBytes - payloadBytes : 0;
		return true;
	}

	bool NetConnection::SendPing(uint32_t sequence) {
		return SendPingAt(sequence, NetProtocol::GetMonotonicTimeMicroseconds());
	}

	bool NetConnection::SendPingAt(uint32_t sequence, uint64_t nowUs) {
		if (m_State != State::Established) {
			return false;
		}
		NetProtocol::PingMessage ping;
		ping.Sequence = sequence;
		ping.SentTimestampUs = nowUs;
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodePingPayload(ping, payload)) {
			return false;
		}
		if (!SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Ping), payload.data(), payload.size())) {
			return false;
		}
		m_LastPingSequence = sequence;
		m_LastPingSentUs = nowUs;
		m_HasOutstandingPing = true;
		return true;
	}

	void NetConnection::SetHandshakeTimeoutMs(uint64_t timeoutMs) {
		m_HandshakeTimeoutUs = timeoutMs * 1000ULL;
	}

	void NetConnection::SetHeartbeatTimeoutMs(uint64_t timeoutMs) {
		m_HeartbeatTimeoutUs = timeoutMs * 1000ULL;
	}

	void NetConnection::SetHeartbeatIntervalMs(uint64_t intervalMs) {
		m_HeartbeatIntervalUs = intervalMs * 1000ULL;
	}

	void NetConnection::SetInboundRateLimit(uint32_t burstCapacity, uint32_t refillPerSecond) {
		m_RateLimiter = NetProtocol::TokenBucketRateLimiter(burstCapacity, refillPerSecond);
	}

	void NetConnection::SetMaxPendingSendBytes(size_t maxBytes) {
		m_MaxPendingSendBytes = maxBytes;
	}

	void NetConnection::ExtendHandshakeTimeout(uint64_t timeoutMs) {
		m_HandshakeTimeoutUs = timeoutMs * 1000ULL;
		if (m_State == State::Handshaking) {
			m_StateStartUs = NetProtocol::GetMonotonicTimeMicroseconds();
		}
	}

	bool NetConnection::EnqueueFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize) {
		std::vector<uint8_t> frame;
		if (!NetProtocol::EncodeFrame(messageType, payload, payloadSize, frame)) {
			return false;
		}
		if (m_SendOffset >= m_SendBuffer.size()) {
			m_SendBuffer.clear();
			m_SendOffset = 0;
		} else if (m_SendOffset > 0 && m_SendOffset >= m_SendBuffer.size() / 2) {
			m_SendBuffer.erase(m_SendBuffer.begin(), m_SendBuffer.begin() + static_cast<std::ptrdiff_t>(m_SendOffset));
			m_SendOffset = 0;
		}
		const size_t pendingBytes = m_SendBuffer.size() - m_SendOffset;
		if (frame.size() > m_MaxPendingSendBytes || pendingBytes > m_MaxPendingSendBytes - frame.size()) {
			return false;
		}
		m_SendBuffer.insert(m_SendBuffer.end(), frame.begin(), frame.end());
		return true;
	}

	void NetConnection::FlushSend() {
		if (!m_Socket || !m_Socket->IsValid()) {
			return;
		}
		while (m_SendOffset < m_SendBuffer.size()) {
			size_t sentBytes = 0;
			const NetSocket::IoStatus status = m_Socket->Send(m_SendBuffer.data() + m_SendOffset, m_SendBuffer.size() - m_SendOffset, sentBytes);
			if (status == NetSocket::IoStatus::Ok) {
				if (sentBytes == 0) {
					break;
				}
				m_SendOffset += sentBytes;
				continue;
			}
			if (status == NetSocket::IoStatus::WouldBlock) {
				break;
			}
			CloseTcpSocket();
			if (m_State == State::Handshaking || m_State == State::Established || m_State == State::Closing) {
				m_State = State::Closed;
			}
			ResetBuffers();
			ClearTransientState();
			ClearSessionIdentity();
			return;
		}
		if (m_SendOffset >= m_SendBuffer.size()) {
			m_SendBuffer.clear();
			m_SendOffset = 0;
		}
	}

	bool NetConnection::PollSocket(uint64_t nowUs) {
		if (!m_Socket || !m_Socket->IsValid()) {
			return false;
		}
		uint8_t temp[4096];
		for (;;) {
			size_t received = 0;
			const NetSocket::IoStatus status = m_Socket->Receive(temp, sizeof(temp), received);
			if (status == NetSocket::IoStatus::Ok) {
				if (received == 0) {
					continue;
				}
				if (m_ReceiveBuffer.size() + received > NetProtocol::c_MaxReceiveBufferBytes) {
					FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "receive buffer limit exceeded", State::ProtocolError, nowUs);
					return false;
				}
				m_ReceiveBuffer.insert(m_ReceiveBuffer.end(), temp, temp + received);
				m_LastReceiveUs = nowUs;
				if (!ProcessFrames(nowUs)) {
					return false;
				}
				if (!IsActiveState()) {
					return false;
				}
			} else if (status == NetSocket::IoStatus::WouldBlock) {
				break;
			} else if (status == NetSocket::IoStatus::Closed) {
				CloseTcpSocket();
				// Remote EOF: drop only the TCP byte buffers and keep application messages already parsed in
				// this poll (e.g. a MatchControlOrder End received in the same read as FIN) so the owner can
				// drain the inbound queue before classifying the close. Reuse clears it via ResetSessionState.
				ResetStreamBuffers();
				ClearTransientState();
				ClearSessionIdentity();
				m_State = State::Closed;
				return false;
			} else {
				CloseTcpSocket();
				// Remote socket error: same queue preservation as EOF so a same-read End is not lost.
				ResetStreamBuffers();
				ClearTransientState();
				ClearSessionIdentity();
				m_State = State::ProtocolError;
				return false;
			}
		}
		return IsActiveState();
	}

	bool NetConnection::ProcessFrames(uint64_t nowUs) {
		for (;;) {
			if (m_ReceiveBuffer.size() < NetProtocol::c_FrameHeaderBytes) {
				return true;
			}
			uint16_t messageType = 0;
			uint32_t payloadLength = 0;
			if (!NetProtocol::DecodeFrameHeader(m_ReceiveBuffer.data(), m_ReceiveBuffer.size(), messageType, payloadLength)) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid frame header", State::ProtocolError, nowUs);
				return false;
			}
			const size_t frameSize = NetProtocol::c_FrameHeaderBytes + static_cast<size_t>(payloadLength);
			if (m_ReceiveBuffer.size() < frameSize) {
				return true;
			}
			if (!m_RateLimiter.Consume(nowUs, 1)) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "rate limit exceeded", State::RateLimited, nowUs);
				return false;
			}
			if (!NetProtocol::IsKnownMessageType(messageType)) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unknown message type", State::ProtocolError, nowUs);
				return false;
			}
			const uint8_t* payload = m_ReceiveBuffer.data() + NetProtocol::c_FrameHeaderBytes;
			if (!ProcessFrame(messageType, payload, static_cast<size_t>(payloadLength), nowUs)) {
				return false;
			}
			if (!IsActiveState()) {
				return false;
			}
			m_ReceiveBuffer.erase(m_ReceiveBuffer.begin(), m_ReceiveBuffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
		}
	}

	bool NetConnection::ProcessFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		switch (static_cast<NetProtocol::MessageType>(messageType)) {
			case NetProtocol::MessageType::HandshakeRequest:
				return HandleHandshakeRequest(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeResponse:
				return HandleHandshakeResponse(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeReject:
				return HandleHandshakeReject(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::Ping:
				return HandlePing(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::Pong:
				return HandlePong(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::Disconnect:
				return HandleDisconnect(payload, payloadSize, nowUs);
			default: {
				const bool modSyncType = NetProtocol::IsModSyncControlMessageType(messageType);
				if (NetProtocol::IsMatchControlMessageType(messageType) || NetProtocol::IsLobbyControlMessageType(messageType) || modSyncType) {
					const bool allowedBeforeEstablished = modSyncType && m_State == State::Handshaking;
					if (m_State != State::Established && !allowedBeforeEstablished) {
						FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "control message before handshake", State::ProtocolError, nowUs);
						return false;
					}
					if (m_InboundQueue.size() >= NetProtocol::c_MaxInboundQueuedMessages || payloadSize > NetProtocol::c_MaxInboundQueuedBytes || payloadSize > NetProtocol::c_MaxInboundQueuedBytes - m_InboundQueueBytes) {
						FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "inbound control queue full", State::ProtocolError, nowUs);
						return false;
					}
					QueuedMessage queued;
					queued.Type = messageType;
					if (payloadSize > 0) {
						queued.Payload.assign(payload, payload + payloadSize);
					}
					m_InboundQueueBytes += payloadSize;
					m_InboundQueue.push_back(std::move(queued));
					m_LastReceiveUs = nowUs;
					return true;
				}
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unknown message type", State::ProtocolError, nowUs);
				return false;
			}
		}
	}

	bool NetConnection::HandleHandshakeRequest(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (!m_IsHost) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake request", State::ProtocolError, nowUs);
			return false;
		}
		if (m_State != State::Handshaking) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "duplicate handshake request", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeRequest request;
		if (!NetProtocol::DecodeHandshakeRequestPayload(std::span<const uint8_t>(payload, payloadSize), request)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake request", State::ProtocolError, nowUs);
			return false;
		}
		m_RemotePlayerName = request.PlayerName;
		m_RemoteManifestDigest = request.ModManifestDigest;
		NetProtocol::HandshakeRejectReason rejectReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		if (!NetProtocol::ValidateHandshakeRequest(request, m_AdmissionPolicy, rejectReason)) {
			if (rejectReason == NetProtocol::HandshakeRejectReason::ModMismatch && m_AdmissionPolicy.AllowModSync && m_ModSyncAttempts < 2) {
				// Phase 8: keep the connection in Handshaking so the host can exchange manifests and offer
				// explicit opt-in verified sync before any admission decision (owner polls IsModSyncPending()).
				++m_ModSyncAttempts;
				m_ModSyncPending = true;
				m_LastReceiveUs = nowUs;
				return true;
			}
			std::string detail = std::string("handshake rejected: ") + NetProtocol::HandshakeRejectReasonName(rejectReason);
			if (rejectReason == NetProtocol::HandshakeRejectReason::ModMismatch) {
				// Include the host manifest digest so the client can show a visible mismatch reason.
				static constexpr char c_HexDigits[] = "0123456789abcdef";
				std::string hostDigestHex;
				hostDigestHex.reserve(NetProtocol::c_DigestBytes * 2);
				for (const uint8_t digestByte: m_AdmissionPolicy.ModManifestDigest) {
					hostDigestHex.push_back(c_HexDigits[(digestByte >> 4) & 0x0FU]);
					hostDigestHex.push_back(c_HexDigits[digestByte & 0x0FU]);
				}
				detail += " hostDigest=" + hostDigestHex;
			}
			FailWithReject(rejectReason, detail, State::Rejected, nowUs);
			return false;
		}
		m_ModSyncPending = false;
		NetProtocol::HandshakeResponse response;
		response.Magic = NetProtocol::c_ProtocolMagic;
		response.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		response.AssignedSlot = m_AssignedSlot;
		response.Flags = 0;
		response.SessionToken = m_SessionToken;
		response.UdpPort = m_UdpPort;
		response.Reserved = 0;
		response.HostNonce = m_HostNonce;
		std::vector<uint8_t> responsePayload;
		if (!NetProtocol::EncodeHandshakeResponsePayload(response, responsePayload)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid host handshake configuration", State::ProtocolError, nowUs);
			return false;
		}
		if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeResponse), responsePayload.data(), responsePayload.size())) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
			return false;
		}
		m_State = State::Established;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
		return true;
	}

	bool NetConnection::HandleHandshakeResponse(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_IsHost) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake response", State::ProtocolError, nowUs);
			return false;
		}
		if (m_State != State::Handshaking) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake response", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeResponse response;
		if (!NetProtocol::DecodeHandshakeResponsePayload(std::span<const uint8_t>(payload, payloadSize), response)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake response", State::ProtocolError, nowUs);
			return false;
		}
		m_AssignedSlot = response.AssignedSlot;
		m_SessionToken = response.SessionToken;
		m_UdpPort = response.UdpPort;
		m_HostNonce = response.HostNonce;
		m_State = State::Established;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
		return true;
	}

	bool NetConnection::HandleHandshakeReject(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_IsHost) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake reject", State::ProtocolError, nowUs);
			return false;
		}
		if (m_State != State::Handshaking && m_State != State::Established) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake reject", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeReject reject;
		if (!NetProtocol::DecodeHandshakeRejectPayload(std::span<const uint8_t>(payload, payloadSize), reject)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake reject", State::ProtocolError, nowUs);
			return false;
		}
		m_RejectReason = reject.Reason;
		m_RejectDetail = reject.Detail;
		m_HasReject = true;
		m_State = State::Rejected;
		CloseTcpSocket();
		ResetBuffers();
		ClearTransientState();
		ClearSessionIdentity();
		return false;
	}

	bool NetConnection::HandlePing(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_State != State::Established) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "ping before handshake", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::PingMessage ping;
		if (!NetProtocol::DecodePingPayload(std::span<const uint8_t>(payload, payloadSize), ping)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed ping", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::PongMessage pong;
		pong.Sequence = ping.Sequence;
		pong.EchoedTimestampUs = ping.SentTimestampUs;
		std::vector<uint8_t> pongPayload;
		if (!NetProtocol::EncodePongPayload(pong, pongPayload)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid pong", State::ProtocolError, nowUs);
			return false;
		}
		if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::Pong), pongPayload.data(), pongPayload.size())) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
			return false;
		}
		return true;
	}

	bool NetConnection::HandlePong(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_State != State::Established) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "pong before handshake", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::PongMessage pong;
		if (!NetProtocol::DecodePongPayload(std::span<const uint8_t>(payload, payloadSize), pong)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed pong", State::ProtocolError, nowUs);
			return false;
		}
		if (!m_HasOutstandingPing || pong.Sequence != m_LastPingSequence || pong.EchoedTimestampUs != m_LastPingSentUs) {
			// Unsolicited, stale, or tampered Pong: ignore without touching RTT/jitter.
			return true;
		}
		const uint64_t sample64 = nowUs >= m_LastPingSentUs ? nowUs - m_LastPingSentUs : 0ULL;
		const uint32_t sample = sample64 > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(sample64);
		m_HasOutstandingPing = false;
		if (!m_HasRttSample) {
			m_RttMicroseconds = sample;
			m_JitterMicroseconds = 0;
			m_HasRttSample = true;
			return true;
		}
		const uint32_t previousRtt = m_RttMicroseconds;
		const uint32_t difference = sample >= previousRtt ? sample - previousRtt : previousRtt - sample;
		const uint64_t newRtt = (7ULL * static_cast<uint64_t>(previousRtt) + static_cast<uint64_t>(sample)) / 8ULL;
		const uint64_t newJitter = (7ULL * static_cast<uint64_t>(m_JitterMicroseconds) + static_cast<uint64_t>(difference)) / 8ULL;
		m_RttMicroseconds = newRtt > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(newRtt);
		m_JitterMicroseconds = newJitter > std::numeric_limits<uint32_t>::max() ? std::numeric_limits<uint32_t>::max() : static_cast<uint32_t>(newJitter);
		return true;
	}

	bool NetConnection::HandleDisconnect(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (!IsActiveState()) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected disconnect", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::DisconnectMessage disconnect;
		if (!NetProtocol::DecodeDisconnectPayload(std::span<const uint8_t>(payload, payloadSize), disconnect)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed disconnect", State::ProtocolError, nowUs);
			return false;
		}
		CloseTcpSocket();
		// Preserve already-queued application messages (e.g. a MatchControlOrder End received in the same
		// read as Disconnect) so the owner can apply a clean terminal order instead of misclassifying the
		// close as host loss; only the receive/send byte buffers are dropped.
		ResetStreamBuffers();
		ClearTransientState();
		ClearSessionIdentity();
		m_State = State::Closed;
		return false;
	}

	void NetConnection::UpdateTimeouts(uint64_t nowUs) {
		if (m_State == State::Handshaking) {
			if (nowUs >= m_StateStartUs && nowUs - m_StateStartUs >= m_HandshakeTimeoutUs) {
				CloseTcpSocket();
				ResetBuffers();
				ClearTransientState();
				ClearSessionIdentity();
				m_State = State::TimedOut;
			}
			return;
		}
		if (m_State != State::Established) {
			return;
		}
		if (nowUs >= m_LastReceiveUs && nowUs - m_LastReceiveUs >= m_HeartbeatTimeoutUs) {
			CloseTcpSocket();
			ResetBuffers();
			ClearTransientState();
			ClearSessionIdentity();
			m_State = State::TimedOut;
			return;
		}
		// Send an immediate first Ping as soon as the connection is Established (when heartbeats are enabled)
		// so the host can sample RTT/jitter before computing adaptive input delay D. Tests with heartbeat
		// interval 0 keep explicit Ping control and never receive an automatic sample.
		if (m_HeartbeatIntervalUs > 0 && (nowUs >= m_NextHeartbeatUs || (!m_HasRttSample && !m_HasOutstandingPing))) {
			const uint32_t sequence = m_NextPingSequence++;
			if (SendPingAt(sequence, nowUs)) {
				m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
			}
		}
	}

	void NetConnection::FailWithReject(NetProtocol::HandshakeRejectReason reason, const std::string& detail, State finalState, uint64_t nowUs) {
		std::string normalizedDetail;
		if (!NetProtocol::NormalizeUtf8Text(detail, NetProtocol::c_MaxRejectDetailBytes, normalizedDetail)) {
			normalizedDetail.clear();
		}
		m_State = finalState;
		m_RejectReason = reason;
		m_RejectDetail = normalizedDetail;
		m_HasReject = true;
		m_StateStartUs = nowUs;
		if (!m_Socket || !m_Socket->IsValid()) {
			ResetBuffers();
			ClearTransientState();
			ClearSessionIdentity();
			return;
		}
		NetProtocol::HandshakeReject reject;
		reject.Magic = NetProtocol::c_ProtocolMagic;
		reject.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		reject.Reason = reason;
		reject.Detail = normalizedDetail;
		std::vector<uint8_t> rejectPayload;
		if (NetProtocol::EncodeHandshakeRejectPayload(reject, rejectPayload)) {
			std::vector<uint8_t> frame;
			if (NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeReject), rejectPayload.data(), rejectPayload.size(), frame)) {
				if (m_SendOffset <= m_SendBuffer.size()) {
					const size_t pendingBytes = m_SendBuffer.size() - m_SendOffset;
					if (frame.size() <= m_MaxPendingSendBytes && pendingBytes <= m_MaxPendingSendBytes - frame.size()) {
						m_SendBuffer.insert(m_SendBuffer.end(), frame.begin(), frame.end());
					}
				}
			}
		}
		FlushSend();
		CloseTcpSocket();
		ResetBuffers();
		ClearTransientState();
		ClearSessionIdentity();
	}

	void NetConnection::RequestDisconnect(uint8_t reason, const std::string& detail) {
		if (!IsActiveState()) {
			return;
		}
		std::string normalizedDetail;
		if (!NetProtocol::NormalizeUtf8Text(detail, NetProtocol::c_MaxDisconnectDetailBytes, normalizedDetail)) {
			normalizedDetail.clear();
		}
		NetProtocol::DisconnectMessage disconnect;
		disconnect.Reason = reason;
		disconnect.Detail = normalizedDetail;
		std::vector<uint8_t> payload;
		if (NetProtocol::EncodeDisconnectPayload(disconnect, payload)) {
			EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::Disconnect), payload.data(), payload.size());
		}
		m_State = State::Closing;
		m_StateStartUs = NetProtocol::GetMonotonicTimeMicroseconds();
		ClearTransientState();
		FlushSend();
		if (GetPendingSendBytes() == 0) {
			CloseTcpSocket();
			ResetBuffers();
			ClearSessionIdentity();
			m_State = State::Closed;
		}
	}

	void NetConnection::Close() {
		CloseTcpSocket();
		if (m_UdpSocket) {
			m_UdpSocket->Close();
			m_UdpSocket.reset();
		}
		m_LocalUdpPort = 0;
		ClearTransientState();
		ResetBuffers();
		ClearSessionIdentity();
		m_State = State::Closed;
	}

	bool NetConnection::BindUdpSocket(uint16_t localPort, bool reuseAddress) {
		if (m_UdpSocket) {
			m_UdpSocket->Close();
			m_UdpSocket.reset();
		}
		m_LocalUdpPort = 0;
		auto socket = std::make_unique<NetSocket>();
		if (!socket->BindUdp(localPort, reuseAddress, false)) {
			return false;
		}
		const uint16_t boundPort = socket->GetLocalPort();
		if (boundPort == 0) {
			socket->Close();
			return false;
		}
		m_UdpSocket = std::move(socket);
		m_LocalUdpPort = boundPort;
		return true;
	}

	bool NetConnection::BindUdpEndpoint(const NetAddress& peerAddress, uint32_t sessionToken) {
		if (m_State != State::Established || !peerAddress.IsValid() || sessionToken == 0) {
			return false;
		}
		m_UdpPeerAddress = peerAddress;
		m_UdpSessionToken = sessionToken;
		m_UdpEndpointBound = true;
		return true;
	}

	bool NetConnection::SendUdpMessage(uint16_t udpType, const uint8_t* payload, size_t payloadSize) {
		if (m_State != State::Established || !m_UdpEndpointBound || !m_UdpSocket || !m_UdpSocket->IsValid()) {
			return false;
		}
		std::vector<uint8_t> packet;
		if (!NetProtocol::EncodeUdpPacket(udpType, m_UdpSessionToken, payload, payloadSize, packet)) {
			return false;
		}
		size_t sentBytes = 0;
		const NetSocket::IoStatus status = m_UdpSocket->SendTo(packet.data(), packet.size(), m_UdpPeerAddress, sentBytes);
		return status == NetSocket::IoStatus::Ok && sentBytes == packet.size();
	}

	NetConnection::UdpReceiveStatus NetConnection::PollUdp(uint16_t& outType, std::vector<uint8_t>& outPayload) {
		outType = 0;
		outPayload.clear();
		if (m_State != State::Established || !m_UdpSocket || !m_UdpSocket->IsValid()) {
			return UdpReceiveStatus::None;
		}
		// Larger than the wire cap so 1213..2048-byte datagrams are received and classified as
		// RejectedMalformed on every platform (Windows recvfrom reports WSAEMSGSIZE on truncation).
		// Datagrams larger than this buffer are truncated to c_ReceiveBufferBytes (POSIX) or mapped
		// from WSAEMSGSIZE to the same full-buffer result on Windows, then rejected by the size check.
		static constexpr size_t c_ReceiveBufferBytes = 2048;
		static_assert(c_ReceiveBufferBytes > NetProtocol::c_MaxUdpPacketBytes, "UDP receive buffer must exceed the wire packet cap");
		uint8_t buffer[c_ReceiveBufferBytes];
		NetAddress source;
		size_t received = 0;
		const NetSocket::IoStatus status = m_UdpSocket->ReceiveFrom(buffer, sizeof(buffer), source, received);
		if (status == NetSocket::IoStatus::WouldBlock) {
			return UdpReceiveStatus::None;
		}
		if (status != NetSocket::IoStatus::Ok) {
			return UdpReceiveStatus::Error;
		}
		if (received > NetProtocol::c_MaxUdpPacketBytes) {
			return UdpReceiveStatus::RejectedMalformed;
		}
		NetProtocol::UdpHeader header;
		const uint8_t* payloadPointer = nullptr;
		size_t payloadSize = 0;
		if (!NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPointer, payloadSize)) {
			return UdpReceiveStatus::RejectedMalformed;
		}
		if (!NetProtocol::IsKnownUdpMessageType(header.Type)) {
			return UdpReceiveStatus::RejectedUnknownType;
		}
		if (!m_UdpEndpointBound || header.SessionToken != m_UdpSessionToken) {
			return UdpReceiveStatus::RejectedToken;
		}
		if (source != m_UdpPeerAddress) {
			return UdpReceiveStatus::RejectedSource;
		}
		outType = header.Type;
		if (payloadSize > 0) {
			outPayload.assign(payloadPointer, payloadPointer + payloadSize);
		}
		return UdpReceiveStatus::Received;
	}

} // namespace RTE
