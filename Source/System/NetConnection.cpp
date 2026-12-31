#include "NetConnection.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>

namespace RTE {

	namespace {

		// Process-wide per-IP + global token-bucket limiter for password authentication attempts. The
		// table is bounded (oldest evicted) and guarded by a mutex for threaded hosts/tests.
		constexpr size_t c_AuthRateTableEntries = 16;
		struct AuthRateEntry {
			uint32_t Address = 0;
			uint64_t LastSeenUs = 0;
			bool Used = false;
			NetProtocol::TokenBucketRateLimiter Bucket{NetProtocol::c_AuthAttemptRateBurst, NetProtocol::c_AuthAttemptRatePerSecond};
		};
		struct AuthRateState {
			std::mutex Mutex;
			NetProtocol::TokenBucketRateLimiter Global{NetProtocol::c_GlobalAuthAttemptRateBurst, NetProtocol::c_GlobalAuthAttemptRatePerSecond};
			std::array<AuthRateEntry, c_AuthRateTableEntries> Entries{};
		};

		AuthRateState& GetAuthRateState() {
			static AuthRateState state;
			return state;
		}

		// N4 residual: mirror NetWriter::WriteString normalization (strip control characters, enforce the
		// wire byte cap) so the client stores and encodes the exact identity the host decodes.
		bool NormalizeRequestString(std::string_view input, size_t maxBytes, std::string& outValue) {
			std::string stripped;
			if (!NetProtocol::StripControlCharacters(input, stripped)) {
				return false;
			}
			if (stripped.size() > maxBytes || stripped.size() > 0xFFFFU) {
				return false;
			}
			outValue = std::move(stripped);
			return true;
		}

