#include "NetProtocol.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace RTE {

	namespace NetProtocol {

		namespace {

			bool DecodeUtf8CodePoint(std::string_view input, size_t& index, uint32_t& outCodePoint) {
				const size_t start = index;
				if (start >= input.size()) {
					return false;
				}
				const uint8_t first = static_cast<uint8_t>(input[start]);
				if (first < 0x80) {
					outCodePoint = first;
					index = start + 1;
					return true;
				}
				auto isContinuation = [](uint8_t byte) { return (byte & 0xC0U) == 0x80U; };
				if (first >= 0xC2U && first <= 0xDFU) {
					if (start + 1 >= input.size()) {
						return false;
					}
					const uint8_t second = static_cast<uint8_t>(input[start + 1]);
					if (!isContinuation(second)) {
						return false;
					}
					outCodePoint = ((static_cast<uint32_t>(first) & 0x1FU) << 6) | (static_cast<uint32_t>(second) & 0x3FU);
					if (outCodePoint < 0x80U) {
						return false;
					}
					index = start + 2;
					return true;
				}
				if (first >= 0xE0U && first <= 0xEFU) {
					if (start + 2 >= input.size()) {
						return false;
					}
					const uint8_t second = static_cast<uint8_t>(input[start + 1]);
					const uint8_t third = static_cast<uint8_t>(input[start + 2]);
					if (!isContinuation(second) || !isContinuation(third)) {
						return false;
					}
					outCodePoint = ((static_cast<uint32_t>(first) & 0x0FU) << 12) | ((static_cast<uint32_t>(second) & 0x3FU) << 6) | (static_cast<uint32_t>(third) & 0x3FU);
					if (outCodePoint < 0x800U || (outCodePoint >= 0xD800U && outCodePoint <= 0xDFFFU)) {
						return false;
					}
					index = start + 3;
					return true;
				}
				if (first >= 0xF0U && first <= 0xF4U) {
					if (start + 3 >= input.size()) {
						return false;
					}
					const uint8_t second = static_cast<uint8_t>(input[start + 1]);
					const uint8_t third = static_cast<uint8_t>(input[start + 2]);
					const uint8_t fourth = static_cast<uint8_t>(input[start + 3]);
					if (!isContinuation(second) || !isContinuation(third) || !isContinuation(fourth)) {
						return false;
					}
					outCodePoint = ((static_cast<uint32_t>(first) & 0x07U) << 18) | ((static_cast<uint32_t>(second) & 0x3FU) << 12) | ((static_cast<uint32_t>(third) & 0x3FU) << 6) | (static_cast<uint32_t>(fourth) & 0x3FU);
					if (outCodePoint < 0x10000U || outCodePoint > 0x10FFFFU) {
						return false;
					}
					index = start + 4;
					return true;
				}
				return false;
			}

			bool IsControlCodePoint(uint32_t codePoint) {
				return codePoint < 0x20U || (codePoint >= 0x7FU && codePoint <= 0x9FU);
			}

		} // namespace

		NetReader::NetReader(const uint8_t* data, size_t size) :
		    m_Data(data), m_Size(data ? size : 0) {}

		NetReader::NetReader(std::span<const uint8_t> data) :
		    m_Data(data.data()), m_Size(data.data() ? data.size() : 0) {}

		bool NetReader::ReadU8(uint8_t& outValue) {
			if (!m_Ok || Remaining() < 1) {
				m_Ok = false;
				return false;
			}
			outValue = m_Data[m_Offset++];
			return true;
		}

		bool NetReader::ReadU16(uint16_t& outValue) {
			uint8_t bytes[2] = {0, 0};
			if (!ReadBytes(bytes, 2)) {
				return false;
			}
			outValue = static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8);
			return true;
		}

		bool NetReader::ReadU32(uint32_t& outValue) {
			uint8_t bytes[4] = {0, 0, 0, 0};
			if (!ReadBytes(bytes, 4)) {
				return false;
			}
			outValue = static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) | (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
			return true;
		}

		bool NetReader::ReadU64(uint64_t& outValue) {
			uint8_t bytes[8] = {0, 0, 0, 0, 0, 0, 0, 0};
			if (!ReadBytes(bytes, 8)) {
				return false;
			}
			uint64_t value = 0;
			for (int index = 7; index >= 0; --index) {
				value = (value << 8) | static_cast<uint64_t>(bytes[index]);
			}
			outValue = value;
			return true;
		}

		bool NetReader::ReadBytes(uint8_t* outBuffer, size_t count) {
			if (!m_Ok) {
				return false;
			}
			if (count == 0) {
				return true;
			}
			if (outBuffer == nullptr || count > Remaining()) {
				m_Ok = false;
				return false;
			}
			std::copy(m_Data + m_Offset, m_Data + m_Offset + count, outBuffer);
			m_Offset += count;
			return true;
		}

		bool NetReader::ReadDigest(ModManifestDigest& outDigest) {
			return ReadBytes(outDigest.data(), outDigest.size());
		}

		bool NetReader::ReadString(std::string& outValue, size_t maxBytes) {
			outValue.clear();
			uint16_t length = 0;
			if (!ReadU16(length)) {
				return false;
			}
			const size_t byteLength = static_cast<size_t>(length);
			if (byteLength > maxBytes || byteLength > Remaining()) {
				m_Ok = false;
				return false;
			}
			std::string_view raw;
			if (byteLength > 0) {
				raw = std::string_view(reinterpret_cast<const char*>(m_Data + m_Offset), byteLength);
			}
			std::string stripped;
			if (!StripControlCharacters(raw, stripped)) {
				m_Ok = false;
				return false;
			}
			outValue = std::move(stripped);
			m_Offset += byteLength;
			return true;
		}

		bool NetWriter::WriteU8(uint8_t value) {
			m_Data.push_back(value);
			return true;
		}

		bool NetWriter::WriteU16(uint16_t value) {
			m_Data.push_back(static_cast<uint8_t>(value & 0xFFU));
			m_Data.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
			return true;
		}

		bool NetWriter::WriteU32(uint32_t value) {
			m_Data.push_back(static_cast<uint8_t>(value & 0xFFU));
			m_Data.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
			m_Data.push_back(static_cast<uint8_t>((value >> 16) & 0xFFU));
			m_Data.push_back(static_cast<uint8_t>((value >> 24) & 0xFFU));
			return true;
		}

		bool NetWriter::WriteU64(uint64_t value) {
			for (int index = 0; index < 8; ++index) {
				m_Data.push_back(static_cast<uint8_t>((value >> (index * 8)) & 0xFFU));
			}
			return true;
		}

		bool NetWriter::WriteBytes(const uint8_t* data, size_t count) {
			if (count == 0) {
				return true;
			}
			if (data == nullptr) {
				return false;
			}
			m_Data.insert(m_Data.end(), data, data + count);
			return true;
		}

		bool NetWriter::WriteDigest(const ModManifestDigest& digest) {
			return WriteBytes(digest.data(), digest.size());
		}

		bool NetWriter::WriteString(std::string_view value, size_t maxBytes) {
			std::string normalized;
			if (!StripControlCharacters(value, normalized)) {
				return false;
			}
			if (normalized.size() > maxBytes || normalized.size() > 0xFFFFU) {
				return false;
			}
			if (!WriteU16(static_cast<uint16_t>(normalized.size()))) {
				return false;
			}
			return WriteBytes(reinterpret_cast<const uint8_t*>(normalized.data()), normalized.size());
		}

		std::vector<uint8_t> NetWriter::TakeData() {
			std::vector<uint8_t> result = std::move(m_Data);
			m_Data.clear();
			return result;
		}

		TokenBucketRateLimiter::TokenBucketRateLimiter(uint32_t burstCapacity, uint32_t refillPerSecond) {
			m_Capacity = burstCapacity == 0 ? 1 : burstCapacity;
			m_RefillPerSecond = refillPerSecond;
			m_Tokens = 0;
			m_LastRefillUs = 0;
			m_CarryUnits = 0;
			m_Initialized = false;
		}

		void TokenBucketRateLimiter::Refill(uint64_t nowUs) {
			if (!m_Initialized) {
				m_Initialized = true;
				m_LastRefillUs = nowUs;
				m_Tokens = m_Capacity;
				m_CarryUnits = 0;
				return;
			}
			if (nowUs <= m_LastRefillUs) {
				return;
			}
			const uint64_t elapsedUs = nowUs - m_LastRefillUs;
			m_LastRefillUs = nowUs;
			if (m_RefillPerSecond == 0) {
				return;
			}
			const uint64_t deficit = static_cast<uint64_t>(m_Capacity - m_Tokens);
			if (deficit == 0) {
				m_CarryUnits = 0;
				return;
			}
			const uint64_t rate = static_cast<uint64_t>(m_RefillPerSecond);
			// deficit * 1e6 fits in u64: uint32 capacity max (~4.3e9) * 1e6 < 1.85e19.
			const uint64_t neededUnits = deficit * 1000000ULL;
			// This threshold guarantees that elapsedUs * rate cannot overflow u64 after the compare.
			if (elapsedUs > neededUnits / rate + 1ULL) {
				m_Tokens = m_Capacity;
				m_CarryUnits = 0;
				return;
			}
			const uint64_t totalUnits = elapsedUs * rate + m_CarryUnits;
			uint64_t added = totalUnits / 1000000ULL;
			m_CarryUnits = totalUnits % 1000000ULL;
			if (added > deficit) {
				added = deficit;
			}
			if (added > 0) {
				m_Tokens += static_cast<uint32_t>(added);
				if (m_Tokens == m_Capacity) {
					m_CarryUnits = 0;
				}
			}
		}

		bool TokenBucketRateLimiter::Consume(uint64_t nowUs, uint32_t cost) {
			if (cost == 0) {
				return true;
			}
			Refill(nowUs);
			if (cost > m_Tokens) {
				return false;
			}
			m_Tokens -= cost;
			return true;
		}

		void TokenBucketRateLimiter::Reset() {
			m_Tokens = 0;
			m_LastRefillUs = 0;
			m_CarryUnits = 0;
			m_Initialized = false;
		}

		uint64_t GetMonotonicTimeMicroseconds() {
			const auto count = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			return count > 0 ? static_cast<uint64_t>(count) : 0ULL;
		}

		bool IsValidUtf8(std::string_view input) {
			size_t index = 0;
			while (index < input.size()) {
				uint32_t codePoint = 0;
				if (!DecodeUtf8CodePoint(input, index, codePoint)) {
					return false;
				}
			}
			return true;
		}

		bool StripControlCharacters(std::string_view input, std::string& outValue) {
			outValue.clear();
			size_t index = 0;
			while (index < input.size()) {
				const size_t start = index;
				uint32_t codePoint = 0;
				if (!DecodeUtf8CodePoint(input, index, codePoint)) {
					outValue.clear();
					return false;
				}
				if (!IsControlCodePoint(codePoint)) {
					outValue.append(input.data() + start, index - start);
				}
			}
			return true;
		}

		bool NormalizeUtf8Text(std::string_view input, size_t maxBytes, std::string& outValue) {
			std::string stripped;
			if (!StripControlCharacters(input, stripped)) {
				outValue.clear();
				return false;
			}
			const std::string_view view(stripped);
			size_t index = 0;
			size_t end = 0;
			while (index < view.size()) {
				const size_t start = index;
				uint32_t codePoint = 0;
				if (!DecodeUtf8CodePoint(view, index, codePoint)) {
					outValue.clear();
					return false;
				}
				if (index - start > maxBytes || index > maxBytes) {
					break;
				}
				end = index;
			}
			outValue.assign(view.data(), end);
			return true;
		}

		bool NormalizePlayerName(std::string_view input, std::string& outValue) {
			return NormalizeUtf8Text(input, c_MaxPlayerNameBytes, outValue);
		}

		const char* HandshakeRejectReasonName(HandshakeRejectReason reason) {
			switch (reason) {
				case HandshakeRejectReason::VersionMismatch:
					return "VersionMismatch";
				case HandshakeRejectReason::GameVersionMismatch:
					return "GameVersionMismatch";
				case HandshakeRejectReason::ActivityMismatch:
					return "ActivityMismatch";
				case HandshakeRejectReason::ScenarioMismatch:
					return "ScenarioMismatch";
				case HandshakeRejectReason::ModMismatch:
					return "ModMismatch";
				case HandshakeRejectReason::Full:
					return "Full";
				case HandshakeRejectReason::PasswordRequired:
					return "PasswordRequired";
				case HandshakeRejectReason::AuthFailed:
					return "AuthFailed";
				case HandshakeRejectReason::ProtocolError:
					return "ProtocolError";
				case HandshakeRejectReason::Timeout:
					return "Timeout";
				case HandshakeRejectReason::ShuttingDown:
					return "ShuttingDown";
				default:
					return "Unknown";
			}
		}

		const char* SessionStateName(SessionState state) {
			switch (state) {
				case SessionState::Idle:
					return "Idle";
				case SessionState::WaitingForConfig:
					return "WaitingForConfig";
				case SessionState::ConfigAck:
					return "ConfigAck";
				case SessionState::Ready:
					return "Ready";
				case SessionState::Started:
					return "Started";
				default:
					return "Unknown";
			}
		}

		bool IsValidSessionTransition(SessionState from, SessionState to) {
			switch (from) {
				case SessionState::Idle:
					return to == SessionState::WaitingForConfig;
				case SessionState::WaitingForConfig:
					return to == SessionState::ConfigAck;
				case SessionState::ConfigAck:
					return to == SessionState::Ready;
				case SessionState::Ready:
					return to == SessionState::Started;
				default:
					return false;
			}
		}

		bool AdvanceSessionState(SessionState& state, SessionState next) {
			if (!IsValidSessionTransition(state, next)) {
				return false;
			}
			state = next;
			return true;
		}

		bool EncodeFrame(uint16_t type, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outFrame) {
			if (payloadSize > c_MaxMessagePayloadBytes || (payloadSize > 0 && payload == nullptr)) {
				return false;
			}
			outFrame.clear();
			outFrame.reserve(c_FrameHeaderBytes + payloadSize);
			outFrame.push_back(static_cast<uint8_t>(payloadSize & 0xFFU));
			outFrame.push_back(static_cast<uint8_t>((payloadSize >> 8) & 0xFFU));
			outFrame.push_back(static_cast<uint8_t>((payloadSize >> 16) & 0xFFU));
			outFrame.push_back(static_cast<uint8_t>((payloadSize >> 24) & 0xFFU));
			outFrame.push_back(static_cast<uint8_t>(type & 0xFFU));
			outFrame.push_back(static_cast<uint8_t>((type >> 8) & 0xFFU));
			if (payloadSize > 0) {
				outFrame.insert(outFrame.end(), payload, payload + payloadSize);
			}
			return true;
		}

		bool DecodeFrameHeader(const uint8_t* data, size_t size, uint16_t& outType, uint32_t& outPayloadLength) {
			if (data == nullptr || size < c_FrameHeaderBytes) {
				return false;
			}
			const uint32_t payloadLength = static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
			if (payloadLength > c_MaxMessagePayloadBytes) {
				return false;
			}
			outType = static_cast<uint16_t>(data[4]) | (static_cast<uint16_t>(data[5]) << 8);
			outPayloadLength = payloadLength;
			return true;
		}

		bool IsKnownMessageType(uint16_t type) {
			switch (type) {
				case static_cast<uint16_t>(MessageType::HandshakeRequest):
				case static_cast<uint16_t>(MessageType::HandshakeResponse):
				case static_cast<uint16_t>(MessageType::HandshakeReject):
				case static_cast<uint16_t>(MessageType::Ping):
				case static_cast<uint16_t>(MessageType::Pong):
				case static_cast<uint16_t>(MessageType::Disconnect):
					return true;
				default:
					return false;
			}
		}

		bool EncodeHandshakeRequestPayload(const HandshakeRequest& request, std::vector<uint8_t>& outPayload) {
			NetWriter writer;
			if (!writer.WriteU32(request.Magic) || !writer.WriteU16(request.ProtocolVersion) || !writer.WriteString(request.GameVersion, c_MaxGameVersionBytes) || !writer.WriteString(request.ActivityName, c_MaxActivityNameBytes) || !writer.WriteString(request.ScenarioName, c_MaxScenarioNameBytes) || !writer.WriteString(request.PlayerName, c_MaxPlayerNameBytes) || !writer.WriteDigest(request.ModManifestDigest) || !writer.WriteU64(request.ClientNonce)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeRequestPayload(std::span<const uint8_t> payload, HandshakeRequest& outRequest) {
			NetReader reader(payload);
			HandshakeRequest parsed;
			if (!reader.ReadU32(parsed.Magic) || !reader.ReadU16(parsed.ProtocolVersion) || !reader.ReadString(parsed.GameVersion, c_MaxGameVersionBytes) || !reader.ReadString(parsed.ActivityName, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ScenarioName, c_MaxScenarioNameBytes) || !reader.ReadString(parsed.PlayerName, c_MaxPlayerNameBytes) || !reader.ReadDigest(parsed.ModManifestDigest) || !reader.ReadU64(parsed.ClientNonce) || !reader.ExpectEnd()) {
				return false;
			}
			outRequest = std::move(parsed);
			return true;
		}

		bool EncodeHandshakeResponsePayload(const HandshakeResponse& response, std::vector<uint8_t>& outPayload) {
			if (response.Magic != c_ProtocolMagic || response.ProtocolVersion != c_ProtocolVersion || response.AssignedSlot >= c_MaxPlayers || response.SessionToken == 0 || response.UdpPort == 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(response.Magic) || !writer.WriteU16(response.ProtocolVersion) || !writer.WriteU8(response.AssignedSlot) || !writer.WriteU8(response.Flags) || !writer.WriteU32(response.SessionToken) || !writer.WriteU16(response.UdpPort) || !writer.WriteU16(response.Reserved) || !writer.WriteU64(response.HostNonce)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeResponsePayload(std::span<const uint8_t> payload, HandshakeResponse& outResponse) {
			NetReader reader(payload);
			HandshakeResponse parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU8(parsed.AssignedSlot) || parsed.AssignedSlot >= c_MaxPlayers) {
				return false;
			}
			if (!reader.ReadU8(parsed.Flags)) {
				return false;
			}
			if (!reader.ReadU32(parsed.SessionToken) || parsed.SessionToken == 0) {
				return false;
			}
			if (!reader.ReadU16(parsed.UdpPort) || parsed.UdpPort == 0) {
				return false;
			}
			if (!reader.ReadU16(parsed.Reserved) || !reader.ReadU64(parsed.HostNonce) || !reader.ExpectEnd()) {
				return false;
			}
			outResponse = parsed;
			return true;
		}

		bool EncodeHandshakeRejectPayload(const HandshakeReject& reject, std::vector<uint8_t>& outPayload) {
			const uint8_t reasonValue = static_cast<uint8_t>(reject.Reason);
			if (reasonValue >= static_cast<uint8_t>(HandshakeRejectReason::Count)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(reject.Magic) || !writer.WriteU16(reject.ProtocolVersion) || !writer.WriteU8(reasonValue) || !writer.WriteString(reject.Detail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeRejectPayload(std::span<const uint8_t> payload, HandshakeReject& outReject) {
			NetReader reader(payload);
			HandshakeReject parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion)) {
				return false;
			}
			uint8_t reasonValue = 0;
			if (!reader.ReadU8(reasonValue)) {
				return false;
			}
			if (reasonValue >= static_cast<uint8_t>(HandshakeRejectReason::Count)) {
				return false;
			}
			parsed.Reason = static_cast<HandshakeRejectReason>(reasonValue);
			if (!reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outReject = std::move(parsed);
			return true;
		}

		bool EncodePingPayload(const PingMessage& ping, std::vector<uint8_t>& outPayload) {
			NetWriter writer;
			if (!writer.WriteU32(ping.Sequence) || !writer.WriteU64(ping.SentTimestampUs)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodePingPayload(std::span<const uint8_t> payload, PingMessage& outPing) {
			NetReader reader(payload);
			PingMessage parsed;
			if (!reader.ReadU32(parsed.Sequence) || !reader.ReadU64(parsed.SentTimestampUs) || !reader.ExpectEnd()) {
				return false;
			}
			outPing = parsed;
			return true;
		}

		bool EncodePongPayload(const PongMessage& pong, std::vector<uint8_t>& outPayload) {
			NetWriter writer;
			if (!writer.WriteU32(pong.Sequence) || !writer.WriteU64(pong.EchoedTimestampUs)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodePongPayload(std::span<const uint8_t> payload, PongMessage& outPong) {
			NetReader reader(payload);
			PongMessage parsed;
			if (!reader.ReadU32(parsed.Sequence) || !reader.ReadU64(parsed.EchoedTimestampUs) || !reader.ExpectEnd()) {
				return false;
			}
			outPong = parsed;
			return true;
		}

		bool EncodeDisconnectPayload(const DisconnectMessage& disconnect, std::vector<uint8_t>& outPayload) {
			NetWriter writer;
			if (!writer.WriteU8(disconnect.Reason) || !writer.WriteString(disconnect.Detail, c_MaxDisconnectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeDisconnectPayload(std::span<const uint8_t> payload, DisconnectMessage& outDisconnect) {
			NetReader reader(payload);
			DisconnectMessage parsed;
			if (!reader.ReadU8(parsed.Reason) || !reader.ReadString(parsed.Detail, c_MaxDisconnectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outDisconnect = std::move(parsed);
			return true;
		}

		bool ValidateHandshakeRequest(const HandshakeRequest& request, const AdmissionPolicy& policy, HandshakeRejectReason& outReason) {
			if (policy.ForcedReject.has_value()) {
				outReason = *policy.ForcedReject;
				return false;
			}
			if (request.Magic != c_ProtocolMagic || request.ProtocolVersion != policy.ProtocolVersion) {
				outReason = HandshakeRejectReason::VersionMismatch;
				return false;
			}
			if (request.GameVersion != policy.GameVersion) {
				outReason = HandshakeRejectReason::GameVersionMismatch;
				return false;
			}
			if (request.ActivityName != policy.ActivityName) {
				outReason = HandshakeRejectReason::ActivityMismatch;
				return false;
			}
			if (request.ScenarioName != policy.ScenarioName) {
				outReason = HandshakeRejectReason::ScenarioMismatch;
				return false;
			}
			if (request.ModManifestDigest != policy.ModManifestDigest) {
				outReason = HandshakeRejectReason::ModMismatch;
				return false;
			}
			if (policy.CurrentPlayerCount >= policy.MaxPlayers) {
				outReason = HandshakeRejectReason::Full;
				return false;
			}
			if (policy.PasswordRequired) {
				outReason = HandshakeRejectReason::PasswordRequired;
				return false;
			}
			return true;
		}

		bool EncodeUdpPacket(uint16_t type, uint32_t sessionToken, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outPacket) {
			if (payloadSize > c_MaxUdpPayloadBytes || (payloadSize > 0 && payload == nullptr)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(c_ProtocolMagic) || !writer.WriteU16(c_ProtocolVersion) || !writer.WriteU16(type) || !writer.WriteU32(sessionToken) || !writer.WriteBytes(payload, payloadSize)) {
				return false;
			}
			outPacket = writer.TakeData();
			return true;
		}

		bool DecodeUdpPacket(std::span<const uint8_t> packet, UdpHeader& outHeader, const uint8_t*& outPayload, size_t& outPayloadSize) {
			outPayload = nullptr;
			outPayloadSize = 0;
			if (packet.size() < c_UdpHeaderBytes || packet.size() > c_MaxUdpPacketBytes) {
				return false;
			}
			NetReader reader(packet);
			UdpHeader parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU16(parsed.Type) || !reader.ReadU32(parsed.SessionToken)) {
				return false;
			}
			outHeader = parsed;
			outPayload = packet.data() + c_UdpHeaderBytes;
			outPayloadSize = packet.size() - c_UdpHeaderBytes;
			return true;
		}

		bool IsKnownUdpMessageType(uint16_t type) {
			return type == static_cast<uint16_t>(UdpMessageType::InputPacket);
		}

	} // namespace NetProtocol

} // namespace RTE
