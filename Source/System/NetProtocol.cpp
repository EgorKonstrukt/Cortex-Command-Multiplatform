#include "NetProtocol.h"
#include "ModSync.h"
#include "PlayerColorTable.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <set>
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
			if (!NormalizeUtf8Text(input, c_MaxPlayerNameBytes, outValue)) {
				return false;
			}
			// Reject names that are empty or contain only ASCII whitespace (control characters were already stripped).
			bool hasVisibleCharacter = false;
			for (char character: outValue) {
				if (character != ' ') {
					hasVisibleCharacter = true;
					break;
				}
			}
			if (!hasVisibleCharacter) {
				outValue.clear();
				return false;
			}
			return true;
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
				case HandshakeRejectReason::EncryptionRequired:
					return "EncryptionRequired";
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
			if (IsMatchControlMessageType(type) || IsLobbyControlMessageType(type) || IsModSyncControlMessageType(type)) {
				return true;
			}
			switch (type) {
				case static_cast<uint16_t>(MessageType::EncryptedFrame):
				case static_cast<uint16_t>(MessageType::HandshakeRequest):
				case static_cast<uint16_t>(MessageType::HandshakeResponse):
				case static_cast<uint16_t>(MessageType::HandshakeReject):
				case static_cast<uint16_t>(MessageType::HandshakeCapabilities):
				case static_cast<uint16_t>(MessageType::HandshakeSecurityOffer):
				case static_cast<uint16_t>(MessageType::HandshakeAuth):
				case static_cast<uint16_t>(MessageType::HandshakeKeyConfirm):
				case static_cast<uint16_t>(MessageType::HandshakeSecurityAccept):
				case static_cast<uint16_t>(MessageType::Ping):
				case static_cast<uint16_t>(MessageType::Pong):
				case static_cast<uint16_t>(MessageType::Disconnect):
					return true;
				default:
					return false;
			}
		}

		bool IsHandshakeSecurityMessageType(uint16_t type) {
			switch (static_cast<MessageType>(type)) {
				case MessageType::HandshakeCapabilities:
				case MessageType::HandshakeSecurityOffer:
				case MessageType::HandshakeAuth:
				case MessageType::HandshakeKeyConfirm:
				case MessageType::HandshakeSecurityAccept:
					return true;
				default:
					return false;
			}
		}

		bool IsMatchControlMessageType(uint16_t type) {
			switch (static_cast<MessageType>(type)) {
				case MessageType::StartConfig:
				case MessageType::StartReady:
				case MessageType::StartAck:
				case MessageType::ChecksumReport:
				case MessageType::DesyncReport:
				case MessageType::DesyncPause:
				case MessageType::TickWait:
				case MessageType::BundleNack:
				case MessageType::SlotControlOrder:
				case MessageType::MatchControlOrder:
				case MessageType::MatchControlRequest:
				case MessageType::OrderAck:
					return true;
				default:
					return false;
			}
		}

		bool IsLobbyControlMessageType(uint16_t type) {
			switch (static_cast<MessageType>(type)) {
				case MessageType::LobbyRoster:
				case MessageType::LobbyClientUpdate:
				case MessageType::LobbyError:
				case MessageType::ChatSend:
				case MessageType::ChatMessage:
					return true;
				default:
					return false;
			}
		}

		bool IsModSyncControlMessageType(uint16_t type) {
			switch (static_cast<MessageType>(type)) {
				case MessageType::ModManifestRequest:
				case MessageType::ModManifestResponse:
				case MessageType::ModSyncOffer:
				case MessageType::ModSyncModuleFiles:
				case MessageType::ModSyncAccept:
				case MessageType::ModSyncDecline:
				case MessageType::ModSyncChunkRequest:
				case MessageType::ModSyncChunk:
				case MessageType::ModSyncFileComplete:
				case MessageType::ModSyncComplete:
				case MessageType::ModSyncError:
				case MessageType::ModSyncOverwriteConsent:
				case MessageType::ModSyncResult:
				case MessageType::ModSyncProgress:
					return true;
				default:
					return false;
			}
		}

		bool IsDiscoveryUdpMessageType(uint16_t type) {
			return type == static_cast<uint16_t>(UdpMessageType::DiscoveryQuery) || type == static_cast<uint16_t>(UdpMessageType::DiscoveryResponse);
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

		bool EncodeHandshakeCapabilitiesPayload(const HandshakeCapabilities& capabilities, std::vector<uint8_t>& outPayload) {
			if (capabilities.Magic != c_ProtocolMagic || capabilities.ProtocolVersion != c_ProtocolVersion || (capabilities.Flags & static_cast<uint16_t>(~c_SecuritySupportedCapabilities)) != 0 || capabilities.CryptoSuite != c_SupportedCryptoSuite || capabilities.Reserved != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(capabilities.Magic) || !writer.WriteU16(capabilities.ProtocolVersion) || !writer.WriteU16(capabilities.Flags) || !writer.WriteU16(capabilities.CryptoSuite) || !writer.WriteU16(capabilities.Reserved)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeCapabilitiesPayload(std::span<const uint8_t> payload, HandshakeCapabilities& outCapabilities) {
			NetReader reader(payload);
			HandshakeCapabilities parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU16(parsed.Flags) || (parsed.Flags & static_cast<uint16_t>(~c_SecuritySupportedCapabilities)) != 0 || !reader.ReadU16(parsed.CryptoSuite) || parsed.CryptoSuite != c_SupportedCryptoSuite || !reader.ReadU16(parsed.Reserved) || parsed.Reserved != 0 || !reader.ExpectEnd()) {
				return false;
			}
			outCapabilities = parsed;
			return true;
		}

		bool EncodeHandshakeSecurityOfferPayload(const HandshakeSecurityOffer& offer, std::vector<uint8_t>& outPayload) {
			if (offer.Magic != c_ProtocolMagic || offer.ProtocolVersion != c_ProtocolVersion || (offer.Flags & static_cast<uint16_t>(~(c_SecurityOfferFlagEncryptionRequired | c_SecurityOfferFlagPasswordRequired))) != 0 || offer.CryptoSuite != c_SupportedCryptoSuite || offer.Reserved != 0 || offer.AssignedSlot >= c_MaxPlayers || offer.Reserved2 != 0 || offer.SessionToken == 0 || offer.UdpPort == 0 || offer.Reserved3 != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(offer.Magic) || !writer.WriteU16(offer.ProtocolVersion) || !writer.WriteU16(offer.Flags) || !writer.WriteU16(offer.CryptoSuite) || !writer.WriteU16(offer.Reserved) || !writer.WriteU8(offer.AssignedSlot) || !writer.WriteU8(offer.Reserved2) || !writer.WriteU32(offer.SessionToken) || !writer.WriteU16(offer.UdpPort) || !writer.WriteU16(offer.Reserved3) || !writer.WriteU64(offer.HostNonce) || !writer.WriteBytes(offer.Challenge.data(), offer.Challenge.size()) || !writer.WriteBytes(offer.HostEphemeralPublicKey.data(), offer.HostEphemeralPublicKey.size())) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeSecurityOfferPayload(std::span<const uint8_t> payload, HandshakeSecurityOffer& outOffer) {
			NetReader reader(payload);
			HandshakeSecurityOffer parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU16(parsed.Flags) || (parsed.Flags & static_cast<uint16_t>(~(c_SecurityOfferFlagEncryptionRequired | c_SecurityOfferFlagPasswordRequired))) != 0 || !reader.ReadU16(parsed.CryptoSuite) || parsed.CryptoSuite != c_SupportedCryptoSuite || !reader.ReadU16(parsed.Reserved) || parsed.Reserved != 0 || !reader.ReadU8(parsed.AssignedSlot) || parsed.AssignedSlot >= c_MaxPlayers || !reader.ReadU8(parsed.Reserved2) || parsed.Reserved2 != 0 || !reader.ReadU32(parsed.SessionToken) || parsed.SessionToken == 0 || !reader.ReadU16(parsed.UdpPort) || parsed.UdpPort == 0 || !reader.ReadU16(parsed.Reserved3) || parsed.Reserved3 != 0 || !reader.ReadU64(parsed.HostNonce) || !reader.ReadBytes(parsed.Challenge.data(), parsed.Challenge.size()) || !reader.ReadBytes(parsed.HostEphemeralPublicKey.data(), parsed.HostEphemeralPublicKey.size()) || !reader.ExpectEnd()) {
				return false;
			}
			outOffer = parsed;
			return true;
		}

		bool EncodeHandshakeAuthPayload(const HandshakeAuth& auth, std::vector<uint8_t>& outPayload) {
			if (auth.Magic != c_ProtocolMagic || auth.ProtocolVersion != c_ProtocolVersion || (auth.Flags & static_cast<uint16_t>(~(c_SecurityAuthFlagPasswordProvided | c_SecurityAuthFlagKeyExchange))) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(auth.Magic) || !writer.WriteU16(auth.ProtocolVersion) || !writer.WriteU16(auth.Flags) || !writer.WriteU64(auth.ClientNonce) || !writer.WriteBytes(auth.ClientEphemeralPublicKey.data(), auth.ClientEphemeralPublicKey.size()) || !writer.WriteBytes(auth.AuthProof.data(), auth.AuthProof.size())) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeAuthPayload(std::span<const uint8_t> payload, HandshakeAuth& outAuth) {
			NetReader reader(payload);
			HandshakeAuth parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU16(parsed.Flags) || (parsed.Flags & static_cast<uint16_t>(~(c_SecurityAuthFlagPasswordProvided | c_SecurityAuthFlagKeyExchange))) != 0 || !reader.ReadU64(parsed.ClientNonce) || !reader.ReadBytes(parsed.ClientEphemeralPublicKey.data(), parsed.ClientEphemeralPublicKey.size()) || !reader.ReadBytes(parsed.AuthProof.data(), parsed.AuthProof.size()) || !reader.ExpectEnd()) {
				return false;
			}
			outAuth = parsed;
			return true;
		}

		bool EncodeHandshakeKeyConfirmPayload(const HandshakeKeyConfirm& confirm, std::vector<uint8_t>& outPayload) {
			if (confirm.Magic != c_ProtocolMagic || confirm.ProtocolVersion != c_ProtocolVersion || confirm.Reserved != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(confirm.Magic) || !writer.WriteU16(confirm.ProtocolVersion) || !writer.WriteBytes(confirm.ClientConfirm.data(), confirm.ClientConfirm.size()) || !writer.WriteU32(confirm.Reserved)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeKeyConfirmPayload(std::span<const uint8_t> payload, HandshakeKeyConfirm& outConfirm) {
			NetReader reader(payload);
			HandshakeKeyConfirm parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadBytes(parsed.ClientConfirm.data(), parsed.ClientConfirm.size()) || !reader.ReadU32(parsed.Reserved) || parsed.Reserved != 0 || !reader.ExpectEnd()) {
				return false;
			}
			outConfirm = parsed;
			return true;
		}

		bool EncodeHandshakeSecurityAcceptPayload(const HandshakeSecurityAccept& accept, std::vector<uint8_t>& outPayload) {
			if (accept.Magic != c_ProtocolMagic || accept.ProtocolVersion != c_ProtocolVersion || accept.CryptoSuite != c_SupportedCryptoSuite) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(accept.Magic) || !writer.WriteU16(accept.ProtocolVersion) || !writer.WriteU16(accept.CryptoSuite) || !writer.WriteBytes(accept.HostConfirm.data(), accept.HostConfirm.size())) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeHandshakeSecurityAcceptPayload(std::span<const uint8_t> payload, HandshakeSecurityAccept& outAccept) {
			NetReader reader(payload);
			HandshakeSecurityAccept parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU16(parsed.CryptoSuite) || parsed.CryptoSuite != c_SupportedCryptoSuite || !reader.ReadBytes(parsed.HostConfirm.data(), parsed.HostConfirm.size()) || !reader.ExpectEnd()) {
				return false;
			}
			outAccept = parsed;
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
			if (!policy.DeferActivitySelection && request.ActivityName != policy.ActivityName) {
				outReason = HandshakeRejectReason::ActivityMismatch;
				return false;
			}
			if (!policy.DeferActivitySelection && request.ScenarioName != policy.ScenarioName) {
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
			// Phase 9: a password-protected host answers HandshakeRequest with the challenge-response offer
			// when it has a password verifier source. A misconfigured policy with no password fails closed.
			if (policy.PasswordRequired && policy.Password.empty()) {
				outReason = HandshakeRejectReason::PasswordRequired;
				return false;
			}
			return true;
		}

		PendingHandshakeQuota EvaluatePendingHandshakeQuota(std::span<const PendingHandshakePeer> peers, uint32_t candidateAddressNetworkOrder, size_t perIpQuota, size_t globalPendingQuota) {
			PendingHandshakeQuota result;
			for (const PendingHandshakePeer& peer: peers) {
				if (peer.Established) {
					continue;
				}
				++result.PendingTotal;
				if (peer.AddressNetworkOrder == candidateAddressNetworkOrder) {
					++result.PendingFromAddress;
				}
			}
			const bool perIpOk = perIpQuota == 0 || result.PendingFromAddress < perIpQuota;
			const bool globalOk = globalPendingQuota == 0 || result.PendingTotal < globalPendingQuota;
			result.Allowed = perIpOk && globalOk;
			return result;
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
			return type == static_cast<uint16_t>(UdpMessageType::InputPacket) || type == static_cast<uint16_t>(UdpMessageType::InputPacketSecure) || IsDiscoveryUdpMessageType(type);
		}

		uint8_t GetInputBundleFrameCount(const InputBundle& bundle) {
			uint8_t count = 0;
			for (uint8_t bit = 0; bit < c_MaxPlayers; ++bit) {
				if ((bundle.SlotMask & static_cast<uint16_t>(1U << bit)) != 0) {
					++count;
				}
			}
			return count;
		}

		bool EncodeInputBundlePayload(const InputBundle& bundle, std::vector<uint8_t>& outPayload) {
			if ((bundle.SlotMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0 || bundle.SlotMask == 0) {
				return false;
			}
			const uint8_t frameCount = GetInputBundleFrameCount(bundle);
			if (frameCount == 0 || frameCount > c_MaxInputBundleFrames) {
				return false;
			}
			const size_t payloadSize = c_InputBundleHeaderBytes + static_cast<size_t>(frameCount) * PlayerInputFrame::c_SerializedSize;
			if (payloadSize > c_MaxUdpPayloadBytes || payloadSize > c_MaxInputBundleBytes) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(bundle.Tick) || !writer.WriteU16(bundle.SlotMask) || !writer.WriteU8(frameCount) || !writer.WriteU8(0)) {
				return false;
			}
			for (uint8_t slot = 0; slot < c_MaxPlayers; ++slot) {
				if ((bundle.SlotMask & static_cast<uint16_t>(1U << slot)) == 0) {
					continue;
				}
				const std::vector<uint8_t> frameBytes = bundle.Frames[slot].Serialize();
				if (frameBytes.size() != PlayerInputFrame::c_SerializedSize || !writer.WriteBytes(frameBytes.data(), frameBytes.size())) {
					return false;
				}
			}
			if (writer.GetSize() != payloadSize) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeInputBundlePayload(std::span<const uint8_t> payload, InputBundle& outBundle) {
			if (payload.size() < c_InputBundleHeaderBytes || payload.size() > c_MaxUdpPayloadBytes || payload.size() > c_MaxInputBundleBytes) {
				return false;
			}
			NetReader reader(payload);
			InputBundle parsed;
			uint8_t frameCount = 0;
			uint8_t reserved = 0;
			if (!reader.ReadU32(parsed.Tick) || !reader.ReadU16(parsed.SlotMask) || !reader.ReadU8(frameCount) || !reader.ReadU8(reserved)) {
				return false;
			}
			if (reserved != 0 || parsed.SlotMask == 0 || (parsed.SlotMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				return false;
			}
			if (frameCount == 0 || frameCount > c_MaxInputBundleFrames || frameCount != GetInputBundleFrameCount(parsed)) {
				return false;
			}
			const size_t expectedSize = c_InputBundleHeaderBytes + static_cast<size_t>(frameCount) * PlayerInputFrame::c_SerializedSize;
			if (payload.size() != expectedSize || reader.Remaining() != static_cast<size_t>(frameCount) * PlayerInputFrame::c_SerializedSize) {
				return false;
			}
			for (uint8_t slot = 0; slot < c_MaxPlayers; ++slot) {
				if ((parsed.SlotMask & static_cast<uint16_t>(1U << slot)) == 0) {
					continue;
				}
				uint8_t frameBytes[PlayerInputFrame::c_SerializedSize] = {};
				if (!reader.ReadBytes(frameBytes, sizeof(frameBytes)) || !parsed.Frames[slot].Deserialize(frameBytes, sizeof(frameBytes))) {
					return false;
				}
			}
			if (!reader.ExpectEnd()) {
				return false;
			}
			outBundle = parsed;
			return true;
		}

		bool EncodeSecureInputPayload(uint8_t direction, uint8_t slot, uint32_t tick, const uint8_t mac[c_SecureUdpMacBytes], const uint8_t* innerPayload, size_t innerSize, std::vector<uint8_t>& outPayload) {
			if (direction > c_UdpDirectionHostToClient || slot >= c_MaxPlayers || mac == nullptr || (innerSize > 0 && innerPayload == nullptr)) {
				return false;
			}
			if (innerSize > c_MaxUdpPayloadBytes - c_SecureUdpOverheadBytes) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU8(direction) || !writer.WriteU8(slot) || !writer.WriteU32(tick) || !writer.WriteBytes(mac, c_SecureUdpMacBytes) || !writer.WriteBytes(innerPayload, innerSize)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeSecureInputPayload(std::span<const uint8_t> payload, uint8_t& outDirection, uint8_t& outSlot, uint32_t& outTick, const uint8_t*& outMac, const uint8_t*& outInnerPayload, size_t& outInnerSize) {
			outDirection = 0;
			outSlot = 0;
			outTick = 0;
			outMac = nullptr;
			outInnerPayload = nullptr;
			outInnerSize = 0;
			if (payload.size() < c_SecureUdpOverheadBytes || payload.size() > c_MaxUdpPayloadBytes) {
				return false;
			}
			NetReader reader(payload);
			uint8_t direction = 0;
			uint8_t slot = 0;
			uint32_t tick = 0;
			if (!reader.ReadU8(direction) || direction > c_UdpDirectionHostToClient || !reader.ReadU8(slot) || slot >= c_MaxPlayers || !reader.ReadU32(tick)) {
				return false;
			}
			uint8_t macCopy[c_SecureUdpMacBytes] = {};
			if (!reader.ReadBytes(macCopy, sizeof(macCopy))) {
				return false;
			}
			const size_t remaining = reader.Remaining();
			if (remaining == 0 || remaining > c_MaxUdpPayloadBytes - c_SecureUdpOverheadBytes) {
				return false;
			}
			// Store the MAC in a stable location owned by the caller-provided span (payload pointer offset).
			outDirection = direction;
			outSlot = slot;
			outTick = tick;
			outMac = payload.data() + c_SecureUdpMacOffset;
			outInnerPayload = payload.data() + c_SecureUdpOverheadBytes;
			outInnerSize = remaining;
			return true;
		}

		bool ValidateInputBundleStructure(const InputBundle& bundle, InputBundleRejectReason& outReason) {
			if (bundle.SlotMask == 0 || (bundle.SlotMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				outReason = InputBundleRejectReason::SlotMaskInvalid;
				return false;
			}
			const uint8_t frameCount = GetInputBundleFrameCount(bundle);
			if (frameCount == 0 || frameCount > c_MaxInputBundleFrames) {
				outReason = InputBundleRejectReason::FrameCountMismatch;
				return false;
			}
			outReason = InputBundleRejectReason::None;
			return true;
		}

		bool IsTickInWindow(uint32_t tick, uint32_t minTickInclusive, uint32_t maxTickInclusive) {
			return minTickInclusive <= maxTickInclusive && tick >= minTickInclusive && tick <= maxTickInclusive;
		}

		bool ValidateInputBundleFromPeer(const InputBundle& bundle, uint8_t peerAssignedSlot, uint16_t rosterHumanMask, uint32_t minTickInclusive, uint32_t maxTickInclusive, InputBundleRejectReason& outReason) {
			if (peerAssignedSlot >= c_MaxPlayers) {
				outReason = InputBundleRejectReason::SlotNotOwned;
				return false;
			}
			if (!ValidateInputBundleStructure(bundle, outReason)) {
				return false;
			}
			const uint16_t ownedMask = static_cast<uint16_t>(1U << peerAssignedSlot);
			if (bundle.SlotMask != ownedMask) {
				outReason = InputBundleRejectReason::SlotNotOwned;
				return false;
			}
			if ((rosterHumanMask & ownedMask) == 0) {
				outReason = InputBundleRejectReason::SlotNotOwned;
				return false;
			}
			if (!IsTickInWindow(bundle.Tick, minTickInclusive, maxTickInclusive)) {
				outReason = InputBundleRejectReason::TickOutOfWindow;
				return false;
			}
			outReason = InputBundleRejectReason::None;
			return true;
		}

		bool ValidateOrderedBundleFromHost(const InputBundle& bundle, uint16_t expectedHumanMask, uint32_t expectedTick, InputBundleRejectReason& outReason) {
			if (expectedHumanMask == 0 || (expectedHumanMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				outReason = InputBundleRejectReason::SlotMaskInvalid;
				return false;
			}
			if (!ValidateInputBundleStructure(bundle, outReason)) {
				return false;
			}
			if (bundle.SlotMask != expectedHumanMask) {
				outReason = (bundle.SlotMask & static_cast<uint16_t>(~expectedHumanMask)) != 0 ? InputBundleRejectReason::SlotNotOwned : InputBundleRejectReason::MissingHumanSlot;
				return false;
			}
			if (bundle.Tick != expectedTick) {
				outReason = InputBundleRejectReason::TickOutOfWindow;
				return false;
			}
			outReason = InputBundleRejectReason::None;
			return true;
		}

		const char* InputBundleRejectReasonName(InputBundleRejectReason reason) {
			switch (reason) {
				case InputBundleRejectReason::None:
					return "None";
				case InputBundleRejectReason::Malformed:
					return "Malformed";
				case InputBundleRejectReason::Oversize:
					return "Oversize";
				case InputBundleRejectReason::FrameCountMismatch:
					return "FrameCountMismatch";
				case InputBundleRejectReason::SlotMaskInvalid:
					return "SlotMaskInvalid";
				case InputBundleRejectReason::SlotNotOwned:
					return "SlotNotOwned";
				case InputBundleRejectReason::TickOutOfWindow:
					return "TickOutOfWindow";
				case InputBundleRejectReason::DuplicateSlot:
					return "DuplicateSlot";
				case InputBundleRejectReason::MissingHumanSlot:
					return "MissingHumanSlot";
				default:
					return "Unknown";
			}
		}

		uint16_t GetHumanSlotMask(const std::vector<RosterEntry>& roster) {
			uint16_t mask = 0;
			for (const RosterEntry& entry: roster) {
				if (entry.Slot < c_MaxPlayers && entry.Active && entry.Human) {
					mask |= static_cast<uint16_t>(1U << entry.Slot);
				}
			}
			return mask;
		}

		DelayDecision EvaluateInputDelay(uint32_t rttMicroseconds, uint32_t jitterMicroseconds, bool hasRttSample) {
			DelayDecision decision;
			if (!hasRttSample) {
				decision.DelayTicks = c_LanInputDelayTicks;
				decision.Status = DelayPolicyStatus::Ok;
				return decision;
			}
			if (rttMicroseconds <= c_LanMaxRttMicroseconds && jitterMicroseconds <= c_LanMaxJitterMicroseconds) {
				decision.DelayTicks = c_LanInputDelayTicks;
				decision.Status = DelayPolicyStatus::Ok;
				return decision;
			}
			const uint64_t sum = static_cast<uint64_t>(rttMicroseconds) + static_cast<uint64_t>(jitterMicroseconds);
			const uint64_t extra = sum / static_cast<uint64_t>(c_DelayRttJitterQuantumMicroseconds);
			const uint64_t ticks = static_cast<uint64_t>(c_InternetMinInputDelayTicks) + extra;
			if (ticks > static_cast<uint64_t>(c_InternetMaxInputDelayTicks)) {
				decision.DelayTicks = 0;
				decision.Status = DelayPolicyStatus::AboveCap;
				return decision;
			}
			decision.DelayTicks = static_cast<uint8_t>(ticks < c_InternetMinInputDelayTicks ? c_InternetMinInputDelayTicks : ticks);
			decision.Status = DelayPolicyStatus::Ok;
			return decision;
		}

		const char* DelayPolicyStatusName(DelayPolicyStatus status) {
			switch (status) {
				case DelayPolicyStatus::Ok:
					return "Ok";
				case DelayPolicyStatus::AboveCap:
					return "AboveCap";
				default:
					return "Unknown";
			}
		}

		namespace {
			bool ValidateRoster(const std::vector<RosterEntry>& roster, uint8_t totalSlots) {
				if (totalSlots < 2 || totalSlots > c_MaxPlayers || roster.size() != totalSlots) {
					return false;
				}
				uint16_t seen = 0;
				for (const RosterEntry& entry: roster) {
					if (entry.Slot >= totalSlots) {
						return false;
					}
					const uint16_t bit = static_cast<uint16_t>(1U << entry.Slot);
					if ((seen & bit) != 0) {
						return false;
					}
					seen |= bit;
					if (entry.Remote && !entry.Human) {
						return false;
					}
					if (entry.Human && !entry.Active) {
						return false;
					}
					if (entry.Team >= c_MaxPlayers || entry.ColorIndex >= c_MaxPlayers) {
						return false;
					}
					if (!entry.PlayerName.empty()) {
						std::string normalized;
						if (!NormalizePlayerName(entry.PlayerName, normalized) || normalized != entry.PlayerName) {
							return false;
						}
					}
				}
				if (GetHumanSlotMask(roster) == 0) {
					return false;
				}
				return seen == static_cast<uint16_t>((totalSlots == 16) ? 0xFFFFU : ((1U << totalSlots) - 1U));
			}
		} // namespace

		bool EncodeStartConfigPayload(const StartConfigMessage& config, std::vector<uint8_t>& outPayload) {
			if (config.Magic != c_ProtocolMagic || config.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (config.DelayTicks < c_LanInputDelayTicks || config.DelayTicks > c_MaxInputDelayTicks) {
				return false;
			}
			if (!ValidateRoster(config.Roster, config.TotalSlots)) {
				return false;
			}
			if (!config.MatchSimConfig.Validate()) {
				return false;
			}
			if (config.Seed != config.MatchSimConfig.SeedOffset || config.MatchStartTick != 0) {
				return false;
			}
			const std::vector<uint8_t> simConfigBytes = config.MatchSimConfig.Encode();
			if (simConfigBytes.size() != SimConfig::c_EncodedSize) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(config.Magic) || !writer.WriteU16(config.ProtocolVersion) || !writer.WriteU8(config.DelayTicks) || !writer.WriteU8(config.TotalSlots) || !writer.WriteU32(config.Seed) || !writer.WriteBytes(simConfigBytes.data(), simConfigBytes.size()) || !writer.WriteDigest(config.ModManifestDigest) || !writer.WriteU32(config.MatchStartTick) || !writer.WriteString(config.ActivityType, c_MaxActivityNameBytes) || !writer.WriteString(config.ActivityName, c_MaxActivityNameBytes) || !writer.WriteString(config.ScenarioName, c_MaxScenarioNameBytes) || !writer.WriteU8(static_cast<uint8_t>(config.Roster.size()))) {
				return false;
			}
			for (const RosterEntry& entry: config.Roster) {
				uint8_t flags = 0;
				if (entry.Active) {
					flags |= 0x01;
				}
				if (entry.Human) {
					flags |= 0x02;
				}
				if (entry.Remote) {
					flags |= 0x04;
				}
				if (!writer.WriteU8(entry.Slot) || !writer.WriteU8(flags) || !writer.WriteU8(entry.Team) || !writer.WriteU8(entry.ColorIndex) || !writer.WriteString(entry.PlayerName, c_MaxPlayerNameBytes)) {
					return false;
				}
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeStartConfigPayload(std::span<const uint8_t> payload, StartConfigMessage& outConfig) {
			NetReader reader(payload);
			StartConfigMessage parsed;
			uint8_t simConfigBytes[SimConfig::c_EncodedSize] = {};
			uint8_t rosterCount = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU8(parsed.DelayTicks) || parsed.DelayTicks < c_LanInputDelayTicks || parsed.DelayTicks > c_MaxInputDelayTicks) {
				return false;
			}
			if (!reader.ReadU8(parsed.TotalSlots) || parsed.TotalSlots < 2 || parsed.TotalSlots > c_MaxPlayers) {
				return false;
			}
			if (!reader.ReadU32(parsed.Seed) || !reader.ReadBytes(simConfigBytes, sizeof(simConfigBytes))) {
				return false;
			}
			if (!parsed.MatchSimConfig.Decode(simConfigBytes, sizeof(simConfigBytes)) || parsed.Seed != parsed.MatchSimConfig.SeedOffset) {
				return false;
			}
			if (!reader.ReadDigest(parsed.ModManifestDigest) || !reader.ReadU32(parsed.MatchStartTick) || !reader.ReadString(parsed.ActivityType, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ActivityName, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ScenarioName, c_MaxScenarioNameBytes) || !reader.ReadU8(rosterCount) || rosterCount != parsed.TotalSlots) {
				return false;
			}
			if (parsed.MatchStartTick != 0) {
				return false;
			}
			parsed.Roster.clear();
			parsed.Roster.reserve(rosterCount);
			for (uint8_t index = 0; index < rosterCount; ++index) {
				RosterEntry entry;
				uint8_t flags = 0;
				if (!reader.ReadU8(entry.Slot) || !reader.ReadU8(flags) || !reader.ReadU8(entry.Team) || !reader.ReadU8(entry.ColorIndex) || !reader.ReadString(entry.PlayerName, c_MaxPlayerNameBytes)) {
					return false;
				}
				if (flags > 0x07) {
					return false;
				}
				entry.Active = (flags & 0x01) != 0;
				entry.Human = (flags & 0x02) != 0;
				entry.Remote = (flags & 0x04) != 0;
				parsed.Roster.push_back(std::move(entry));
			}
			if (!reader.ExpectEnd() || !ValidateRoster(parsed.Roster, parsed.TotalSlots)) {
				return false;
			}
			outConfig = std::move(parsed);
			return true;
		}

		bool EncodeStartReadyPayload(const StartReadyMessage& ready, std::vector<uint8_t>& outPayload) {
			if (ready.Slot >= c_MaxPlayers || ready.UdpPort == 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU8(ready.Slot) || !writer.WriteU16(ready.UdpPort)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeStartReadyPayload(std::span<const uint8_t> payload, StartReadyMessage& outReady) {
			NetReader reader(payload);
			StartReadyMessage parsed;
			if (!reader.ReadU8(parsed.Slot) || !reader.ReadU16(parsed.UdpPort) || parsed.Slot >= c_MaxPlayers || parsed.UdpPort == 0 || !reader.ExpectEnd()) {
				return false;
			}
			outReady = parsed;
			return true;
		}

		bool EncodeStartAckPayload(const StartAckMessage& ack, std::vector<uint8_t>& outPayload) {
			if (ack.DelayTicks < c_LanInputDelayTicks || ack.DelayTicks > c_MaxInputDelayTicks || ack.ActiveHumanMask == 0 || (ack.ActiveHumanMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(ack.StartTick) || !writer.WriteU8(ack.DelayTicks) || !writer.WriteU16(ack.ActiveHumanMask)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeStartAckPayload(std::span<const uint8_t> payload, StartAckMessage& outAck) {
			NetReader reader(payload);
			StartAckMessage parsed;
			if (!reader.ReadU32(parsed.StartTick) || !reader.ReadU8(parsed.DelayTicks) || !reader.ReadU16(parsed.ActiveHumanMask) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.DelayTicks < c_LanInputDelayTicks || parsed.DelayTicks > c_MaxInputDelayTicks || parsed.ActiveHumanMask == 0 || (parsed.ActiveHumanMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				return false;
			}
			outAck = parsed;
			return true;
		}

		bool EncodeChecksumReportPayload(const ChecksumReportMessage& report, std::vector<uint8_t>& outPayload) {
			if (report.Slot >= c_MaxPlayers || report.Reserved != 0 || report.Tick == 0 || (report.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(report.Tick) || !writer.WriteU8(report.Slot) || !writer.WriteU8(report.Reserved) || !writer.WriteU64(report.Hash)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeChecksumReportPayload(std::span<const uint8_t> payload, ChecksumReportMessage& outReport) {
			NetReader reader(payload);
			ChecksumReportMessage parsed;
			if (!reader.ReadU32(parsed.Tick) || !reader.ReadU8(parsed.Slot) || !reader.ReadU8(parsed.Reserved) || !reader.ReadU64(parsed.Hash) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Slot >= c_MaxPlayers || parsed.Reserved != 0 || parsed.Tick == 0 || (parsed.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			outReport = parsed;
			return true;
		}

		bool EncodeDesyncNoticePayload(const DesyncNotice& notice, std::vector<uint8_t>& outPayload) {
			if (notice.ReporterSlot >= c_MaxPlayers || notice.OffendingSlot >= c_MaxPlayers || notice.Tick == 0 || (notice.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(notice.Tick) || !writer.WriteU8(notice.ReporterSlot) || !writer.WriteU8(notice.OffendingSlot) || !writer.WriteU64(notice.HostHash) || !writer.WriteU64(notice.PeerHash) || !writer.WriteString(notice.Detail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeDesyncNoticePayload(std::span<const uint8_t> payload, DesyncNotice& outNotice) {
			NetReader reader(payload);
			DesyncNotice parsed;
			if (!reader.ReadU32(parsed.Tick) || !reader.ReadU8(parsed.ReporterSlot) || !reader.ReadU8(parsed.OffendingSlot) || !reader.ReadU64(parsed.HostHash) || !reader.ReadU64(parsed.PeerHash) || !reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.ReporterSlot >= c_MaxPlayers || parsed.OffendingSlot >= c_MaxPlayers || parsed.Tick == 0 || (parsed.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			outNotice = std::move(parsed);
			return true;
		}

		bool EncodeTickWaitPayload(const TickWaitMessage& wait, std::vector<uint8_t>& outPayload) {
			if ((wait.WaitingSlotMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(wait.Tick) || !writer.WriteU16(wait.WaitingSlotMask)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeTickWaitPayload(std::span<const uint8_t> payload, TickWaitMessage& outWait) {
			NetReader reader(payload);
			TickWaitMessage parsed;
			if (!reader.ReadU32(parsed.Tick) || !reader.ReadU16(parsed.WaitingSlotMask) || !reader.ExpectEnd()) {
				return false;
			}
			if ((parsed.WaitingSlotMask & static_cast<uint16_t>(~c_ValidSlotMask)) != 0) {
				return false;
			}
			outWait = parsed;
			return true;
		}

		// ---- Phase 7 hardening payloads, order helpers and input log helpers ----------------------------

		bool EncodeBundleNackPayload(const BundleNackMessage& nack, std::vector<uint8_t>& outPayload) {
			if (nack.Slot >= c_MaxPlayers || nack.Reserved != 0 || nack.FirstTick > nack.LastTick) {
				return false;
			}
			if (static_cast<uint64_t>(nack.LastTick) - static_cast<uint64_t>(nack.FirstTick) >= c_NackMaxRangeTicks) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(nack.FirstTick) || !writer.WriteU32(nack.LastTick) || !writer.WriteU16(nack.Slot) || !writer.WriteU16(nack.Reserved)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeBundleNackPayload(std::span<const uint8_t> payload, BundleNackMessage& outNack) {
			NetReader reader(payload);
			BundleNackMessage parsed;
			if (!reader.ReadU32(parsed.FirstTick) || !reader.ReadU32(parsed.LastTick) || !reader.ReadU16(parsed.Slot) || !reader.ReadU16(parsed.Reserved) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Slot >= c_MaxPlayers || parsed.Reserved != 0 || parsed.FirstTick > parsed.LastTick) {
				return false;
			}
			if (static_cast<uint64_t>(parsed.LastTick) - static_cast<uint64_t>(parsed.FirstTick) >= c_NackMaxRangeTicks) {
				return false;
			}
			outNack = parsed;
			return true;
		}

		bool EncodeSlotControlOrderPayload(const SlotControlOrderMessage& order, std::vector<uint8_t>& outPayload) {
			if (order.Slot == 0 || order.Slot >= c_MaxPlayers || order.Mode >= static_cast<uint8_t>(SlotControlMode::Count) || order.Reason >= static_cast<uint8_t>(SlotControlReason::Count) || order.Reserved != 0 || order.OrderSequence == 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(order.EffectiveTick) || !writer.WriteU8(order.Slot) || !writer.WriteU8(order.Mode) || !writer.WriteU8(order.Reason) || !writer.WriteU8(order.Reserved) || !writer.WriteU32(order.OrderSequence)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeSlotControlOrderPayload(std::span<const uint8_t> payload, SlotControlOrderMessage& outOrder) {
			NetReader reader(payload);
			SlotControlOrderMessage parsed;
			if (!reader.ReadU32(parsed.EffectiveTick) || !reader.ReadU8(parsed.Slot) || !reader.ReadU8(parsed.Mode) || !reader.ReadU8(parsed.Reason) || !reader.ReadU8(parsed.Reserved) || !reader.ReadU32(parsed.OrderSequence) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Slot == 0 || parsed.Slot >= c_MaxPlayers || parsed.Mode >= static_cast<uint8_t>(SlotControlMode::Count) || parsed.Reason >= static_cast<uint8_t>(SlotControlReason::Count) || parsed.Reserved != 0 || parsed.OrderSequence == 0) {
				return false;
			}
			outOrder = parsed;
			return true;
		}

		bool EncodeMatchControlOrderPayload(const MatchControlOrderMessage& order, std::vector<uint8_t>& outPayload) {
			if (order.Action >= static_cast<uint8_t>(MatchControlAction::Count) || order.SourceSlot >= c_MaxPlayers || order.Reserved != 0 || order.Reserved2 != 0 || order.OrderSequence == 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(order.EffectiveTick) || !writer.WriteU8(order.Action) || !writer.WriteU8(order.SourceSlot) || !writer.WriteU8(order.Reserved) || !writer.WriteU8(order.Reserved2) || !writer.WriteU32(order.OrderSequence)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeMatchControlOrderPayload(std::span<const uint8_t> payload, MatchControlOrderMessage& outOrder) {
			NetReader reader(payload);
			MatchControlOrderMessage parsed;
			if (!reader.ReadU32(parsed.EffectiveTick) || !reader.ReadU8(parsed.Action) || !reader.ReadU8(parsed.SourceSlot) || !reader.ReadU8(parsed.Reserved) || !reader.ReadU8(parsed.Reserved2) || !reader.ReadU32(parsed.OrderSequence) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Action >= static_cast<uint8_t>(MatchControlAction::Count) || parsed.SourceSlot >= c_MaxPlayers || parsed.Reserved != 0 || parsed.Reserved2 != 0 || parsed.OrderSequence == 0) {
				return false;
			}
			outOrder = parsed;
			return true;
		}

		bool EncodeMatchControlRequestPayload(const MatchControlRequestMessage& request, std::vector<uint8_t>& outPayload) {
			if (request.Action >= static_cast<uint8_t>(MatchControlAction::Count) || request.Slot >= c_MaxPlayers || request.Reserved != 0 || request.ClientSequence == 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU8(request.Action) || !writer.WriteU8(request.Slot) || !writer.WriteU16(request.Reserved) || !writer.WriteU32(request.ClientSequence)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeMatchControlRequestPayload(std::span<const uint8_t> payload, MatchControlRequestMessage& outRequest) {
			NetReader reader(payload);
			MatchControlRequestMessage parsed;
			if (!reader.ReadU8(parsed.Action) || !reader.ReadU8(parsed.Slot) || !reader.ReadU16(parsed.Reserved) || !reader.ReadU32(parsed.ClientSequence) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Action >= static_cast<uint8_t>(MatchControlAction::Count) || parsed.Slot >= c_MaxPlayers || parsed.Reserved != 0 || parsed.ClientSequence == 0) {
				return false;
			}
			outRequest = parsed;
			return true;
		}

		bool EncodeOrderAckPayload(const OrderAckMessage& ack, std::vector<uint8_t>& outPayload) {
			if (ack.OrderSequence == 0 || (ack.Kind != static_cast<uint8_t>(OrderKind::SlotControl) && ack.Kind != static_cast<uint8_t>(OrderKind::MatchControl)) || ack.Slot >= c_MaxPlayers || ack.Reserved != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(ack.OrderSequence) || !writer.WriteU8(ack.Kind) || !writer.WriteU8(ack.Slot) || !writer.WriteU16(ack.Reserved)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeOrderAckPayload(std::span<const uint8_t> payload, OrderAckMessage& outAck) {
			NetReader reader(payload);
			OrderAckMessage parsed;
			if (!reader.ReadU32(parsed.OrderSequence) || !reader.ReadU8(parsed.Kind) || !reader.ReadU8(parsed.Slot) || !reader.ReadU16(parsed.Reserved) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.OrderSequence == 0 || (parsed.Kind != static_cast<uint8_t>(OrderKind::SlotControl) && parsed.Kind != static_cast<uint8_t>(OrderKind::MatchControl)) || parsed.Slot >= c_MaxPlayers || parsed.Reserved != 0) {
				return false;
			}
			outAck = parsed;
			return true;
		}

		const char* SlotControlModeName(SlotControlMode mode) {
			switch (mode) {
				case SlotControlMode::Human:
					return "Human";
				case SlotControlMode::AI:
					return "AI";
				case SlotControlMode::NoInput:
					return "NoInput";
				default:
					return "Unknown";
			}
		}

		const char* MatchControlActionName(MatchControlAction action) {
			switch (action) {
				case MatchControlAction::Pause:
					return "Pause";
				case MatchControlAction::Resume:
					return "Resume";
				case MatchControlAction::Surrender:
					return "Surrender";
				case MatchControlAction::End:
					return "End";
				default:
					return "Unknown";
			}
		}

		uint32_t ComputeOrderEffectiveTick(uint32_t nextRelevantTick, uint32_t marginTicks) {
			const uint64_t tick = static_cast<uint64_t>(nextRelevantTick) + static_cast<uint64_t>(marginTicks);
			if (tick > 0xFFFFFFFFULL) {
				return 0xFFFFFFFFU;
			}
			return static_cast<uint32_t>(tick);
		}

		bool IsOrderEffectiveTickInWindow(uint32_t effectiveTick, uint32_t nextSimTick, uint32_t lookaheadTicks) {
			if (effectiveTick < nextSimTick) {
				return false;
			}
			return static_cast<uint64_t>(effectiveTick) - static_cast<uint64_t>(nextSimTick) <= static_cast<uint64_t>(lookaheadTicks);
		}

		OrderBarrierDecision EvaluateOrderBarrier(uint16_t ackMask, uint16_t requiredMask, uint64_t elapsedUs, uint64_t timeoutMs) {
			if ((ackMask & requiredMask) == requiredMask) {
				return OrderBarrierDecision::Apply;
			}
			if (elapsedUs >= timeoutMs * 1000ULL) {
				return OrderBarrierDecision::Timeout;
			}
			return OrderBarrierDecision::Wait;
		}

		bool EncodeInputLogHeader(const InputLogHeader& header, std::vector<uint8_t>& outBytes) {
			std::vector<uint8_t> configPayload;
			if (!EncodeStartConfigPayload(header.StartConfig, configPayload) || configPayload.size() > c_MaxMessagePayloadBytes) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(c_InputLogMagic) || !writer.WriteU16(static_cast<uint16_t>(c_InputLogVersion)) || !writer.WriteU16(0) || !writer.WriteU32(static_cast<uint32_t>(configPayload.size())) || !writer.WriteBytes(configPayload.data(), configPayload.size()) || !writer.WriteU32(header.TotalTicks)) {
				return false;
			}
			outBytes = writer.TakeData();
			return true;
		}

		bool DecodeInputLogHeader(std::span<const uint8_t> bytes, InputLogHeader& outHeader, size_t& outConsumed) {
			outConsumed = 0;
			if (bytes.size() < 16) {
				return false;
			}
			NetReader reader(bytes);
			uint32_t magic = 0;
			uint16_t version = 0;
			uint16_t reserved = 0;
			uint32_t configLength = 0;
			if (!reader.ReadU32(magic) || magic != c_InputLogMagic || !reader.ReadU16(version) || version != static_cast<uint16_t>(c_InputLogVersion) || !reader.ReadU16(reserved) || reserved != 0 || !reader.ReadU32(configLength)) {
				return false;
			}
			if (configLength == 0 || configLength > c_MaxMessagePayloadBytes || 12ULL + static_cast<uint64_t>(configLength) + 4ULL > static_cast<uint64_t>(bytes.size())) {
				return false;
			}
			InputLogHeader parsed;
			if (!DecodeStartConfigPayload(bytes.subspan(12, configLength), parsed.StartConfig)) {
				return false;
			}
			const size_t totalTicksOffset = 12 + static_cast<size_t>(configLength);
			NetReader tail(bytes.subspan(totalTicksOffset));
			if (!tail.ReadU32(parsed.TotalTicks)) {
				return false;
			}
			outHeader = std::move(parsed);
			outConsumed = totalTicksOffset + 4;
			return true;
		}

		bool EncodeInputLogChecksumRecord(const InputLogChecksumRecord& record, std::vector<uint8_t>& outPayload) {
			if (record.Tick == 0 || (record.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(record.Tick) || !writer.WriteU64(record.Hash)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeInputLogChecksumRecord(std::span<const uint8_t> payload, InputLogChecksumRecord& outRecord) {
			NetReader reader(payload);
			InputLogChecksumRecord parsed;
			if (!reader.ReadU32(parsed.Tick) || !reader.ReadU64(parsed.Hash) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.Tick == 0 || (parsed.Tick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			outRecord = parsed;
			return true;
		}

		bool EncodeInputLogEndRecord(const InputLogEndRecord& record, std::vector<uint8_t>& outPayload) {
			NetWriter writer;
			if (!writer.WriteU32(record.FinalTick) || !writer.WriteU64(record.FinalHash)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeInputLogEndRecord(std::span<const uint8_t> payload, InputLogEndRecord& outRecord) {
			NetReader reader(payload);
			InputLogEndRecord parsed;
			if (!reader.ReadU32(parsed.FinalTick) || !reader.ReadU64(parsed.FinalHash) || !reader.ExpectEnd()) {
				return false;
			}
			outRecord = parsed;
			return true;
		}

		bool EncodeInputLogRecord(InputLogRecordType type, const uint8_t* payload, size_t payloadSize, std::vector<uint8_t>& outRecord) {
			const uint8_t typeValue = static_cast<uint8_t>(type);
			if (typeValue < static_cast<uint8_t>(InputLogRecordType::OrderedBundle) || typeValue > static_cast<uint8_t>(InputLogRecordType::End)) {
				return false;
			}
			if (payloadSize > c_MaxInputLogRecordBytes || payloadSize > 0xFFFFU || (payloadSize > 0 && payload == nullptr)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU8(typeValue) || !writer.WriteU16(static_cast<uint16_t>(payloadSize))) {
				return false;
			}
			if (payloadSize > 0 && !writer.WriteBytes(payload, payloadSize)) {
				return false;
			}
			outRecord = writer.TakeData();
			return true;
		}

		bool DecodeInputLogRecordHeader(std::span<const uint8_t> data, uint8_t& outType, uint16_t& outPayloadLength, size_t& outHeaderBytes) {
			outHeaderBytes = 0;
			if (data.size() < 3) {
				return false;
			}
			const uint8_t typeValue = data[0];
			if (typeValue < static_cast<uint8_t>(InputLogRecordType::OrderedBundle) || typeValue > static_cast<uint8_t>(InputLogRecordType::End)) {
				return false;
			}
			const uint16_t length = static_cast<uint16_t>(data[1]) | (static_cast<uint16_t>(data[2]) << 8);
			if (length > c_MaxInputLogRecordBytes) {
				return false;
			}
			outType = typeValue;
			outPayloadLength = length;
			outHeaderBytes = 3;
			return true;
		}

		bool CompressInputLogChunkRle(const uint8_t* data, size_t size, std::vector<uint8_t>& outCompressed) {
			outCompressed.clear();
			if (data == nullptr || size == 0 || size > c_InputLogMaxChunkUncompressedBytes) {
				return false;
			}
			size_t index = 0;
			while (index < size) {
				size_t runLength = 1;
				while (index + runLength < size && data[index + runLength] == data[index] && runLength < 128) {
					++runLength;
				}
				if (runLength >= 3) {
					outCompressed.push_back(static_cast<uint8_t>(0x80U | static_cast<uint8_t>(runLength - 1)));
					outCompressed.push_back(data[index]);
					index += runLength;
					continue;
				}
				const size_t literalStart = index;
				size_t literalLength = 0;
				while (index < size && literalLength < 128) {
					if (index + 2 < size && data[index] == data[index + 1] && data[index] == data[index + 2]) {
						break;
					}
					++index;
					++literalLength;
				}
				// literalLength is always >= 1 here: a >=3 run at this index was already consumed above.
				outCompressed.push_back(static_cast<uint8_t>(literalLength - 1));
				outCompressed.insert(outCompressed.end(), data + literalStart, data + literalStart + literalLength);
				if (outCompressed.size() > c_InputLogMaxStoredChunkBytes) {
					outCompressed.clear();
					return false;
				}
			}
			return outCompressed.size() <= c_InputLogMaxStoredChunkBytes;
		}

		bool DecompressInputLogChunkRle(std::span<const uint8_t> compressed, size_t expectedSize, std::vector<uint8_t>& outData) {
			outData.clear();
			if (expectedSize == 0 || expectedSize > c_InputLogMaxChunkUncompressedBytes || compressed.size() > c_InputLogMaxStoredChunkBytes) {
				return false;
			}
			size_t index = 0;
			while (index < compressed.size()) {
				const uint8_t control = compressed[index++];
				if ((control & 0x80U) != 0) {
					const size_t count = static_cast<size_t>(control & 0x7FU) + 1;
					if (index >= compressed.size() || outData.size() + count > expectedSize) {
						return false;
					}
					const uint8_t value = compressed[index++];
					outData.insert(outData.end(), count, value);
				} else {
					const size_t count = static_cast<size_t>(control) + 1;
					if (index + count > compressed.size() || outData.size() + count > expectedSize) {
						return false;
					}
					outData.insert(outData.end(), compressed.begin() + static_cast<std::ptrdiff_t>(index), compressed.begin() + static_cast<std::ptrdiff_t>(index + count));
					index += count;
				}
			}
			return outData.size() == expectedSize;
		}

		bool EncodeInputLogChunkHeader(bool compressed, uint32_t uncompressedSize, uint32_t storedSize, std::vector<uint8_t>& outHeader) {
			if (uncompressedSize == 0 || uncompressedSize > c_InputLogMaxChunkUncompressedBytes || storedSize == 0 || storedSize > c_InputLogMaxStoredChunkBytes) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(c_InputLogChunkMagic) || !writer.WriteU16(static_cast<uint16_t>(c_InputLogVersion)) || !writer.WriteU16(compressed ? 1U : 0U) || !writer.WriteU32(uncompressedSize) || !writer.WriteU32(storedSize)) {
				return false;
			}
			if (writer.GetSize() != c_InputLogChunkHeaderBytes) {
				return false;
			}
			outHeader = writer.TakeData();
			return true;
		}

		bool DecodeInputLogChunkHeader(std::span<const uint8_t> data, bool& outCompressed, uint32_t& outUncompressedSize, uint32_t& outStoredSize) {
			if (data.size() < c_InputLogChunkHeaderBytes) {
				return false;
			}
			NetReader reader(data);
			uint32_t magic = 0;
			uint16_t version = 0;
			uint16_t flags = 0;
			uint32_t uncompressedSize = 0;
			uint32_t storedSize = 0;
			if (!reader.ReadU32(magic) || magic != c_InputLogChunkMagic || !reader.ReadU16(version) || version != static_cast<uint16_t>(c_InputLogVersion) || !reader.ReadU16(flags) || (flags & static_cast<uint16_t>(~1U)) != 0 || !reader.ReadU32(uncompressedSize) || !reader.ReadU32(storedSize)) {
				return false;
			}
			if (uncompressedSize == 0 || uncompressedSize > c_InputLogMaxChunkUncompressedBytes || storedSize == 0 || storedSize > c_InputLogMaxStoredChunkBytes) {
				return false;
			}
			outCompressed = (flags & 1U) != 0;
			outUncompressedSize = uncompressedSize;
			outStoredSize = storedSize;
			return true;
		}

		bool IsChecksumTickInWindow(uint32_t checksumTick, uint32_t completedSimTicks) {
			if (checksumTick == 0 || (checksumTick % c_ChecksumIntervalTicks) != 0) {
				return false;
			}
			// Accept one boundary ahead (while the host completes it) and up to two boundaries behind:
			// [max(60, completedSimTicks - 120), completedSimTicks + 60].
			const uint64_t backWindow = completedSimTicks > 2 * c_ChecksumIntervalTicks ? static_cast<uint64_t>(completedSimTicks - 2 * c_ChecksumIntervalTicks) : 0ULL;
			const uint64_t windowMin = std::max<uint64_t>(c_ChecksumIntervalTicks, backWindow);
			const uint64_t windowMax = static_cast<uint64_t>(completedSimTicks) + c_ChecksumIntervalTicks;
			return static_cast<uint64_t>(checksumTick) >= windowMin && static_cast<uint64_t>(checksumTick) <= windowMax;
		}

		bool CompareChecksumReports(uint32_t checksumTick, uint8_t peerSlot, uint64_t hostHash, uint64_t peerHash, ChecksumComparison& outComparison) {
			outComparison.Tick = checksumTick;
			outComparison.Slot = peerSlot;
			outComparison.HostHash = hostHash;
			outComparison.PeerHash = peerHash;
			outComparison.Match = hostHash == peerHash;
			return outComparison.Match;
		}

		DesyncAction EvaluateDesyncPause(uint32_t checksumTick, uint64_t hostHash, uint8_t hostSlot, uint8_t peerSlot, uint64_t peerHash, bool alreadyDesynced, DesyncNotice& outNotice) {
			if (hostHash == peerHash) {
				return DesyncAction::None;
			}
			if (alreadyDesynced) {
				return DesyncAction::AlreadyPaused;
			}
			outNotice.Tick = checksumTick;
			outNotice.ReporterSlot = hostSlot < c_MaxPlayers ? hostSlot : 0;
			outNotice.OffendingSlot = peerSlot < c_MaxPlayers ? peerSlot : 0;
			outNotice.HostHash = hostHash;
			outNotice.PeerHash = peerHash;
			outNotice.Detail = "checksum mismatch";
			return DesyncAction::Pause;
		}

		// ---- Phase 6 lobby / chat / discovery helpers -------------------------------------------------

		bool NormalizeChatText(std::string_view input, std::string& outValue) {
			outValue.clear();
			std::string stripped;
			if (!StripControlCharacters(input, stripped)) {
				return false;
			}
			if (stripped.empty() || stripped.size() > c_MaxChatBytes) {
				return false;
			}
			outValue = std::move(stripped);
			return true;
		}

		bool IsValidChatScope(uint8_t scopeValue) {
			return scopeValue == static_cast<uint8_t>(ChatScope::All) || scopeValue == static_cast<uint8_t>(ChatScope::Team);
		}

		const char* LobbyErrorReasonName(LobbyErrorReason reason) {
			switch (reason) {
				case LobbyErrorReason::None:
					return "None";
				case LobbyErrorReason::NotHost:
					return "NotHost";
				case LobbyErrorReason::AlreadyStarted:
					return "AlreadyStarted";
				case LobbyErrorReason::NoFreeSlot:
					return "NoFreeSlot";
				case LobbyErrorReason::InvalidSlot:
					return "InvalidSlot";
				case LobbyErrorReason::InvalidTeam:
					return "InvalidTeam";
				case LobbyErrorReason::InvalidColor:
					return "InvalidColor";
				case LobbyErrorReason::InvalidRequest:
					return "InvalidRequest";
				case LobbyErrorReason::StartFailed:
					return "StartFailed";
				case LobbyErrorReason::RateLimited:
					return "RateLimited";
				case LobbyErrorReason::ShuttingDown:
					return "ShuttingDown";
				default:
					return "Unknown";
			}
		}

		int ResolveLobbyColorIndex(uint16_t usedColorMask, int requestedColorIndex) {
			if (requestedColorIndex >= 0 && requestedColorIndex < PlayerColorTable::c_ColorCount && (usedColorMask & static_cast<uint16_t>(1U << requestedColorIndex)) == 0) {
				return requestedColorIndex;
			}
			return PlayerColorTable::FindLowestFreeColorIndex(usedColorMask);
		}

		bool ValidateLobbyRoster(const LobbyRosterStateMessage& state) {
			if (state.MaxPlayers < 2 || state.MaxPlayers > c_MaxPlayers || state.TotalSlots < 2 || state.TotalSlots > c_MaxPlayers || state.MaxPlayers > state.TotalSlots) {
				return false;
			}
			if (state.Roster.size() != state.TotalSlots) {
				return false;
			}
			uint16_t seen = 0;
			for (const LobbyRosterEntry& entry: state.Roster) {
				if (entry.Slot >= state.TotalSlots) {
					return false;
				}
				const uint16_t bit = static_cast<uint16_t>(1U << entry.Slot);
				if ((seen & bit) != 0) {
					return false;
				}
				seen |= bit;
				if (entry.Remote && !entry.Human) {
					return false;
				}
				if (entry.Spectator && !entry.Human) {
					return false;
				}
				if (entry.Human && !entry.Active) {
					return false;
				}
				if (entry.Slot == 0 && (!entry.Active || !entry.Human || entry.Remote || entry.Spectator)) {
					return false;
				}
				if (entry.Team >= c_MaxPlayers || entry.ColorIndex >= c_MaxPlayers) {
					return false;
				}
				if (!entry.PlayerName.empty()) {
					std::string normalized;
					if (!NormalizePlayerName(entry.PlayerName, normalized) || normalized != entry.PlayerName) {
						return false;
					}
				}
				if (entry.Human && entry.PlayerName.empty()) {
					return false;
				}
			}
			const uint16_t expected = state.TotalSlots == c_MaxPlayers ? 0xFFFFU : static_cast<uint16_t>((1U << state.TotalSlots) - 1U);
			if (seen != expected) {
				return false;
			}
			std::string normalizedActivityType;
			std::string normalizedActivityName;
			std::string normalizedScenario;
			if (!NormalizeUtf8Text(state.ActivityType, c_MaxActivityNameBytes, normalizedActivityType) || normalizedActivityType.empty() || normalizedActivityType != state.ActivityType) {
				return false;
			}
			if (!NormalizeUtf8Text(state.ActivityName, c_MaxActivityNameBytes, normalizedActivityName) || normalizedActivityName.empty() || normalizedActivityName != state.ActivityName) {
				return false;
			}
			if (!NormalizeUtf8Text(state.ScenarioName, c_MaxScenarioNameBytes, normalizedScenario) || normalizedScenario.empty() || normalizedScenario != state.ScenarioName) {
				return false;
			}
			return true;
		}

		bool ValidateLobbyClientUpdate(const LobbyClientUpdateMessage& update) {
			if (update.RequestedFlags == 0 || (update.RequestedFlags & static_cast<uint8_t>(~0x1FU)) != 0) {
				return false;
			}
			if (update.Ready > 1 || update.Spectator > 1 || update.Team >= c_MaxPlayers || update.ColorIndex >= c_MaxPlayers) {
				return false;
			}
			if ((update.RequestedFlags & c_LobbyUpdateName) != 0) {
				std::string normalizedName;
				if (!NormalizePlayerName(update.PlayerName, normalizedName) || normalizedName != update.PlayerName) {
					return false;
				}
			} else if (!update.PlayerName.empty()) {
				std::string normalizedName;
				if (!NormalizePlayerName(update.PlayerName, normalizedName) || normalizedName != update.PlayerName) {
					return false;
				}
			}
			return true;
		}

		bool ApplyLobbyClientUpdate(LobbyRosterStateMessage& state, uint8_t slot, const LobbyClientUpdateMessage& update, LobbyErrorReason& outError, bool hostAuthority) {
			outError = LobbyErrorReason::None;
			if (!ValidateLobbyClientUpdate(update)) {
				outError = LobbyErrorReason::InvalidRequest;
				return false;
			}
			if (state.Started) {
				outError = LobbyErrorReason::AlreadyStarted;
				return false;
			}
			if (slot >= c_MaxPlayers || slot >= state.TotalSlots) {
				outError = LobbyErrorReason::InvalidSlot;
				return false;
			}
			if (slot == 0 && !hostAuthority) {
				outError = LobbyErrorReason::InvalidSlot;
				return false;
			}
			LobbyRosterStateMessage updated = state;
			LobbyRosterEntry* entry = nullptr;
			for (LobbyRosterEntry& candidate: updated.Roster) {
				if (candidate.Slot == slot) {
					entry = &candidate;
					break;
				}
			}
			if (entry == nullptr || !entry->Human) {
				outError = LobbyErrorReason::InvalidSlot;
				return false;
			}
			const LobbyRosterEntry before = *entry;
			if ((update.RequestedFlags & c_LobbyUpdateTeam) != 0) {
				if (update.Team >= c_MaxPlayers) {
					outError = LobbyErrorReason::InvalidTeam;
					return false;
				}
				entry->Team = update.Team;
			}
			if ((update.RequestedFlags & c_LobbyUpdateColor) != 0) {
				if (update.ColorIndex >= c_MaxPlayers) {
					outError = LobbyErrorReason::InvalidColor;
					return false;
				}
				uint16_t usedMask = 0;
				for (const LobbyRosterEntry& other: updated.Roster) {
					if (other.Slot != slot && other.Human && other.Active) {
						usedMask |= static_cast<uint16_t>(1U << other.ColorIndex);
					}
				}
				const int resolved = ResolveLobbyColorIndex(usedMask, static_cast<int>(update.ColorIndex));
				if (resolved < 0) {
					outError = LobbyErrorReason::InvalidColor;
					return false;
				}
				entry->ColorIndex = static_cast<uint8_t>(resolved);
			}
			if ((update.RequestedFlags & c_LobbyUpdateReady) != 0) {
				entry->Ready = update.Ready != 0;
			}
			if ((update.RequestedFlags & c_LobbyUpdateSpectator) != 0) {
				entry->Spectator = update.Spectator != 0;
			}
			if ((update.RequestedFlags & c_LobbyUpdateName) != 0) {
				std::string normalizedName;
				if (!NormalizePlayerName(update.PlayerName, normalizedName) || normalizedName.empty() || normalizedName != update.PlayerName) {
					outError = LobbyErrorReason::InvalidRequest;
					return false;
				}
				entry->PlayerName = normalizedName;
			}
			if (!ValidateLobbyRoster(updated)) {
				outError = LobbyErrorReason::InvalidRequest;
				return false;
			}
			if (entry->Active == before.Active && entry->Human == before.Human && entry->Remote == before.Remote && entry->Ready == before.Ready && entry->Spectator == before.Spectator && entry->Team == before.Team && entry->ColorIndex == before.ColorIndex && entry->PlayerName == before.PlayerName) {
				return true;
			}
			++updated.Revision;
			state = std::move(updated);
			return true;
		}

		bool EncodeLobbyRosterPayload(const LobbyRosterStateMessage& state, std::vector<uint8_t>& outPayload) {
			if (state.Magic != c_ProtocolMagic || state.ProtocolVersion != c_ProtocolVersion || !ValidateLobbyRoster(state)) {
				return false;
			}
			uint8_t flags = 0;
			if (state.Started) {
				flags |= 0x01;
			}
			if (state.PasswordRequired) {
				flags |= 0x02;
			}
			if (state.MatchRunning) {
				flags |= 0x04;
			}
			NetWriter writer;
			if (!writer.WriteU32(state.Magic) || !writer.WriteU16(state.ProtocolVersion) || !writer.WriteU32(state.Revision) || !writer.WriteU8(flags) || !writer.WriteU8(state.MaxPlayers) || !writer.WriteU8(state.TotalSlots) || !writer.WriteString(state.ActivityType, c_MaxActivityNameBytes) || !writer.WriteString(state.ActivityName, c_MaxActivityNameBytes) || !writer.WriteString(state.ScenarioName, c_MaxScenarioNameBytes) || !writer.WriteU8(static_cast<uint8_t>(state.Roster.size()))) {
				return false;
			}
			for (const LobbyRosterEntry& entry: state.Roster) {
				uint8_t entryFlags = 0;
				if (entry.Active) {
					entryFlags |= 0x01;
				}
				if (entry.Human) {
					entryFlags |= 0x02;
				}
				if (entry.Remote) {
					entryFlags |= 0x04;
				}
				if (entry.Ready) {
					entryFlags |= 0x08;
				}
				if (entry.Spectator) {
					entryFlags |= 0x10;
				}
				if (!writer.WriteU8(entry.Slot) || !writer.WriteU8(entryFlags) || !writer.WriteU8(entry.Team) || !writer.WriteU8(entry.ColorIndex) || !writer.WriteString(entry.PlayerName, c_MaxPlayerNameBytes)) {
					return false;
				}
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool IsPrivateOrLoopbackIPv4(uint32_t networkOrderAddress) {
			uint8_t octets[4] = {0, 0, 0, 0};
			std::memcpy(octets, &networkOrderAddress, sizeof(octets));
			const uint8_t first = octets[0];
			const uint8_t second = octets[1];
			if (first == 127 || first == 10) {
				return true;
			}
			if (first == 172 && second >= 16 && second <= 31) {
				return true;
			}
			return first == 192 && second == 168;
		}

		bool DecodeLobbyRosterPayload(std::span<const uint8_t> payload, LobbyRosterStateMessage& outState) {
			NetReader reader(payload);
			LobbyRosterStateMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU32(parsed.Revision)) {
				return false;
			}
			uint8_t flags = 0;
			uint8_t rosterCount = 0;
			if (!reader.ReadU8(flags) || flags > 0x07 || !reader.ReadU8(parsed.MaxPlayers) || !reader.ReadU8(parsed.TotalSlots) || !reader.ReadString(parsed.ActivityType, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ActivityName, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ScenarioName, c_MaxScenarioNameBytes) || !reader.ReadU8(rosterCount) || rosterCount != parsed.TotalSlots) {
				return false;
			}
			parsed.Started = (flags & 0x01) != 0;
			parsed.PasswordRequired = (flags & 0x02) != 0;
			parsed.MatchRunning = (flags & 0x04) != 0;
			parsed.Roster.clear();
			parsed.Roster.reserve(rosterCount);
			for (uint8_t index = 0; index < rosterCount; ++index) {
				LobbyRosterEntry entry;
				uint8_t entryFlags = 0;
				if (!reader.ReadU8(entry.Slot) || !reader.ReadU8(entryFlags) || entryFlags > 0x1F || !reader.ReadU8(entry.Team) || !reader.ReadU8(entry.ColorIndex) || !reader.ReadString(entry.PlayerName, c_MaxPlayerNameBytes)) {
					return false;
				}
				entry.Active = (entryFlags & 0x01) != 0;
				entry.Human = (entryFlags & 0x02) != 0;
				entry.Remote = (entryFlags & 0x04) != 0;
				entry.Ready = (entryFlags & 0x08) != 0;
				entry.Spectator = (entryFlags & 0x10) != 0;
				parsed.Roster.push_back(std::move(entry));
			}
			if (!reader.ExpectEnd() || !ValidateLobbyRoster(parsed)) {
				return false;
			}
			outState = std::move(parsed);
			return true;
		}

		bool EncodeLobbyClientUpdatePayload(const LobbyClientUpdateMessage& update, std::vector<uint8_t>& outPayload) {
			if (update.Magic != c_ProtocolMagic || update.ProtocolVersion != c_ProtocolVersion || !ValidateLobbyClientUpdate(update)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(update.Magic) || !writer.WriteU16(update.ProtocolVersion) || !writer.WriteU8(update.RequestedFlags) || !writer.WriteU8(update.Ready) || !writer.WriteU8(update.Team) || !writer.WriteU8(update.ColorIndex) || !writer.WriteU8(update.Spectator) || !writer.WriteString(update.PlayerName, c_MaxPlayerNameBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeLobbyClientUpdatePayload(std::span<const uint8_t> payload, LobbyClientUpdateMessage& outUpdate) {
			NetReader reader(payload);
			LobbyClientUpdateMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU8(parsed.RequestedFlags) || !reader.ReadU8(parsed.Ready) || !reader.ReadU8(parsed.Team) || !reader.ReadU8(parsed.ColorIndex) || !reader.ReadU8(parsed.Spectator) || !reader.ReadString(parsed.PlayerName, c_MaxPlayerNameBytes) || !reader.ExpectEnd() || !ValidateLobbyClientUpdate(parsed)) {
				return false;
			}
			outUpdate = std::move(parsed);
			return true;
		}

		bool EncodeLobbyErrorPayload(const LobbyErrorMessage& error, std::vector<uint8_t>& outPayload) {
			const uint8_t reasonValue = static_cast<uint8_t>(error.Reason);
			if (error.Magic != c_ProtocolMagic || error.ProtocolVersion != c_ProtocolVersion || reasonValue >= static_cast<uint8_t>(LobbyErrorReason::Count)) {
				return false;
			}
			std::string normalizedDetail;
			if (!NormalizeUtf8Text(error.Detail, c_MaxRejectDetailBytes, normalizedDetail)) {
				normalizedDetail.clear();
			}
			NetWriter writer;
			if (!writer.WriteU32(error.Magic) || !writer.WriteU16(error.ProtocolVersion) || !writer.WriteU8(reasonValue) || !writer.WriteString(normalizedDetail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeLobbyErrorPayload(std::span<const uint8_t> payload, LobbyErrorMessage& outError) {
			NetReader reader(payload);
			LobbyErrorMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			uint8_t reasonValue = 0;
			if (!reader.ReadU8(reasonValue) || reasonValue >= static_cast<uint8_t>(LobbyErrorReason::Count)) {
				return false;
			}
			parsed.Reason = static_cast<LobbyErrorReason>(reasonValue);
			if (!reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outError = std::move(parsed);
			return true;
		}

		bool EncodeChatSendPayload(const ChatSendMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || !IsValidChatScope(message.Scope) || message.Reserved != 0) {
				return false;
			}
			std::string normalizedText;
			if (!NormalizeChatText(message.Text, normalizedText)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU8(message.Scope) || !writer.WriteU8(message.Reserved) || !writer.WriteString(normalizedText, c_MaxChatBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeChatSendPayload(std::span<const uint8_t> payload, ChatSendMessage& outMessage) {
			NetReader reader(payload);
			ChatSendMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU8(parsed.Scope) || !IsValidChatScope(parsed.Scope) || !reader.ReadU8(parsed.Reserved) || parsed.Reserved != 0 || !reader.ReadString(parsed.Text, c_MaxChatBytes) || !reader.ExpectEnd()) {
				return false;
			}
			std::string normalizedText;
			if (!NormalizeChatText(parsed.Text, normalizedText) || normalizedText != parsed.Text) {
				return false;
			}
			parsed.Text = std::move(normalizedText);
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeChatMessagePayload(const ChatMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || !IsValidChatScope(message.Scope) || message.SenderSlot >= c_MaxPlayers) {
				return false;
			}
			std::string normalizedName;
			if (!NormalizePlayerName(message.SenderName, normalizedName) || normalizedName.empty() || normalizedName != message.SenderName) {
				return false;
			}
			std::string normalizedText;
			if (!NormalizeChatText(message.Text, normalizedText)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU8(message.Scope) || !writer.WriteU8(message.SenderSlot) || !writer.WriteString(normalizedName, c_MaxPlayerNameBytes) || !writer.WriteString(normalizedText, c_MaxChatBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeChatMessagePayload(std::span<const uint8_t> payload, ChatMessage& outMessage) {
			NetReader reader(payload);
			ChatMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic) {
				return false;
			}
			if (!reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion) {
				return false;
			}
			if (!reader.ReadU8(parsed.Scope) || !IsValidChatScope(parsed.Scope) || !reader.ReadU8(parsed.SenderSlot) || parsed.SenderSlot >= c_MaxPlayers || !reader.ReadString(parsed.SenderName, c_MaxPlayerNameBytes) || !reader.ReadString(parsed.Text, c_MaxChatBytes) || !reader.ExpectEnd()) {
				return false;
			}
			std::string normalizedName;
			std::string normalizedText;
			if (!NormalizePlayerName(parsed.SenderName, normalizedName) || normalizedName.empty() || normalizedName != parsed.SenderName) {
				return false;
			}
			if (!NormalizeChatText(parsed.Text, normalizedText) || normalizedText != parsed.Text) {
				return false;
			}
			parsed.Text = std::move(normalizedText);
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeDiscoveryResponsePayload(const DiscoveryResponse& response, std::vector<uint8_t>& outPayload) {
			if (response.Flags > 0x01 || response.MaxPlayers < 2 || response.MaxPlayers > c_MaxPlayers || response.PlayerCount < 1 || response.PlayerCount > response.MaxPlayers || response.GamePort == 0) {
				return false;
			}
			std::string normalizedVersion;
			std::string normalizedHostName;
			std::string normalizedActivityType;
			std::string normalizedActivityName;
			std::string normalizedScenario;
			if (!NormalizeUtf8Text(response.GameVersion, c_MaxGameVersionBytes, normalizedVersion) || normalizedVersion.empty() || normalizedVersion != response.GameVersion) {
				return false;
			}
			if (!NormalizePlayerName(response.HostName, normalizedHostName) || normalizedHostName.empty() || normalizedHostName != response.HostName) {
				return false;
			}
			if (!NormalizeUtf8Text(response.ActivityType, c_MaxActivityNameBytes, normalizedActivityType) || normalizedActivityType.empty() || normalizedActivityType != response.ActivityType) {
				return false;
			}
			if (!NormalizeUtf8Text(response.ActivityName, c_MaxActivityNameBytes, normalizedActivityName) || normalizedActivityName.empty() || normalizedActivityName != response.ActivityName) {
				return false;
			}
			if (!NormalizeUtf8Text(response.ScenarioName, c_MaxScenarioNameBytes, normalizedScenario) || normalizedScenario.empty() || normalizedScenario != response.ScenarioName) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU8(response.Flags) || !writer.WriteU8(response.PlayerCount) || !writer.WriteU8(response.MaxPlayers) || !writer.WriteU16(response.GamePort) || !writer.WriteString(normalizedVersion, c_MaxGameVersionBytes) || !writer.WriteString(normalizedHostName, c_MaxPlayerNameBytes) || !writer.WriteString(normalizedActivityType, c_MaxActivityNameBytes) || !writer.WriteString(normalizedActivityName, c_MaxActivityNameBytes) || !writer.WriteString(normalizedScenario, c_MaxScenarioNameBytes) || !writer.WriteDigest(response.ModManifestDigest)) {
				return false;
			}
			if (writer.GetSize() > c_MaxDiscoveryResponseBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeDiscoveryResponsePayload(std::span<const uint8_t> payload, DiscoveryResponse& outResponse) {
			if (payload.size() > c_MaxDiscoveryResponseBytes) {
				return false;
			}
			NetReader reader(payload);
			DiscoveryResponse parsed;
			if (!reader.ReadU8(parsed.Flags) || parsed.Flags > 0x01 || !reader.ReadU8(parsed.PlayerCount) || !reader.ReadU8(parsed.MaxPlayers) || parsed.MaxPlayers < 2 || parsed.MaxPlayers > c_MaxPlayers || parsed.PlayerCount < 1 || parsed.PlayerCount > parsed.MaxPlayers || !reader.ReadU16(parsed.GamePort) || parsed.GamePort == 0 || !reader.ReadString(parsed.GameVersion, c_MaxGameVersionBytes) || !reader.ReadString(parsed.HostName, c_MaxPlayerNameBytes) || !reader.ReadString(parsed.ActivityType, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ActivityName, c_MaxActivityNameBytes) || !reader.ReadString(parsed.ScenarioName, c_MaxScenarioNameBytes) || !reader.ReadDigest(parsed.ModManifestDigest) || !reader.ExpectEnd()) {
				return false;
			}
			std::string normalizedVersion;
			std::string normalizedHostName;
			std::string normalizedActivityType;
			std::string normalizedActivityName;
			std::string normalizedScenario;
			if (!NormalizeUtf8Text(parsed.GameVersion, c_MaxGameVersionBytes, normalizedVersion) || normalizedVersion.empty() || normalizedVersion != parsed.GameVersion) {
				return false;
			}
			if (!NormalizePlayerName(parsed.HostName, normalizedHostName) || normalizedHostName.empty() || normalizedHostName != parsed.HostName) {
				return false;
			}
			if (!NormalizeUtf8Text(parsed.ActivityType, c_MaxActivityNameBytes, normalizedActivityType) || normalizedActivityType.empty() || normalizedActivityType != parsed.ActivityType) {
				return false;
			}
			if (!NormalizeUtf8Text(parsed.ActivityName, c_MaxActivityNameBytes, normalizedActivityName) || normalizedActivityName.empty() || normalizedActivityName != parsed.ActivityName) {
				return false;
			}
			if (!NormalizeUtf8Text(parsed.ScenarioName, c_MaxScenarioNameBytes, normalizedScenario) || normalizedScenario.empty() || normalizedScenario != parsed.ScenarioName) {
				return false;
			}
			outResponse = std::move(parsed);
			return true;
		}

		// ------------------------------------------------------------------
		// Phase 8 mod manifest / verified mod sync codecs (0x0501-0x050E)
		// ------------------------------------------------------------------

		namespace {

			bool IsValidModSyncModuleKind(uint8_t kind) {
				return kind == c_ModSyncKindOfficial || kind == c_ModSyncKindUser;
			}

			bool IsValidUserSyncModuleName(const std::string& name) {
				ModSync::PathStatus status = ModSync::PathStatus::Ok;
				return ModSync::ValidateModuleName(name, status) && !ModSync::IsOfficialModuleName(name);
			}

			bool IsValidSyncRelativePath(const std::string& path) {
				ModSync::PathStatus status = ModSync::PathStatus::Ok;
				return ModSync::ValidateRelativePath(path, status);
			}

			std::string ToLowerAscii(std::string_view input) {
				std::string result(input);
				std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) { return static_cast<char>(character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character); });
				return result;
			}

			bool NormalizeSyncDetail(std::string_view input, std::string& outValue) {
				outValue.clear();
				if (input.empty()) {
					return true;
				}
				return NormalizeUtf8Text(input, c_MaxRejectDetailBytes, outValue);
			}

			bool ValidateManifestResponseMessage(const ModManifestResponseMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.ManifestVersion != 1 || (message.Flags & ~0x01U) != 0) {
					return false;
				}
				if (message.Modules.size() > c_MaxManifestResponseModules) {
					return false;
				}
				if ((message.Flags & 0x01U) != 0 && message.Modules.size() < c_MaxManifestResponseModules) {
					return false; // Truncated flag is only meaningful at the module-list cap.
				}
				std::set<std::string> seenNames;
				for (const ModManifestModuleSummary& module: message.Modules) {
					if (!IsValidModSyncModuleKind(module.Kind)) {
						return false;
					}
					ModSync::PathStatus status = ModSync::PathStatus::Ok;
					if (!ModSync::ValidateModuleName(module.Name, status)) {
						return false;
					}
					const std::string key = ToLowerAscii(module.Name);
					if (!seenNames.insert(key).second) {
						return false; // Case-insensitive duplicate module names are rejected (Windows/Android FS safety).
					}
					if (module.FileCount > c_MaxManifestSummaryFilesPerModule || module.TotalBytes > c_MaxManifestSummaryBytesPerModule) {
						return false;
					}
				}
				return true;
			}

			bool ValidateSyncOfferMessage(const ModSyncOfferMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || message.OfferId == 0) {
					return false;
				}
				if (message.Modules.empty() || message.Modules.size() > c_MaxSyncOfferModules) {
					return false;
				}
				std::set<std::string> seenNames;
				uint64_t sumFiles = 0;
				uint64_t sumBytes = 0;
				for (const ModSyncOfferModule& module: message.Modules) {
					if (module.Kind != c_ModSyncKindUser || !IsValidUserSyncModuleName(module.Name)) {
						return false;
					}
					if (!seenNames.insert(ToLowerAscii(module.Name)).second) {
						return false; // Case-insensitive duplicate module names are rejected.
					}
					if (module.FileCount == 0 || module.FileCount > c_MaxSyncFilesPerModule) {
						return false;
					}
					if (module.TotalBytes > c_MaxSyncTotalBytes) {
						return false;
					}
					sumFiles += module.FileCount;
					sumBytes += module.TotalBytes;
					if (sumFiles > c_MaxSyncTotalFiles || sumBytes > c_MaxSyncTotalBytes) {
						return false;
					}
				}
				return sumFiles == message.TotalFiles && sumBytes == message.TotalBytes;
			}

			bool ValidateModuleFilesMessage(const ModSyncModuleFilesMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || !IsValidUserSyncModuleName(message.ModuleName)) {
					return false;
				}
				if ((message.Flags & ~0x01U) != 0) {
					return false;
				}
				if (message.TotalCount == 0 || message.TotalCount > c_MaxSyncFilesPerModule || message.Files.empty() || message.Files.size() > c_MaxSyncFilesPerListMessage) {
					return false;
				}
				if (message.StartIndex >= message.TotalCount || message.StartIndex + static_cast<uint32_t>(message.Files.size()) > message.TotalCount) {
					return false;
				}
				if ((message.Flags & 0x01U) != 0 && (message.StartIndex != 0 || message.Files.size() > c_MaxSyncModulePreviewEntries)) {
					return false;
				}
				std::set<std::string> seenLowerPaths;
				for (const ModSyncFileEntry& file: message.Files) {
					if (!IsValidSyncRelativePath(file.Path) || file.Size > c_MaxSyncFileBytes) {
						return false;
					}
					if (!seenLowerPaths.insert(ToLowerAscii(file.Path)).second) {
						return false;
					}
				}
				// Bound the encoded frame size (fixed header 25 bytes + module name; 42 bytes + path per entry)
				// so preview/file-list frames can never overflow the bounded inbound control queue.
				size_t encodedSize = 25 + message.ModuleName.size();
				for (const ModSyncFileEntry& file: message.Files) {
					encodedSize += 42 + file.Path.size();
				}
				if (encodedSize > c_MaxSyncModuleFilesPayloadBytes) {
					return false;
				}
				return true;
			}

			bool ValidateSyncAcceptMessage(const ModSyncAcceptMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0) {
					return false;
				}
				return message.AcceptedMask != 0 && (message.AcceptedMask >> c_MaxSyncOfferModules) == 0;
			}

			bool ValidateSyncChunkRequest(const ModSyncChunkRequestMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || !IsValidUserSyncModuleName(message.ModuleName) || !IsValidSyncRelativePath(message.Path)) {
					return false;
				}
				if (message.Length == 0 || message.Length > c_MaxSyncChunkBytes || message.Offset >= c_MaxSyncFileBytes) {
					return false;
				}
				return static_cast<uint64_t>(message.Length) <= c_MaxSyncFileBytes - message.Offset;
			}

			bool ValidateSyncChunkMessage(const ModSyncChunkMessage& message) {
				if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || !IsValidUserSyncModuleName(message.ModuleName) || !IsValidSyncRelativePath(message.Path)) {
					return false;
				}
				if (message.Bytes.empty() || message.Bytes.size() > c_MaxSyncChunkBytes || message.Offset >= c_MaxSyncFileBytes) {
					return false;
				}
				return static_cast<uint64_t>(message.Bytes.size()) <= c_MaxSyncFileBytes - message.Offset;
			}

			bool ValidateSyncErrorCodeValue(uint8_t codeValue) {
				return codeValue < static_cast<uint8_t>(ModSyncErrorCode::Count);
			}

		} // namespace

		const char* ModSyncErrorCodeName(ModSyncErrorCode code) {
			switch (code) {
				case ModSyncErrorCode::None:
					return "None";
				case ModSyncErrorCode::NoSyncableModules:
					return "NoSyncableModules";
				case ModSyncErrorCode::LimitsExceeded:
					return "LimitsExceeded";
				case ModSyncErrorCode::BadRequest:
					return "BadRequest";
				case ModSyncErrorCode::BadPath:
					return "BadPath";
				case ModSyncErrorCode::NotOffered:
					return "NotOffered";
				case ModSyncErrorCode::ConsentRequired:
					return "ConsentRequired";
				case ModSyncErrorCode::SessionMismatch:
					return "SessionMismatch";
				case ModSyncErrorCode::FileHashMismatch:
					return "FileHashMismatch";
				case ModSyncErrorCode::ChunkHashMismatch:
					return "ChunkHashMismatch";
				case ModSyncErrorCode::SizeMismatch:
					return "SizeMismatch";
				case ModSyncErrorCode::InstallFailed:
					return "InstallFailed";
				case ModSyncErrorCode::DigestMismatch:
					return "DigestMismatch";
				case ModSyncErrorCode::Timeout:
					return "Timeout";
				case ModSyncErrorCode::Cancelled:
					return "Cancelled";
				case ModSyncErrorCode::Declined:
					return "Declined";
				case ModSyncErrorCode::InternalError:
					return "InternalError";
				default:
					return "Unknown";
			}
		}

		const char* ModSyncResultCodeName(ModSyncResultCode code) {
			switch (code) {
				case ModSyncResultCode::RestartRequired:
					return "RestartRequired";
				case ModSyncResultCode::Failed:
					return "Failed";
				default:
					return "Unknown";
			}
		}

		bool EncodeModManifestRequestPayload(const ModManifestRequestMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.Flags != 0) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.RequestId) || !writer.WriteU8(message.Flags)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModManifestRequestPayload(std::span<const uint8_t> payload, ModManifestRequestMessage& outMessage) {
			if (payload.size() != c_MaxModManifestRequestPayload) {
				return false;
			}
			NetReader reader(payload);
			ModManifestRequestMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.RequestId) || !reader.ReadU8(parsed.Flags) || parsed.Flags != 0 || !reader.ExpectEnd()) {
				return false;
			}
			outMessage = parsed;
			return true;
		}

		bool EncodeModManifestResponsePayload(const ModManifestResponseMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateManifestResponseMessage(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.RequestId) || !writer.WriteU32(message.ManifestVersion) || !writer.WriteU8(message.Flags) || !writer.WriteDigest(message.OverallDigest) || !writer.WriteU8(static_cast<uint8_t>(message.Modules.size()))) {
				return false;
			}
			for (const ModManifestModuleSummary& module: message.Modules) {
				if (!writer.WriteU8(module.Kind) || !writer.WriteString(module.Name, c_MaxModModuleNameBytes) || !writer.WriteDigest(module.Digest) || !writer.WriteU32(module.FileCount) || !writer.WriteU64(module.TotalBytes)) {
					return false;
				}
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModManifestResponsePayload(std::span<const uint8_t> payload, ModManifestResponseMessage& outMessage) {
			if (payload.size() > c_MaxMessagePayloadBytes) {
				return false;
			}
			NetReader reader(payload);
			ModManifestResponseMessage parsed;
			uint8_t moduleCount = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.RequestId) || !reader.ReadU32(parsed.ManifestVersion) || !reader.ReadU8(parsed.Flags) || !reader.ReadDigest(parsed.OverallDigest) || !reader.ReadU8(moduleCount) || moduleCount > c_MaxManifestResponseModules) {
				return false;
			}
			parsed.Modules.reserve(moduleCount);
			for (uint8_t index = 0; index < moduleCount; ++index) {
				ModManifestModuleSummary module;
				if (!reader.ReadU8(module.Kind) || !reader.ReadString(module.Name, c_MaxModModuleNameBytes) || !reader.ReadDigest(module.Digest) || !reader.ReadU32(module.FileCount) || !reader.ReadU64(module.TotalBytes)) {
					return false;
				}
				parsed.Modules.push_back(std::move(module));
			}
			if (!reader.ExpectEnd() || !ValidateManifestResponseMessage(parsed)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncOfferPayload(const ModSyncOfferMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateSyncOfferMessage(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU32(message.OfferId) || !writer.WriteDigest(message.HostManifestDigest) || !writer.WriteDigest(message.ClientManifestDigest) || !writer.WriteU32(message.TotalFiles) || !writer.WriteU64(message.TotalBytes) || !writer.WriteU8(static_cast<uint8_t>(message.Modules.size()))) {
				return false;
			}
			for (const ModSyncOfferModule& module: message.Modules) {
				uint8_t flags = module.OverwriteNeeded ? 0x01 : 0x00;
				if (!writer.WriteU8(module.Kind) || !writer.WriteString(module.Name, c_MaxModModuleNameBytes) || !writer.WriteDigest(module.Digest) || !writer.WriteU32(module.FileCount) || !writer.WriteU64(module.TotalBytes) || !writer.WriteU8(flags)) {
					return false;
				}
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncOfferPayload(std::span<const uint8_t> payload, ModSyncOfferMessage& outMessage) {
			if (payload.size() > c_MaxMessagePayloadBytes) {
				return false;
			}
			NetReader reader(payload);
			ModSyncOfferMessage parsed;
			uint8_t moduleCount = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadU32(parsed.OfferId) || !reader.ReadDigest(parsed.HostManifestDigest) || !reader.ReadDigest(parsed.ClientManifestDigest) || !reader.ReadU32(parsed.TotalFiles) || !reader.ReadU64(parsed.TotalBytes) || !reader.ReadU8(moduleCount) || moduleCount == 0 || moduleCount > c_MaxSyncOfferModules) {
				return false;
			}
			parsed.Modules.reserve(moduleCount);
			for (uint8_t index = 0; index < moduleCount; ++index) {
				ModSyncOfferModule module;
				uint8_t flags = 0;
				if (!reader.ReadU8(module.Kind) || !reader.ReadString(module.Name, c_MaxModModuleNameBytes) || !reader.ReadDigest(module.Digest) || !reader.ReadU32(module.FileCount) || !reader.ReadU64(module.TotalBytes) || !reader.ReadU8(flags) || (flags & ~0x01U) != 0) {
					return false;
				}
				module.OverwriteNeeded = (flags & 0x01) != 0;
				parsed.Modules.push_back(std::move(module));
			}
			if (!reader.ExpectEnd() || !ValidateSyncOfferMessage(parsed)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncModuleFilesPayload(const ModSyncModuleFilesMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateModuleFilesMessage(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(message.ModuleName, c_MaxModModuleNameBytes) || !writer.WriteU32(message.StartIndex) || !writer.WriteU32(message.TotalCount) || !writer.WriteU8(message.Flags) || !writer.WriteU32(static_cast<uint32_t>(message.Files.size()))) {
				return false;
			}
			for (const ModSyncFileEntry& file: message.Files) {
				if (!writer.WriteString(file.Path, c_MaxModRelativePathBytes) || !writer.WriteU64(file.Size) || !writer.WriteDigest(file.Hash)) {
					return false;
				}
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncModuleFilesPayload(std::span<const uint8_t> payload, ModSyncModuleFilesMessage& outMessage) {
			if (payload.size() > c_MaxMessagePayloadBytes) {
				return false;
			}
			NetReader reader(payload);
			ModSyncModuleFilesMessage parsed;
			uint32_t count = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadString(parsed.ModuleName, c_MaxModModuleNameBytes) || !reader.ReadU32(parsed.StartIndex) || !reader.ReadU32(parsed.TotalCount) || !reader.ReadU8(parsed.Flags) || !reader.ReadU32(count) || count == 0 || count > c_MaxSyncFilesPerListMessage) {
				return false;
			}
			if (reader.Remaining() < static_cast<size_t>(count) * (2 + 8 + c_DigestBytes)) {
				return false;
			}
			parsed.Files.reserve(count);
			for (uint32_t index = 0; index < count; ++index) {
				ModSyncFileEntry file;
				if (!reader.ReadString(file.Path, c_MaxModRelativePathBytes) || !reader.ReadU64(file.Size) || !reader.ReadDigest(file.Hash)) {
					return false;
				}
				parsed.Files.push_back(std::move(file));
			}
			if (!reader.ExpectEnd() || !ValidateModuleFilesMessage(parsed)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncAcceptPayload(const ModSyncAcceptMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateSyncAcceptMessage(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU32(message.AcceptedMask)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncAcceptPayload(std::span<const uint8_t> payload, ModSyncAcceptMessage& outMessage) {
			NetReader reader(payload);
			ModSyncAcceptMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadU32(parsed.AcceptedMask) || !reader.ExpectEnd() || !ValidateSyncAcceptMessage(parsed)) {
				return false;
			}
			outMessage = parsed;
			return true;
		}

		bool EncodeModSyncDeclinePayload(const ModSyncDeclineMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0) {
				return false;
			}
			std::string normalizedReason;
			if (!NormalizeSyncDetail(message.Reason, normalizedReason)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(normalizedReason, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncDeclinePayload(std::span<const uint8_t> payload, ModSyncDeclineMessage& outMessage) {
			NetReader reader(payload);
			ModSyncDeclineMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadString(parsed.Reason, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncChunkRequestPayload(const ModSyncChunkRequestMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateSyncChunkRequest(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(message.ModuleName, c_MaxModModuleNameBytes) || !writer.WriteString(message.Path, c_MaxModRelativePathBytes) || !writer.WriteU64(message.Offset) || !writer.WriteU32(message.Length)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncChunkRequestPayload(std::span<const uint8_t> payload, ModSyncChunkRequestMessage& outMessage) {
			NetReader reader(payload);
			ModSyncChunkRequestMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadString(parsed.ModuleName, c_MaxModModuleNameBytes) || !reader.ReadString(parsed.Path, c_MaxModRelativePathBytes) || !reader.ReadU64(parsed.Offset) || !reader.ReadU32(parsed.Length) || !reader.ExpectEnd() || !ValidateSyncChunkRequest(parsed)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncChunkPayload(const ModSyncChunkMessage& message, std::vector<uint8_t>& outPayload) {
			if (!ValidateSyncChunkMessage(message)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(message.ModuleName, c_MaxModModuleNameBytes) || !writer.WriteString(message.Path, c_MaxModRelativePathBytes) || !writer.WriteU64(message.Offset) || !writer.WriteU32(static_cast<uint32_t>(message.Bytes.size())) || !writer.WriteBytes(message.Bytes.data(), message.Bytes.size()) || !writer.WriteDigest(message.ChunkHash)) {
				return false;
			}
			if (writer.GetSize() > c_MaxMessagePayloadBytes) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncChunkPayload(std::span<const uint8_t> payload, ModSyncChunkMessage& outMessage) {
			if (payload.size() > c_MaxMessagePayloadBytes) {
				return false;
			}
			NetReader reader(payload);
			ModSyncChunkMessage parsed;
			uint32_t length = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadString(parsed.ModuleName, c_MaxModModuleNameBytes) || !reader.ReadString(parsed.Path, c_MaxModRelativePathBytes) || !reader.ReadU64(parsed.Offset) || !reader.ReadU32(length) || length == 0 || length > c_MaxSyncChunkBytes) {
				return false;
			}
			if (reader.Remaining() < static_cast<size_t>(length) + c_DigestBytes) {
				return false;
			}
			parsed.Bytes.resize(length);
			if (!reader.ReadBytes(parsed.Bytes.data(), length) || !reader.ReadDigest(parsed.ChunkHash) || !reader.ExpectEnd() || !ValidateSyncChunkMessage(parsed)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncFileCompletePayload(const ModSyncFileCompleteMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || !IsValidUserSyncModuleName(message.ModuleName) || !IsValidSyncRelativePath(message.Path)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(message.ModuleName, c_MaxModModuleNameBytes) || !writer.WriteString(message.Path, c_MaxModRelativePathBytes) || !writer.WriteDigest(message.FileHash)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncFileCompletePayload(std::span<const uint8_t> payload, ModSyncFileCompleteMessage& outMessage) {
			NetReader reader(payload);
			ModSyncFileCompleteMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadString(parsed.ModuleName, c_MaxModModuleNameBytes) || !reader.ReadString(parsed.Path, c_MaxModRelativePathBytes) || !reader.ReadDigest(parsed.FileHash) || !reader.ExpectEnd() || !IsValidUserSyncModuleName(parsed.ModuleName) || !IsValidSyncRelativePath(parsed.Path)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncCompletePayload(const ModSyncCompleteMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || message.Result > 1) {
				return false;
			}
			std::string normalizedDetail;
			if (!NormalizeSyncDetail(message.Detail, normalizedDetail)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU8(message.Result) || !writer.WriteDigest(message.NewManifestDigest) || !writer.WriteString(normalizedDetail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncCompletePayload(std::span<const uint8_t> payload, ModSyncCompleteMessage& outMessage) {
			NetReader reader(payload);
			ModSyncCompleteMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadU8(parsed.Result) || parsed.Result > 1 || !reader.ReadDigest(parsed.NewManifestDigest) || !reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncErrorPayload(const ModSyncErrorMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || !ValidateSyncErrorCodeValue(static_cast<uint8_t>(message.Code))) {
				return false;
			}
			std::string normalizedDetail;
			if (!NormalizeSyncDetail(message.Detail, normalizedDetail)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU8(static_cast<uint8_t>(message.Code)) || !writer.WriteString(normalizedDetail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncErrorPayload(std::span<const uint8_t> payload, ModSyncErrorMessage& outMessage) {
			NetReader reader(payload);
			ModSyncErrorMessage parsed;
			uint8_t codeValue = 0;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || !reader.ReadU8(codeValue) || !ValidateSyncErrorCodeValue(codeValue) || !reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			parsed.Code = static_cast<ModSyncErrorCode>(codeValue);
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncOverwriteConsentPayload(const ModSyncOverwriteConsentMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || !IsValidUserSyncModuleName(message.ModuleName) || message.Allow > 1) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteString(message.ModuleName, c_MaxModModuleNameBytes) || !writer.WriteU8(message.Allow)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncOverwriteConsentPayload(std::span<const uint8_t> payload, ModSyncOverwriteConsentMessage& outMessage) {
			NetReader reader(payload);
			ModSyncOverwriteConsentMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadString(parsed.ModuleName, c_MaxModModuleNameBytes) || !reader.ReadU8(parsed.Allow) || parsed.Allow > 1 || !reader.ExpectEnd() || !IsValidUserSyncModuleName(parsed.ModuleName)) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncResultPayload(const ModSyncResultMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || message.Result >= static_cast<uint8_t>(ModSyncResultCode::Count)) {
				return false;
			}
			std::string normalizedDetail;
			if (!NormalizeSyncDetail(message.Detail, normalizedDetail)) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU8(message.Result) || !writer.WriteDigest(message.HostManifestDigest) || !writer.WriteString(normalizedDetail, c_MaxRejectDetailBytes)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncResultPayload(std::span<const uint8_t> payload, ModSyncResultMessage& outMessage) {
			NetReader reader(payload);
			ModSyncResultMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadU8(parsed.Result) || parsed.Result >= static_cast<uint8_t>(ModSyncResultCode::Count) || !reader.ReadDigest(parsed.HostManifestDigest) || !reader.ReadString(parsed.Detail, c_MaxRejectDetailBytes) || !reader.ExpectEnd()) {
				return false;
			}
			outMessage = std::move(parsed);
			return true;
		}

		bool EncodeModSyncProgressPayload(const ModSyncProgressMessage& message, std::vector<uint8_t>& outPayload) {
			if (message.Magic != c_ProtocolMagic || message.ProtocolVersion != c_ProtocolVersion || message.SessionId == 0 || message.FilesVerified > message.FilesTotal || message.FilesTotal > c_MaxSyncTotalFiles || message.BytesVerified > message.BytesTotal || message.BytesTotal > c_MaxSyncTotalBytes) {
				return false;
			}
			NetWriter writer;
			if (!writer.WriteU32(message.Magic) || !writer.WriteU16(message.ProtocolVersion) || !writer.WriteU32(message.SessionId) || !writer.WriteU32(message.FilesVerified) || !writer.WriteU32(message.FilesTotal) || !writer.WriteU64(message.BytesVerified) || !writer.WriteU64(message.BytesTotal)) {
				return false;
			}
			outPayload = writer.TakeData();
			return true;
		}

		bool DecodeModSyncProgressPayload(std::span<const uint8_t> payload, ModSyncProgressMessage& outMessage) {
			NetReader reader(payload);
			ModSyncProgressMessage parsed;
			if (!reader.ReadU32(parsed.Magic) || parsed.Magic != c_ProtocolMagic || !reader.ReadU16(parsed.ProtocolVersion) || parsed.ProtocolVersion != c_ProtocolVersion || !reader.ReadU32(parsed.SessionId) || parsed.SessionId == 0 || !reader.ReadU32(parsed.FilesVerified) || !reader.ReadU32(parsed.FilesTotal) || !reader.ReadU64(parsed.BytesVerified) || !reader.ReadU64(parsed.BytesTotal) || !reader.ExpectEnd()) {
				return false;
			}
			if (parsed.FilesVerified > parsed.FilesTotal || parsed.FilesTotal > c_MaxSyncTotalFiles || parsed.BytesVerified > parsed.BytesTotal || parsed.BytesTotal > c_MaxSyncTotalBytes) {
				return false;
			}
			outMessage = parsed;
			return true;
		}

	} // namespace NetProtocol

} // namespace RTE