		// Appends a transcript identity string as [u16 LE length][bytes], matching the wire str16 field
		// (control characters stripped, length prefix bounded) on both peers.
		void AppendTranscriptString(std::vector<uint8_t>& context, const std::string& value) {
			std::string normalized;
			if (!NetProtocol::StripControlCharacters(value, normalized)) {
				normalized.clear();
			}
			const size_t length = normalized.size() > 0xFFFFU ? 0xFFFFU : normalized.size();
			context.push_back(static_cast<uint8_t>(length & 0xFFU));
			context.push_back(static_cast<uint8_t>((length >> 8) & 0xFFU));
			for (size_t index = 0; index < length; ++index) {
				context.push_back(static_cast<uint8_t>(normalized[index]));
			}
		}

	} // namespace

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
		m_RemoteActivityName.clear();
		m_RemoteScenarioName.clear();
		m_SentPlayerName.clear();
		m_SentActivityName.clear();
		m_SentScenarioName.clear();
	}

	void NetConnection::ClearUdpEndpoint() {
		m_UdpEndpointBound = false;
		m_UdpSessionToken = 0;
		m_UdpPeerAddress = NetAddress();
	}

	void NetConnection::ClearSecurityState() {
		NetCrypto::WipeKey(m_TxKey);
		NetCrypto::WipeKey(m_RxKey);
		NetCrypto::WipeKey(m_TxUdpMacKey);
		NetCrypto::WipeKey(m_RxUdpMacKey);
		NetCrypto::WipeSecret(m_LocalEphemeralSecret);
		m_LocalEphemeralPublic.fill(0);
		m_PeerEphemeralPublic.fill(0);
		m_HostChallenge.fill(0);
		if (!m_SecurityContext.empty()) {
			NetCrypto::Wipe(m_SecurityContext.data(), m_SecurityContext.size());
			m_SecurityContext.clear();
		}
		m_PeerCapabilitiesReceived = false;
		m_PeerCapabilitiesFlags = 0;
		m_PeerCryptoSuite = 0;
		m_SecurityOfferSent = false;
		m_SecurityOfferReceived = false;
		m_SecurityAuthReceived = false;
		m_SecurityHandshakeActive = false;
		m_SecureSession = false;
		m_SecureControlActive = false;
		m_PasswordAuthenticated = false;
		m_SecurityPasswordRequired = false;
		m_SecurityEncryptionRequired = false;
		m_ClientSecurityKeysDerived = false;
		m_ClientPasswordSentProof = false;
		m_LocalCapabilitiesFlags = 0;
		m_ClientNonce = 0;
		m_TxSequence = 1;
		m_RxSequence = 1;
		m_UdpReplayHighest = 0;
		m_UdpReplayBitmap = 0;
		m_UdpHasReplayHighest = false;
	}

	void NetConnection::WipePasswords() {
		NetCrypto::WipeString(m_ClientPassword);
		NetCrypto::WipeString(m_AdmissionPolicy.Password);
	}

	void NetConnection::ClearTransientState() {
		ClearUdpEndpoint();
		m_LastPingSequence = 0;
		m_LastPingSentUs = 0;
		m_HasOutstandingPing = false;
		m_ModSyncPending = false;
		ClearSecurityState();
		// Every terminal/reset path clears copies of host/client passwords (handshake timeout, EOF,
		// reject, disconnect); live handshakes do not call ClearTransientState.
		WipePasswords();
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
		m_RemoteActivityName.clear();
		m_RemoteScenarioName.clear();
		m_SentPlayerName.clear();
		m_SentActivityName.clear();
		m_SentScenarioName.clear();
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
		WipePasswords();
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
		NetCrypto::WipeString(m_AdmissionPolicy.Password);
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
		// N4 residual: normalize the request identity fields exactly like NetWriter::WriteString (strip
		// control characters, reject values over the wire byte caps) before encoding and storing them, so
		// the client transcript (m_Sent*) is byte-identical to the host's decoded copy even when local
		// caller input contains control characters.
		NetProtocol::HandshakeRequest normalized = request;
		if (!NormalizeRequestString(request.GameVersion, NetProtocol::c_MaxGameVersionBytes, normalized.GameVersion) || !NormalizeRequestString(request.ActivityName, NetProtocol::c_MaxActivityNameBytes, normalized.ActivityName) || !NormalizeRequestString(request.ScenarioName, NetProtocol::c_MaxScenarioNameBytes, normalized.ScenarioName) || !NormalizeRequestString(request.PlayerName, NetProtocol::c_MaxPlayerNameBytes, normalized.PlayerName)) {
			return false;
		}
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodeHandshakeRequestPayload(normalized, payload)) {
			return false;
		}
		if (!SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), payload.data(), payload.size())) {
			return false;
		}
		m_ClientNonce = normalized.ClientNonce;
		// N4: remember the normalized request identity we sent so the client transcript binding
		// (AuthContext/KeyContext) covers it, matching the host's copy of the received request.
		m_SentPlayerName = normalized.PlayerName;
		m_SentActivityName = normalized.ActivityName;
		m_SentScenarioName = normalized.ScenarioName;
		const uint64_t nowUs = NetProtocol::GetMonotonicTimeMicroseconds();
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		return true;
	}

	void NetConnection::SetClientPassword(const std::string& password) {
		NetCrypto::WipeString(m_ClientPassword);
		if (!password.empty()) {
			m_ClientPassword = password;
		}
	}

	bool NetConnection::SendHandshakeCapabilities(uint16_t flags, uint16_t cryptoSuite) {
		if (m_IsHost || m_State != State::Handshaking) {
			return false;
		}
		NetProtocol::HandshakeCapabilities capabilities;
		capabilities.Magic = NetProtocol::c_ProtocolMagic;
		capabilities.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		capabilities.Flags = flags;
		capabilities.CryptoSuite = cryptoSuite;
		capabilities.Reserved = 0;
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodeHandshakeCapabilitiesPayload(capabilities, payload)) {
			return false;
		}
		if (!SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeCapabilities), payload.data(), payload.size())) {
			return false;
		}
		m_LocalCapabilitiesFlags = flags;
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

	bool NetConnection::ConsumeAuthAttempt(uint64_t nowUs) {
		AuthRateState& state = GetAuthRateState();
		std::lock_guard<std::mutex> lock(state.Mutex);
		// Evaluate the per-IP bucket first: a single flooding IP must never spend the shared global
		// tokens (N1). Rejected per-IP attempts return without charging the global bucket, so other
		// peers keep their authentication budget while one address is throttled.
		const uint32_t address = m_RemoteAddress.IPv4NetworkOrder;
		size_t selected = state.Entries.size();
		size_t firstUnused = state.Entries.size();
		size_t oldest = 0;
		uint64_t oldestSeenUs = std::numeric_limits<uint64_t>::max();
		for (size_t index = 0; index < state.Entries.size(); ++index) {
			AuthRateEntry& entry = state.Entries[index];
			if (entry.Used && entry.Address == address) {
				selected = index;
				break;
			}
			if (!entry.Used && firstUnused == state.Entries.size()) {
				firstUnused = index;
			}
			if (entry.Used && entry.LastSeenUs < oldestSeenUs) {
				oldestSeenUs = entry.LastSeenUs;
				oldest = index;
			}
		}
		if (selected == state.Entries.size()) {
			selected = firstUnused != state.Entries.size() ? firstUnused : oldest;
			AuthRateEntry& entry = state.Entries[selected];
			entry.Address = address;
			entry.Used = true;
			entry.LastSeenUs = nowUs;
			entry.Bucket = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_AuthAttemptRateBurst, NetProtocol::c_AuthAttemptRatePerSecond);
		} else {
			state.Entries[selected].LastSeenUs = nowUs;
		}
		if (!state.Entries[selected].Bucket.Consume(nowUs, 1)) {
			return false;
		}
		return state.Global.Consume(nowUs, 1);
	}

	void NetConnection::ResetAuthAttemptRateLimiter() {
		AuthRateState& state = GetAuthRateState();
		std::lock_guard<std::mutex> lock(state.Mutex);
		state.Global = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_GlobalAuthAttemptRateBurst, NetProtocol::c_GlobalAuthAttemptRatePerSecond);
		for (AuthRateEntry& entry: state.Entries) {
			entry.Address = 0;
			entry.LastSeenUs = 0;
			entry.Used = false;
			entry.Bucket = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_AuthAttemptRateBurst, NetProtocol::c_AuthAttemptRatePerSecond);
		}
	}

	bool NetConnection::BuildOutboundFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outFrame) {
		if (!m_SecureControlActive) {
			return NetProtocol::EncodeFrame(messageType, payload, payloadSize, outFrame);
		}
		if (messageType == static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame)) {
			return false;
		}
		if (payloadSize > 0 && payload == nullptr) {
			return false;
		}
		if (m_TxSequence == 0 || m_TxSequence == std::numeric_limits<uint64_t>::max()) {
			return false;
		}
		const size_t innerSize = NetProtocol::c_SecureControlInnerTypeBytes + payloadSize;
		if (innerSize + NetProtocol::c_SecureControlOverheadBytes > NetProtocol::c_MaxMessagePayloadBytes) {
			return false;
		}
		std::vector<uint8_t> inner;
		inner.reserve(innerSize);
		inner.push_back(static_cast<uint8_t>(messageType & 0xFFU));
		inner.push_back(static_cast<uint8_t>((messageType >> 8) & 0xFFU));
		if (payloadSize > 0) {
			inner.insert(inner.end(), payload, payload + payloadSize);
		}
		NetCrypto::Nonce nonce{};
		NetCrypto::MakeNonce(m_TxSequence, nonce);
		std::vector<uint8_t> cipher;
		NetCrypto::Mac mac{};
		if (!NetCrypto::AeadEncrypt(m_TxKey, nonce, m_SecurityContext.data(), m_SecurityContext.size(), inner.data(), inner.size(), cipher, mac)) {
			return false;
		}
		std::vector<uint8_t> encryptedPayload;
		encryptedPayload.reserve(NetProtocol::c_SecureControlSequenceBytes + cipher.size() + NetProtocol::c_SecureControlTagBytes);
		const uint64_t sequence = m_TxSequence;
		for (size_t index = 0; index < 8; ++index) {
			encryptedPayload.push_back(static_cast<uint8_t>((sequence >> (index * 8)) & 0xFFU));
		}
		encryptedPayload.insert(encryptedPayload.end(), cipher.begin(), cipher.end());
		encryptedPayload.insert(encryptedPayload.end(), mac.begin(), mac.end());
		if (!NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame), encryptedPayload.data(), encryptedPayload.size(), outFrame)) {
			return false;
		}
		++m_TxSequence;
		return true;
	}

	bool NetConnection::AppendFrameToSendBuffer(const std::vector<uint8_t>& frame) {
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

	bool NetConnection::EnqueueFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize) {
		const uint64_t sequenceBefore = m_TxSequence;
		std::vector<uint8_t> frame;
		if (!BuildOutboundFrame(messageType, payload, payloadSize, frame)) {
			return false;
		}
		if (!AppendFrameToSendBuffer(frame)) {
			if (m_SecureControlActive && m_TxSequence == sequenceBefore + 1ULL) {
				m_TxSequence = sequenceBefore;
			}
			return false;
		}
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
			if (m_SecureControlActive) {
				if (messageType != static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame)) {
					FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "plaintext control frame rejected after key exchange", State::ProtocolError, nowUs);
					return false;
				}
				if (!ProcessEncryptedFrame(payload, static_cast<size_t>(payloadLength), nowUs)) {
					return false;
				}
			} else {
				if (messageType == static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame)) {
					FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "encrypted frame before key exchange", State::ProtocolError, nowUs);
					return false;
				}
				if (!ProcessFrame(messageType, payload, static_cast<size_t>(payloadLength), nowUs)) {
					return false;
				}
			}
			if (!IsActiveState()) {
				return false;
			}
			m_ReceiveBuffer.erase(m_ReceiveBuffer.begin(), m_ReceiveBuffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
		}
	}

	bool NetConnection::ProcessEncryptedFrame(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (payloadSize < NetProtocol::c_SecureControlOverheadBytes) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "truncated encrypted control frame", State::ProtocolError, nowUs);
			return false;
		}
		uint64_t sequence = 0;
		for (size_t index = 0; index < 8; ++index) {
			sequence |= static_cast<uint64_t>(payload[index]) << (index * 8);
		}
		if (sequence != m_RxSequence) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "encrypted control frame sequence/replay rejected", State::ProtocolError, nowUs);
			return false;
		}
		const size_t cipherSize = payloadSize - NetProtocol::c_SecureControlSequenceBytes - NetProtocol::c_SecureControlTagBytes;
		if (cipherSize < NetProtocol::c_SecureControlInnerTypeBytes) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "encrypted control frame too short", State::ProtocolError, nowUs);
			return false;
		}
		const uint8_t* cipher = payload + NetProtocol::c_SecureControlSequenceBytes;
		NetCrypto::Mac mac{};
		std::memcpy(mac.data(), payload + NetProtocol::c_SecureControlSequenceBytes + cipherSize, NetProtocol::c_SecureControlTagBytes);
		NetCrypto::Nonce nonce{};
		NetCrypto::MakeNonce(sequence, nonce);
		std::vector<uint8_t> plaintext;
		if (!NetCrypto::AeadDecrypt(m_RxKey, nonce, m_SecurityContext.data(), m_SecurityContext.size(), cipher, cipherSize, mac, plaintext)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "encrypted control frame authentication failed", State::ProtocolError, nowUs);
			return false;
		}
		const uint16_t innerType = static_cast<uint16_t>(plaintext[0]) | (static_cast<uint16_t>(plaintext[1]) << 8);
		const bool innerAllowed = NetProtocol::IsKnownMessageType(innerType) && innerType != static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame) && innerType != static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest) && innerType != static_cast<uint16_t>(NetProtocol::MessageType::HandshakeResponse) && !NetProtocol::IsHandshakeSecurityMessageType(innerType);
		if (!innerAllowed) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid encrypted message type", State::ProtocolError, nowUs);
			return false;
		}
		++m_RxSequence;
		const bool processed = ProcessFrame(innerType, plaintext.data() + 2, plaintext.size() - 2, nowUs);
		NetCrypto::Wipe(plaintext.data(), plaintext.size());
		return processed;
	}

	bool NetConnection::ProcessFrame(uint16_t messageType, const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		switch (static_cast<NetProtocol::MessageType>(messageType)) {
			case NetProtocol::MessageType::HandshakeRequest:
				return HandleHandshakeRequest(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeResponse:
				return HandleHandshakeResponse(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeReject:
				return HandleHandshakeReject(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeCapabilities:
				return HandleHandshakeCapabilities(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeSecurityOffer:
				return HandleHandshakeSecurityOffer(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeAuth:
				return HandleHandshakeAuth(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeKeyConfirm:
				return HandleHandshakeKeyConfirm(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::HandshakeSecurityAccept:
				return HandleHandshakeSecurityAccept(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::EncryptedFrame:
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected encrypted frame", State::ProtocolError, nowUs);
				return false;
			case NetProtocol::MessageType::Ping:
				return HandlePing(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::Pong:
				return HandlePong(payload, payloadSize, nowUs);
			case NetProtocol::MessageType::Disconnect:
				return HandleDisconnect(payload, payloadSize, nowUs);
			default: {
				const bool modSyncType = NetProtocol::IsModSyncControlMessageType(messageType);
				if (NetProtocol::IsMatchControlMessageType(messageType) || NetProtocol::IsLobbyControlMessageType(messageType) || modSyncType) {
					// Phase 9 fail-closed: plaintext mod-sync negotiation is only allowed during a plaintext
					// handshake. A secure host policy or a security-configured client never permits mod-sync
					// frames before key confirmation (no pre-auth manifest/file disclosure).
					const bool securityInProgress = m_SecurityHandshakeActive || m_SecurityOfferSent || m_SecurityOfferReceived || m_SecureControlActive || m_SecurityPasswordRequired || m_SecurityEncryptionRequired;
					const bool hostSecurePolicy = m_IsHost && (m_AdmissionPolicy.RequireEncryption || m_AdmissionPolicy.PasswordRequired);
					const bool clientExpectsSecurity = !m_IsHost && !m_ClientPassword.empty();
					const bool allowedBeforeEstablished = modSyncType && m_State == State::Handshaking && !securityInProgress && !hostSecurePolicy && !clientExpectsSecurity && (m_IsHost ? m_ModSyncPending : true);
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
		if (m_State != State::Handshaking || m_SecurityOfferSent || m_SecurityAuthReceived) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "duplicate handshake request", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeRequest request;
		if (!NetProtocol::DecodeHandshakeRequestPayload(std::span<const uint8_t>(payload, payloadSize), request)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake request", State::ProtocolError, nowUs);
			return false;
		}
		m_RemotePlayerName = request.PlayerName;
		// N4: keep the request identity fields so the secret transcript (AuthContext/KeyContext) binds them.
		m_RemoteActivityName = request.ActivityName;
		m_RemoteScenarioName = request.ScenarioName;
		m_RemoteManifestDigest = request.ModManifestDigest;
		m_ClientNonce = request.ClientNonce;
		NetProtocol::HandshakeRejectReason rejectReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		const bool secureRequired = m_AdmissionPolicy.RequireEncryption || m_AdmissionPolicy.PasswordRequired;
		if (!NetProtocol::ValidateHandshakeRequest(request, m_AdmissionPolicy, rejectReason)) {
			if (rejectReason == NetProtocol::HandshakeRejectReason::ModMismatch && m_AdmissionPolicy.AllowModSync && m_ModSyncAttempts < 2 && !secureRequired) {
				// Phase 8 plaintext only: keep the connection in Handshaking so the host can exchange manifests
				// and offer explicit opt-in verified sync before any admission decision. Phase 9 fail-closed:
				// a secure host never begins plaintext manifest/sync negotiation before key confirmation.
				++m_ModSyncAttempts;
				m_ModSyncPending = true;
				m_LastReceiveUs = nowUs;
				return true;
			}
			// Pre-auth admission reject: no hostDigest detail is disclosed (no pre-auth admission oracle).
			// Detailed mismatch context stays local (host logs its manifest hex; client shows its own digest).
			// Phase 10: the host admission policy may supply a fixed, non-secret visible detail (restart-only
			// rejoin/spectator fallback text) for its ForcedReject only; FailWithReject normalizes and bounds
			// it to c_MaxRejectDetailBytes. Any other reject reason keeps the generated default detail.
			const bool useForcedDetail = m_AdmissionPolicy.ForcedReject.has_value() && rejectReason == *m_AdmissionPolicy.ForcedReject && !m_AdmissionPolicy.ForcedRejectDetail.empty();
			const std::string detail = useForcedDetail ? m_AdmissionPolicy.ForcedRejectDetail : (std::string("handshake rejected: ") + NetProtocol::HandshakeRejectReasonName(rejectReason));
			FailWithReject(rejectReason, detail, State::Rejected, nowUs);
			return false;
		}
		m_ModSyncPending = false;
		if (secureRequired) {
			if (!m_PeerCapabilitiesReceived) {
				const NetProtocol::HandshakeRejectReason reason = m_AdmissionPolicy.RequireEncryption ? NetProtocol::HandshakeRejectReason::EncryptionRequired : NetProtocol::HandshakeRejectReason::PasswordRequired;
				FailWithReject(reason, m_AdmissionPolicy.RequireEncryption ? "encryption required" : "password required", State::Rejected, nowUs);
				return false;
			}
			const bool capabilitiesOk = (m_PeerCapabilitiesFlags & NetProtocol::c_SecurityCapabilityAeadControl) != 0 && (m_PeerCapabilitiesFlags & NetProtocol::c_SecurityCapabilityUdpMac) != 0 && m_PeerCryptoSuite == NetProtocol::c_SupportedCryptoSuite;
			if (!capabilitiesOk) {
				FailWithReject(NetProtocol::HandshakeRejectReason::EncryptionRequired, "required crypto capability missing", State::Rejected, nowUs);
				return false;
			}
			if (!NetCrypto::GenerateKeyPair(m_LocalEphemeralPublic, m_LocalEphemeralSecret) || !NetCrypto::RandomBytes(m_HostChallenge.data(), m_HostChallenge.size())) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "secure handshake random source failed", State::ProtocolError, nowUs);
				return false;
			}
			m_SecurityPasswordRequired = m_AdmissionPolicy.PasswordRequired;
			m_SecurityEncryptionRequired = m_AdmissionPolicy.RequireEncryption;
			m_SecurityHandshakeActive = true;
			m_SecurityOfferSent = true;
			NetProtocol::HandshakeSecurityOffer offer;
			offer.Magic = NetProtocol::c_ProtocolMagic;
			offer.ProtocolVersion = NetProtocol::c_ProtocolVersion;
			offer.Flags = static_cast<uint16_t>((m_AdmissionPolicy.RequireEncryption ? NetProtocol::c_SecurityOfferFlagEncryptionRequired : 0) | (m_AdmissionPolicy.PasswordRequired ? NetProtocol::c_SecurityOfferFlagPasswordRequired : 0));
			offer.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
			offer.AssignedSlot = m_AssignedSlot;
			offer.SessionToken = m_SessionToken;
			offer.UdpPort = m_UdpPort;
			offer.HostNonce = m_HostNonce;
			offer.Challenge = m_HostChallenge;
			offer.HostEphemeralPublicKey = m_LocalEphemeralPublic;
			std::vector<uint8_t> offerPayload;
			if (!NetProtocol::EncodeHandshakeSecurityOfferPayload(offer, offerPayload)) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid host security handshake configuration", State::ProtocolError, nowUs);
				return false;
			}
			if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityOffer), offerPayload.data(), offerPayload.size())) {
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
				return false;
			}
			m_StateStartUs = nowUs;
			m_LastReceiveUs = nowUs;
			return true; // Remain Handshaking until password/key confirmation completes.
		}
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
		NetCrypto::WipeString(m_AdmissionPolicy.Password); // Plaintext session has no further use for a password.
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
		// Harden against downgrade: once a security offer was processed, keys derived or a password proof
		// sent (or a password configured for this join), a plaintext HandshakeResponse is rejected. The
		// plaintext path is only valid when no security was expected at all.
		if (m_SecurityOfferReceived || m_SecurityHandshakeActive || m_ClientSecurityKeysDerived || m_ClientPasswordSentProof || !m_ClientPassword.empty()) {
			FailWithReject(NetProtocol::HandshakeRejectReason::EncryptionRequired, "plaintext handshake response rejected after secure handshake started or required", State::Rejected, nowUs);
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
		ClearSecurityState();
		NetCrypto::WipeString(m_ClientPassword); // Not needed for a plaintext (host-did-not-require-security) session.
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
		WipePasswords();
		ClearSessionIdentity();
		return false;
	}

	std::vector<uint8_t> NetConnection::BuildSecurityContext() const {
		std::vector<uint8_t> context;
		context.reserve(160);
		auto appendU16 = [&context](uint16_t value) {
			context.push_back(static_cast<uint8_t>(value & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
		};
		auto appendU32 = [&context](uint32_t value) {
			context.push_back(static_cast<uint8_t>(value & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 16) & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 24) & 0xFFU));
		};
		auto appendU64 = [&context](uint64_t value) {
			for (size_t index = 0; index < 8; ++index) {
				context.push_back(static_cast<uint8_t>((value >> (index * 8)) & 0xFFU));
			}
		};
		static constexpr uint8_t c_Domain[8] = {'C', 'C', 'N', 'P', '9', 'K', 'E', 'Y'};
		context.insert(context.end(), c_Domain, c_Domain + sizeof(c_Domain));
		appendU32(NetProtocol::c_ProtocolMagic);
		appendU16(NetProtocol::c_ProtocolVersion);
		appendU16(NetProtocol::c_SupportedCryptoSuite);
		appendU32(m_SessionToken);
		context.push_back(m_AssignedSlot);
		context.push_back(0);
		appendU64(m_ClientNonce);
		appendU64(m_HostNonce);
		context.insert(context.end(), m_HostChallenge.begin(), m_HostChallenge.end());
		const NetCrypto::PublicKey& clientPublic = m_IsHost ? m_PeerEphemeralPublic : m_LocalEphemeralPublic;
		const NetCrypto::PublicKey& hostPublic = m_IsHost ? m_LocalEphemeralPublic : m_PeerEphemeralPublic;
		context.insert(context.end(), clientPublic.begin(), clientPublic.end());
		context.insert(context.end(), hostPublic.begin(), hostPublic.end());
		// N4: bind the offer UDP port and the HandshakeRequest identity fields carried by the request.
		// The host uses the request it received and the offer it sent (its configured m_UdpPort); the
		// client uses the request it sent and the offer it received (m_UdpPort from the offer). A
		// tampered port or player/activity/scenario name therefore changes the derived keys and fails
		// key confirmation.
		appendU16(m_UdpPort);
		AppendTranscriptString(context, m_IsHost ? m_RemotePlayerName : m_SentPlayerName);
		AppendTranscriptString(context, m_IsHost ? m_RemoteActivityName : m_SentActivityName);
		AppendTranscriptString(context, m_IsHost ? m_RemoteScenarioName : m_SentScenarioName);
		return context;
	}

	std::vector<uint8_t> NetConnection::BuildAuthContext() const {
		std::vector<uint8_t> context;
		context.reserve(40);
		auto appendU16 = [&context](uint16_t value) {
			context.push_back(static_cast<uint8_t>(value & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
		};
		auto appendU32 = [&context](uint32_t value) {
			context.push_back(static_cast<uint8_t>(value & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 16) & 0xFFU));
			context.push_back(static_cast<uint8_t>((value >> 24) & 0xFFU));
		};
		auto appendU64 = [&context](uint64_t value) {
			for (size_t index = 0; index < 8; ++index) {
				context.push_back(static_cast<uint8_t>((value >> (index * 8)) & 0xFFU));
			}
		};
		static constexpr uint8_t c_Domain[8] = {'C', 'C', 'N', 'P', '9', 'A', 'U', 'T'};
		context.insert(context.end(), c_Domain, c_Domain + sizeof(c_Domain));
		appendU32(NetProtocol::c_ProtocolMagic);
		appendU16(NetProtocol::c_ProtocolVersion);
		appendU16(NetProtocol::c_SupportedCryptoSuite);
		appendU64(m_ClientNonce);
		appendU64(m_HostNonce);
		context.push_back(m_AssignedSlot);
		appendU32(m_SessionToken);
		context.insert(context.end(), m_HostChallenge.begin(), m_HostChallenge.end());
		// H1: bind the proof to the security offer flags, advertised capabilities and both ephemeral
		// public keys so a MITM cannot substitute the client/host ephemeral key while forwarding the proof.
		const uint16_t offerFlags = static_cast<uint16_t>((m_SecurityEncryptionRequired ? NetProtocol::c_SecurityOfferFlagEncryptionRequired : 0) | (m_SecurityPasswordRequired ? NetProtocol::c_SecurityOfferFlagPasswordRequired : 0));
		appendU16(offerFlags);
		appendU16(m_IsHost ? m_PeerCapabilitiesFlags : m_LocalCapabilitiesFlags);
		const NetCrypto::PublicKey& clientPublic = m_IsHost ? m_PeerEphemeralPublic : m_LocalEphemeralPublic;
		const NetCrypto::PublicKey& hostPublic = m_IsHost ? m_LocalEphemeralPublic : m_PeerEphemeralPublic;
		context.insert(context.end(), clientPublic.begin(), clientPublic.end());
		context.insert(context.end(), hostPublic.begin(), hostPublic.end());
		// N4: same offer-port + request-identity binding as BuildSecurityContext (identical order).
		appendU16(m_UdpPort);
		AppendTranscriptString(context, m_IsHost ? m_RemotePlayerName : m_SentPlayerName);
		AppendTranscriptString(context, m_IsHost ? m_RemoteActivityName : m_SentActivityName);
		AppendTranscriptString(context, m_IsHost ? m_RemoteScenarioName : m_SentScenarioName);
		return context;
	}

	bool NetConnection::ComputeKeyConfirmation(const NetCrypto::Key& key, const char domain[8], NetCrypto::Digest& outTag) const {
		outTag.fill(0);
		std::vector<uint8_t> message;
		message.reserve(8 + m_SecurityContext.size());
		message.insert(message.end(), domain, domain + 8);
		message.insert(message.end(), m_SecurityContext.begin(), m_SecurityContext.end());
		const bool ok = NetCrypto::HashKeyed(outTag.data(), outTag.size(), key.data(), key.size(), message.data(), message.size());
		NetCrypto::Wipe(message.data(), message.size());
		return ok;
	}

	bool NetConnection::DeriveKeysFromShared(const NetCrypto::Key& sharedKey) {
		const std::vector<uint8_t> context = BuildSecurityContext();
		NetCrypto::Key clientToHost{};
		NetCrypto::Key hostToClient{};
		NetCrypto::Key clientToHostUdp{};
		NetCrypto::Key hostToClientUdp{};
		if (!NetCrypto::DeriveSessionKeys(sharedKey, context.data(), context.size(), clientToHost, hostToClient, clientToHostUdp, hostToClientUdp)) {
			NetCrypto::WipeKey(clientToHost);
			NetCrypto::WipeKey(hostToClient);
			NetCrypto::WipeKey(clientToHostUdp);
			NetCrypto::WipeKey(hostToClientUdp);
			return false;
		}
		m_SecurityContext = context;
		if (m_IsHost) {
			m_TxKey = hostToClient;
			m_RxKey = clientToHost;
			m_TxUdpMacKey = hostToClientUdp;
			m_RxUdpMacKey = clientToHostUdp;
		} else {
			m_TxKey = clientToHost;
			m_RxKey = hostToClient;
			m_TxUdpMacKey = clientToHostUdp;
			m_RxUdpMacKey = hostToClientUdp;
		}
		NetCrypto::WipeKey(clientToHost);
		NetCrypto::WipeKey(hostToClient);
		NetCrypto::WipeKey(clientToHostUdp);
		NetCrypto::WipeKey(hostToClientUdp);
		return true;
	}

	bool NetConnection::HandleHandshakeCapabilities(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (!m_IsHost) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake capabilities", State::ProtocolError, nowUs);
			return false;
		}
		if (m_State != State::Handshaking || m_PeerCapabilitiesReceived || m_SecurityOfferSent || !m_RemotePlayerName.empty()) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake capabilities order", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeCapabilities capabilities;
		if (!NetProtocol::DecodeHandshakeCapabilitiesPayload(std::span<const uint8_t>(payload, payloadSize), capabilities)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake capabilities", State::ProtocolError, nowUs);
			return false;
		}
		m_PeerCapabilitiesReceived = true;
		m_PeerCapabilitiesFlags = capabilities.Flags;
		m_PeerCryptoSuite = capabilities.CryptoSuite;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		return true;
	}

	bool NetConnection::HandleHandshakeSecurityOffer(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_IsHost || m_State != State::Handshaking || m_SecurityOfferReceived) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected security offer", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeSecurityOffer offer;
		if (!NetProtocol::DecodeHandshakeSecurityOfferPayload(std::span<const uint8_t>(payload, payloadSize), offer)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed security offer", State::ProtocolError, nowUs);
			return false;
		}
		m_AssignedSlot = offer.AssignedSlot;
		m_SessionToken = offer.SessionToken;
		m_UdpPort = offer.UdpPort;
		m_HostNonce = offer.HostNonce;
		m_HostChallenge = offer.Challenge;
		m_PeerEphemeralPublic = offer.HostEphemeralPublicKey;
		m_SecurityEncryptionRequired = (offer.Flags & NetProtocol::c_SecurityOfferFlagEncryptionRequired) != 0;
		m_SecurityPasswordRequired = (offer.Flags & NetProtocol::c_SecurityOfferFlagPasswordRequired) != 0;
		m_SecurityOfferReceived = true;
		m_SecurityHandshakeActive = true;
		m_SecureSession = false; // Only set after HostConfirm (HandshakeSecurityAccept) is verified.
		if (!m_ClientPassword.empty() && !m_SecurityPasswordRequired) {
			// A client configured with a join password expects password-authenticated host mode; an offer
			// that does not request password authentication is rejected fail-closed (no flag stripping).
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "host offer did not request password authentication", State::Rejected, nowUs);
			return false;
		}
		if (!NetCrypto::GenerateKeyPair(m_LocalEphemeralPublic, m_LocalEphemeralSecret)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "secure handshake random source failed", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeAuth auth;
		auth.Magic = NetProtocol::c_ProtocolMagic;
		auth.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		auth.Flags = NetProtocol::c_SecurityAuthFlagKeyExchange;
		auth.ClientNonce = m_ClientNonce;
		auth.ClientEphemeralPublicKey = m_LocalEphemeralPublic;
		auth.AuthProof.fill(0);
		NetCrypto::Key passwordKey{};
		bool havePasswordKey = false;
		// Only send a password proof when the host offer requests password authentication (not merely
		// because a local password was configured); this prevents unsolicited proof leakage.
		if (m_SecurityPasswordRequired && !m_ClientPassword.empty()) {
			if (!NetCrypto::DerivePasswordKey(m_ClientPassword, m_HostChallenge.data(), 16, passwordKey)) {
				FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "password proof derivation failed", State::Rejected, nowUs);
				return false;
			}
			havePasswordKey = true;
			auth.Flags = static_cast<uint16_t>(auth.Flags | NetProtocol::c_SecurityAuthFlagPasswordProvided);
			std::vector<uint8_t> authContext = BuildAuthContext();
			NetCrypto::Digest proof{};
			const bool proofComputed = NetCrypto::ComputePasswordProofWithKey(passwordKey, authContext.data(), authContext.size(), m_HostChallenge.data(), proof);
			NetCrypto::Wipe(authContext.data(), authContext.size());
			if (!proofComputed) {
				NetCrypto::WipeDigest(proof);
				NetCrypto::WipeKey(passwordKey);
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "password proof derivation failed", State::ProtocolError, nowUs);
				return false;
			}
			auth.AuthProof = proof;
			NetCrypto::WipeDigest(proof);
			m_ClientPasswordSentProof = true;
		}
		std::vector<uint8_t> authPayload;
		if (!NetProtocol::EncodeHandshakeAuthPayload(auth, authPayload)) {
			NetCrypto::WipeKey(passwordKey);
			NetCrypto::WipeDigest(auth.AuthProof);
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid client security response", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::WipeDigest(auth.AuthProof);
		if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth), authPayload.data(), authPayload.size())) {
			NetCrypto::Wipe(authPayload.data(), authPayload.size());
			NetCrypto::WipeKey(passwordKey);
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::Wipe(authPayload.data(), authPayload.size());
		NetCrypto::Key sharedKey{};
		if (!NetCrypto::ComputeKeyExchange(m_LocalEphemeralSecret, m_PeerEphemeralPublic, sharedKey)) {
			NetCrypto::WipeKey(passwordKey);
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "key exchange failed", State::Rejected, nowUs);
			return false;
		}
		NetCrypto::Key boundKey{};
		const NetCrypto::Key* sessionMaterial = &sharedKey;
		if (havePasswordKey) {
			if (!NetCrypto::MixPasswordKey(passwordKey, sharedKey, boundKey)) {
				NetCrypto::WipeKey(passwordKey);
				NetCrypto::WipeKey(boundKey);
				NetCrypto::WipeKey(sharedKey);
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "session key derivation failed", State::ProtocolError, nowUs);
				return false;
			}
			sessionMaterial = &boundKey;
		}
		const bool derived = DeriveKeysFromShared(*sessionMaterial);
		NetCrypto::WipeKey(passwordKey);
		NetCrypto::WipeKey(boundKey);
		NetCrypto::WipeKey(sharedKey);
		NetCrypto::WipeSecret(m_LocalEphemeralSecret); // Ephemeral X25519 secret no longer needed after key derivation.
		if (!derived) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "session key derivation failed", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::Digest clientConfirm{};
		static constexpr char c_ClientConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'C', 'C', 'F'};
		if (!ComputeKeyConfirmation(m_TxKey, c_ClientConfirmDomain, clientConfirm)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "key confirmation failed", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeKeyConfirm confirm;
		confirm.Magic = NetProtocol::c_ProtocolMagic;
		confirm.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		confirm.ClientConfirm = clientConfirm;
		confirm.Reserved = 0;
		std::vector<uint8_t> confirmPayload;
		if (!NetProtocol::EncodeHandshakeKeyConfirmPayload(confirm, confirmPayload)) {
			NetCrypto::WipeDigest(clientConfirm);
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid key confirmation", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::WipeDigest(clientConfirm);
		if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeKeyConfirm), confirmPayload.data(), confirmPayload.size())) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
			return false;
		}
		m_ClientSecurityKeysDerived = true;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		return true;
	}

	bool NetConnection::HandleHandshakeAuth(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (!m_IsHost || m_State != State::Handshaking || !m_SecurityOfferSent || m_SecurityAuthReceived) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected handshake auth", State::ProtocolError, nowUs);
			return false;
		}
		if (!ConsumeAuthAttempt(nowUs)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "authentication rate limited", State::RateLimited, nowUs);
			return false;
		}
		NetProtocol::HandshakeAuth auth;
		if (!NetProtocol::DecodeHandshakeAuthPayload(std::span<const uint8_t>(payload, payloadSize), auth)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed handshake auth", State::ProtocolError, nowUs);
			return false;
		}
		if ((auth.Flags & NetProtocol::c_SecurityAuthFlagKeyExchange) == 0 || auth.ClientNonce != m_ClientNonce) {
			NetCrypto::WipeDigest(auth.AuthProof);
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid handshake auth", State::ProtocolError, nowUs);
			return false;
		}
		m_PeerEphemeralPublic = auth.ClientEphemeralPublicKey;
		NetCrypto::Key passwordKey{};
		bool havePasswordKey = false;
		if (m_SecurityPasswordRequired) {
			if ((auth.Flags & NetProtocol::c_SecurityAuthFlagPasswordProvided) == 0) {
				NetCrypto::WipeDigest(auth.AuthProof);
				FailWithReject(NetProtocol::HandshakeRejectReason::PasswordRequired, "password required", State::Rejected, nowUs);
				return false;
			}
			if (!NetCrypto::DerivePasswordKey(m_AdmissionPolicy.Password, m_HostChallenge.data(), 16, passwordKey)) {
				NetCrypto::WipeDigest(auth.AuthProof);
				NetCrypto::WipeKey(passwordKey);
				FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "authentication failed", State::Rejected, nowUs);
				return false;
			}
			havePasswordKey = true;
			std::vector<uint8_t> authContext = BuildAuthContext();
			NetCrypto::Digest computedProof{};
			const bool proofComputed = NetCrypto::ComputePasswordProofWithKey(passwordKey, authContext.data(), authContext.size(), m_HostChallenge.data(), computedProof);
			NetCrypto::Wipe(authContext.data(), authContext.size());
			const bool proofOk = proofComputed && NetCrypto::Verify32(computedProof.data(), auth.AuthProof.data());
			NetCrypto::WipeDigest(computedProof);
			NetCrypto::WipeDigest(auth.AuthProof);
			if (!proofOk) {
				NetCrypto::WipeKey(passwordKey);
				FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "authentication failed", State::Rejected, nowUs);
				return false;
			}
			m_PasswordAuthenticated = true;
		} else {
			NetCrypto::WipeDigest(auth.AuthProof);
		}
		NetCrypto::Key sharedKey{};
		if (!NetCrypto::ComputeKeyExchange(m_LocalEphemeralSecret, m_PeerEphemeralPublic, sharedKey)) {
			NetCrypto::WipeKey(passwordKey);
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "key exchange failed", State::Rejected, nowUs);
			return false;
		}
		NetCrypto::Key boundKey{};
		const NetCrypto::Key* sessionMaterial = &sharedKey;
		if (havePasswordKey) {
			if (!NetCrypto::MixPasswordKey(passwordKey, sharedKey, boundKey)) {
				NetCrypto::WipeKey(passwordKey);
				NetCrypto::WipeKey(boundKey);
				NetCrypto::WipeKey(sharedKey);
				FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "session key derivation failed", State::ProtocolError, nowUs);
				return false;
			}
			sessionMaterial = &boundKey;
		}
		const bool derived = DeriveKeysFromShared(*sessionMaterial);
		NetCrypto::WipeKey(passwordKey);
		NetCrypto::WipeKey(boundKey);
		NetCrypto::WipeKey(sharedKey);
		NetCrypto::WipeSecret(m_LocalEphemeralSecret); // Ephemeral X25519 secret no longer needed after key derivation.
		if (!derived) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "session key derivation failed", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::WipeString(m_AdmissionPolicy.Password); // Secret no longer needed after proof verification/keys.
		m_SecurityAuthReceived = true;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		return true;
	}

	bool NetConnection::HandleHandshakeKeyConfirm(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (!m_IsHost || m_State != State::Handshaking || !m_SecurityAuthReceived || m_SecureControlActive) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected key confirmation", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeKeyConfirm confirm;
		if (!NetProtocol::DecodeHandshakeKeyConfirmPayload(std::span<const uint8_t>(payload, payloadSize), confirm)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed key confirmation", State::ProtocolError, nowUs);
			return false;
		}
		static constexpr char c_ClientConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'C', 'C', 'F'};
		static constexpr char c_HostConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'H', 'C', 'F'};
		NetCrypto::Digest expectedClient{};
		const bool clientConfirmOk = ComputeKeyConfirmation(m_RxKey, c_ClientConfirmDomain, expectedClient) && NetCrypto::Verify32(expectedClient.data(), confirm.ClientConfirm.data());
		NetCrypto::WipeDigest(expectedClient);
		NetCrypto::WipeDigest(confirm.ClientConfirm);
		if (!clientConfirmOk) {
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "key confirmation failed", State::Rejected, nowUs);
			return false;
		}
		NetCrypto::Digest hostConfirm{};
		if (!ComputeKeyConfirmation(m_TxKey, c_HostConfirmDomain, hostConfirm)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "key confirmation failed", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeSecurityAccept accept;
		accept.Magic = NetProtocol::c_ProtocolMagic;
		accept.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		accept.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
		accept.HostConfirm = hostConfirm;
		NetCrypto::WipeDigest(hostConfirm);
		std::vector<uint8_t> acceptPayload;
		if (!NetProtocol::EncodeHandshakeSecurityAcceptPayload(accept, acceptPayload)) {
			NetCrypto::WipeDigest(accept.HostConfirm);
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "invalid security accept", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::WipeDigest(accept.HostConfirm);
		if (!EnqueueFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityAccept), acceptPayload.data(), acceptPayload.size())) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "send queue full", State::ProtocolError, nowUs);
			return false;
		}
		NetCrypto::WipeString(m_AdmissionPolicy.Password); // Secret no longer needed after authentication/keys.
		m_SecureControlActive = true;
		m_SecureSession = true;
		m_TxSequence = 1;
		m_RxSequence = 1;
		m_State = State::Established;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
		return true;
	}

	bool NetConnection::HandleHandshakeSecurityAccept(const uint8_t* payload, size_t payloadSize, uint64_t nowUs) {
		if (m_IsHost || m_State != State::Handshaking || !m_SecurityOfferReceived || !m_ClientSecurityKeysDerived || m_SecureControlActive) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "unexpected security accept", State::ProtocolError, nowUs);
			return false;
		}
		NetProtocol::HandshakeSecurityAccept accept;
		if (!NetProtocol::DecodeHandshakeSecurityAcceptPayload(std::span<const uint8_t>(payload, payloadSize), accept)) {
			FailWithReject(NetProtocol::HandshakeRejectReason::ProtocolError, "malformed security accept", State::ProtocolError, nowUs);
			return false;
		}
		static constexpr char c_HostConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'H', 'C', 'F'};
		NetCrypto::Digest expectedHost{};
		const bool confirmOk = ComputeKeyConfirmation(m_RxKey, c_HostConfirmDomain, expectedHost) && NetCrypto::Verify32(expectedHost.data(), accept.HostConfirm.data());
		NetCrypto::WipeDigest(expectedHost);
		NetCrypto::WipeDigest(accept.HostConfirm);
		if (!confirmOk) {
			FailWithReject(NetProtocol::HandshakeRejectReason::AuthFailed, "host key confirmation failed", State::Rejected, nowUs);
			return false;
		}
		// HostConfirm is keyed by the session key, which is mixed with the Argon2id PasswordKey in password
		// mode: a valid constant-time HostConfirm authenticates the host as knowing the password.
		if (m_SecurityPasswordRequired && m_ClientPasswordSentProof) {
			m_PasswordAuthenticated = true;
		}
		NetCrypto::WipeString(m_ClientPassword); // Secret no longer needed after authentication/keys.
		NetCrypto::WipeSecret(m_LocalEphemeralSecret);
		m_SecureControlActive = true;
		m_SecureSession = true;
		m_TxSequence = 1;
		m_RxSequence = 1;
		m_State = State::Established;
		m_StateStartUs = nowUs;
		m_LastReceiveUs = nowUs;
		m_NextHeartbeatUs = nowUs + m_HeartbeatIntervalUs;
		return true;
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
			if (BuildOutboundFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeReject), rejectPayload.data(), rejectPayload.size(), frame)) {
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
		WipePasswords();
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
		WipePasswords();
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
		// Legacy plaintext UDP helper (Phase 4/5 tests only). Fail closed once AEAD keys are active:
		// production secure sessions send token-bound `InputPacketSecure` datagrams through
		// MultiplayerMan's shared UDP socket with ComputeOutboundUdpMac/VerifyInboundUdp.
		if (m_SecureControlActive) {
			return false;
		}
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
		if (m_SecureControlActive) {
			// Legacy plaintext UDP helper: fail closed for secure sessions (see SendUdpMessage).
			return UdpReceiveStatus::Error;
		}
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

	bool NetConnection::ComputeOutboundUdpMac(uint32_t tick, const uint8_t* payload, size_t payloadSize, uint8_t outMac[NetProtocol::c_SecureUdpMacBytes]) const {
		if (!m_SecureControlActive || !m_SecureSession || outMac == nullptr || (payloadSize > 0 && payload == nullptr)) {
			return false;
		}
		NetCrypto::Digest mac{};
		if (!NetCrypto::ComputeUdpMac(m_TxUdpMacKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, m_SessionToken, GetOutboundUdpDirection(), m_AssignedSlot, tick, payload, payloadSize, mac)) {
			return false;
		}
		std::memcpy(outMac, mac.data(), NetProtocol::c_SecureUdpMacBytes);
		NetCrypto::WipeDigest(mac);
		return true;
	}

	NetConnection::UdpSecurityStatus NetConnection::VerifyInboundUdp(uint32_t tick, const uint8_t* payload, size_t payloadSize, const uint8_t mac[NetProtocol::c_SecureUdpMacBytes]) {
		if (!m_SecureControlActive || !m_SecureSession) {
			return UdpSecurityStatus::NotSecure;
		}
		if (mac == nullptr || (payloadSize > 0 && payload == nullptr)) {
			return UdpSecurityStatus::BadMac;
		}
		NetCrypto::Digest computed{};
		if (!NetCrypto::ComputeUdpMac(m_RxUdpMacKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, m_SessionToken, GetInboundUdpDirection(), m_AssignedSlot, tick, payload, payloadSize, computed)) {
			return UdpSecurityStatus::BadMac;
		}
		NetCrypto::Digest received{};
		std::memcpy(received.data(), mac, received.size());
		const bool macOk = NetCrypto::Verify32(computed.data(), received.data());
		NetCrypto::WipeDigest(computed);
		NetCrypto::WipeDigest(received);
		if (!macOk) {
			return UdpSecurityStatus::BadMac;
		}
		if (!m_UdpHasReplayHighest) {
			m_UdpHasReplayHighest = true;
			m_UdpReplayHighest = tick;
			m_UdpReplayBitmap = 1ULL;
			return UdpSecurityStatus::Ok;
		}
		// Serial-number comparison handles uint32 tick wrap (2^32 ticks ~ 828 days at 60 Hz; session ticks
		// are far below 2^31). Differences forward by less than 2^31 are newer; otherwise older/equal.
		const uint32_t delta = tick - m_UdpReplayHighest;
		if (delta != 0 && delta < 0x80000000U) {
			const uint64_t shift = static_cast<uint64_t>(delta);
			m_UdpReplayBitmap = shift >= 64ULL ? 1ULL : ((m_UdpReplayBitmap << shift) | 1ULL);
			m_UdpReplayHighest = tick;
			return UdpSecurityStatus::Ok;
		}
		const uint64_t age = delta == 0 ? 0ULL : (0x100000000ULL - static_cast<uint64_t>(delta));
		if (age >= NetProtocol::c_UdpTickReplayWindowTicks) {
			return UdpSecurityStatus::ReplayOrTooOld;
		}
		const uint64_t bit = 1ULL << age;
		if ((m_UdpReplayBitmap & bit) != 0) {
			return UdpSecurityStatus::ReplayOrTooOld;
		}
		m_UdpReplayBitmap |= bit;
		return UdpSecurityStatus::Ok;
	}

} // namespace RTE
