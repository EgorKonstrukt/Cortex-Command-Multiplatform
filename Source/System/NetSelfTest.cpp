#include "NetSelfTest.h"

#include "GameVersion.h"
#include "MultiplayerMan.h"
#include "ModManifest.h"
#include "ModSync.h"
#include "NetConnection.h"
#include "NetCrypto.h"
#include "NetLog.h"
#include "NetPortMapper.h"
#include "NetProtocol.h"
#include "NetSocket.h"
#include "Sha256.h"
#include "System.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace RTE;

namespace {

	bool s_AllPassed = true;
	int s_CheckCount = 0;
	int s_CheckFailedCount = 0;

	void Check(bool condition, const std::string& description) {
		++s_CheckCount;
		if (condition) {
			std::cout << "[netselftest] PASS " << description << "\n";
		} else {
			s_AllPassed = false;
			++s_CheckFailedCount;
			std::cerr << "[netselftest] FAIL " << description << "\n";
		}
	}

	void SleepOneMs() {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}

	template <typename Predicate>
	bool WaitFor(Predicate predicate, int timeoutMs = 1000) {
		const auto startTime = std::chrono::steady_clock::now();
		while (!predicate()) {
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			SleepOneMs();
		}
		return true;
	}

	std::span<const uint8_t> Bytes(const std::vector<uint8_t>& data) {
		if (data.empty()) {
			return std::span<const uint8_t>();
		}
		return std::span<const uint8_t>(data.data(), data.size());
	}

	NetProtocol::AdmissionPolicy MakePolicy() {
		NetProtocol::AdmissionPolicy policy;
		policy.GameVersion = c_VersionString;
		policy.ActivityName = "NetTest";
		policy.ScenarioName = "NetTestArena";
		policy.ModManifestDigest = {};
		policy.CurrentPlayerCount = 0;
		policy.MaxPlayers = NetProtocol::c_MaxPlayers;
		return policy;
	}

	NetProtocol::HandshakeRequest MakeRequest() {
		NetProtocol::HandshakeRequest request;
		request.GameVersion = c_VersionString;
		request.ActivityName = "NetTest";
		request.ScenarioName = "NetTestArena";
		request.PlayerName = "Loopback";
		request.ModManifestDigest = {};
		request.ClientNonce = 0x1122334455667788ULL;
		return request;
	}

	bool RawSendAll(NetSocket& socket, const uint8_t* data, size_t size) {
		size_t sent = 0;
		int idleIterations = 0;
		while (sent < size) {
			size_t chunk = 0;
			const NetSocket::IoStatus status = socket.Send(data + sent, size - sent, chunk);
			if (status == NetSocket::IoStatus::Ok && chunk > 0) {
				sent += chunk;
				idleIterations = 0;
				continue;
			}
			if (status == NetSocket::IoStatus::WouldBlock) {
				if (++idleIterations > 1000) {
					return false;
				}
				SleepOneMs();
				continue;
			}
			return false;
		}
		return true;
	}

	bool RawSendTo(NetSocket& socket, const NetAddress& destination, const uint8_t* data, size_t size) {
		for (int attempt = 0; attempt < 100; ++attempt) {
			size_t sent = 0;
			const NetSocket::IoStatus status = socket.SendTo(data, size, destination, sent);
			if (status == NetSocket::IoStatus::Ok && sent == size) {
				return true;
			}
			if (status != NetSocket::IoStatus::WouldBlock) {
				return false;
			}
			SleepOneMs();
		}
		return false;
	}

	bool RawReceiveFrame(NetSocket& socket, std::vector<uint8_t>& buffer, uint16_t& outType, std::vector<uint8_t>& outPayload, int timeoutMs = 1000) {
		const auto startTime = std::chrono::steady_clock::now();
		for (;;) {
			if (buffer.size() >= NetProtocol::c_FrameHeaderBytes) {
				uint16_t type = 0;
				uint32_t payloadLength = 0;
				if (!NetProtocol::DecodeFrameHeader(buffer.data(), buffer.size(), type, payloadLength)) {
					return false;
				}
				const size_t frameSize = NetProtocol::c_FrameHeaderBytes + static_cast<size_t>(payloadLength);
				if (buffer.size() >= frameSize) {
					outType = type;
					outPayload.assign(buffer.begin() + static_cast<std::ptrdiff_t>(NetProtocol::c_FrameHeaderBytes), buffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
					buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
					return true;
				}
			}
			uint8_t temp[1024];
			size_t received = 0;
			const NetSocket::IoStatus status = socket.Receive(temp, sizeof(temp), received);
			if (status == NetSocket::IoStatus::Ok) {
				if (received > 0) {
					buffer.insert(buffer.end(), temp, temp + received);
				}
				continue;
			}
			if (status == NetSocket::IoStatus::WouldBlock) {
				const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
				if (elapsed > timeoutMs) {
					return false;
				}
				SleepOneMs();
				continue;
			}
			return false;
		}
	}

	bool CreateConnectionPair(std::unique_ptr<NetConnection>& outClient, std::unique_ptr<NetConnection>& outHost) {
		NetSocket listener;
		if (!listener.Listen(0, true)) {
			return false;
		}
		const uint16_t port = listener.GetLocalPort();
		if (port == 0) {
			return false;
		}
		auto client = std::make_unique<NetConnection>();
		client->SetHeartbeatIntervalMs(0);
		if (!client->Connect(NetAddress::FromLoopback(port), 1000)) {
			return false;
		}
		std::unique_ptr<NetSocket> accepted;
		WaitFor(
		    [&]() {
			    accepted = listener.Accept();
			    return accepted != nullptr;
		    },
		    1000);
		if (!accepted) {
			return false;
		}
		listener.Close();
		auto host = std::make_unique<NetConnection>();
		host->SetHeartbeatIntervalMs(0);
		host->AttachAcceptedSocket(std::move(accepted));
		outClient = std::move(client);
		outHost = std::move(host);
		return true;
	}

	bool EstablishConnectionPair(std::unique_ptr<NetConnection>& outClient, std::unique_ptr<NetConnection>& outHost, const NetProtocol::AdmissionPolicy& policy, const NetProtocol::HandshakeRequest& request, uint8_t assignedSlot = 3, uint32_t sessionToken = 0xA1B2C3D4U, uint16_t udpPort = NetProtocol::c_DefaultPort, uint64_t hostNonce = 0x0102030405060708ULL) {
		if (!CreateConnectionPair(outClient, outHost)) {
			return false;
		}
		outHost->ConfigureHostHandshake(policy, assignedSlot, sessionToken, udpPort, hostNonce);
		if (!outClient->SendHandshakeRequest(request)) {
			return false;
		}
		return WaitFor(
		    [&]() {
			    outHost->Update();
			    outClient->Update();
			    return outClient->IsEstablished() && outHost->IsEstablished();
		    },
		    1000);
	}

	bool CreateRawHostPair(std::unique_ptr<NetSocket>& outRawClient, std::unique_ptr<NetConnection>& outHost, const NetProtocol::AdmissionPolicy& policy, uint8_t assignedSlot = 0, uint32_t sessionToken = 0x55667788U, uint16_t udpPort = NetProtocol::c_DefaultPort, uint64_t hostNonce = 0x1111222233334444ULL, const NetAddress& remoteAddressOverride = NetAddress()) {
		NetSocket listener;
		if (!listener.Listen(0, true)) {
			return false;
		}
		const uint16_t port = listener.GetLocalPort();
		if (port == 0) {
			return false;
		}
		auto rawClient = std::make_unique<NetSocket>();
		if (!rawClient->Connect(NetAddress::FromLoopback(port), 1000)) {
			return false;
		}
		std::unique_ptr<NetSocket> accepted;
		WaitFor(
		    [&]() {
			    accepted = listener.Accept();
			    return accepted != nullptr;
		    },
		    1000);
		if (!accepted) {
			return false;
		}
		listener.Close();
		auto host = std::make_unique<NetConnection>();
		host->SetHeartbeatIntervalMs(0);
		// Optional synthetic peer address for per-IP quota tests (the accepted socket still runs on loopback).
		host->AttachAcceptedSocket(std::move(accepted), remoteAddressOverride);
		host->ConfigureHostHandshake(policy, assignedSlot, sessionToken, udpPort, hostNonce);
		outRawClient = std::move(rawClient);
		outHost = std::move(host);
		return true;
	}

	bool BuildHandshakeFrame(const NetProtocol::HandshakeRequest& request, std::vector<uint8_t>& outFrame) {
		std::vector<uint8_t> payload;
		if (!NetProtocol::EncodeHandshakeRequestPayload(request, payload)) {
			return false;
		}
		return NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), payload.data(), payload.size(), outFrame);
	}

	void TestProtocolPrimitives() {
		NetProtocol::NetWriter writer;
		const bool writeOk = writer.WriteU8(0xAB) && writer.WriteU16(0x1234) && writer.WriteU32(0x89ABCDEFU) && writer.WriteU64(0x0123456789ABCDEFULL);
		const std::vector<uint8_t> primitiveBytes = writer.GetData();
		Check(writeOk && primitiveBytes.size() == 15 && primitiveBytes[0] == 0xAB && primitiveBytes[1] == 0x34 && primitiveBytes[2] == 0x12 && primitiveBytes[3] == 0xEF && primitiveBytes[4] == 0xCD && primitiveBytes[5] == 0xAB && primitiveBytes[6] == 0x89 && primitiveBytes[7] == 0xEF && primitiveBytes[14] == 0x01, "NetWriter writes fixed-width little-endian primitives");

		NetProtocol::NetReader reader(primitiveBytes.data(), primitiveBytes.size());
		uint8_t readU8 = 0;
		uint16_t readU16 = 0;
		uint32_t readU32 = 0;
		uint64_t readU64 = 0;
		const bool readOk = reader.ReadU8(readU8) && reader.ReadU16(readU16) && reader.ReadU32(readU32) && reader.ReadU64(readU64) && reader.Ok() && reader.Remaining() == 0;
		Check(readOk && readU8 == 0xAB && readU16 == 0x1234 && readU32 == 0x89ABCDEFU && readU64 == 0x0123456789ABCDEFULL, "NetReader round-trips fixed-width primitives");

		NetProtocol::NetReader shortReader(primitiveBytes.data(), 3);
		uint32_t failedValue = 0;
		Check(!shortReader.ReadU32(failedValue) && !shortReader.Ok(), "NetReader rejects truncated fixed-width reads");
		NetProtocol::NetReader trailingReader(primitiveBytes.data(), 3);
		uint16_t trailingValue = 0;
		trailingReader.ReadU16(trailingValue);
		Check(!trailingReader.ExpectEnd() && trailingReader.Remaining() == 1, "NetReader ExpectEnd detects trailing bytes");

		const std::string overlong("\xC0\xAF", 2);
		const std::string surrogate("\xED\xA0\x80", 3);
		const std::string tooHigh("\xF4\x90\x80\x80", 4);
		Check(!NetProtocol::IsValidUtf8(overlong) && !NetProtocol::IsValidUtf8(surrogate) && !NetProtocol::IsValidUtf8(tooHigh) && NetProtocol::IsValidUtf8("Loopback"), "UTF-8 validation rejects overlong, surrogate and out-of-range sequences");

		const std::string controlInput = std::string("a") + '\x01' + "b" + '\x7F' + "c" + "\xC2\x80" + "d";
		std::string stripped;
		Check(NetProtocol::StripControlCharacters(controlInput, stripped) && stripped == "abcd", "StripControlCharacters removes C0, DEL and C1 controls");

		std::string longName;
		for (int index = 0; index < 9; ++index) {
			longName += "\xE2\x82\xAC";
		}
		std::string normalizedName;
		Check(NetProtocol::NormalizePlayerName(longName, normalizedName) && normalizedName.size() == NetProtocol::c_MaxPlayerNameBytes, "NormalizePlayerName truncates on a UTF-8 code point boundary to 24 bytes");
		std::string whitespaceName = "sentinel";
		Check(!NetProtocol::NormalizePlayerName("   ", whitespaceName) && whitespaceName.empty() && !NetProtocol::NormalizePlayerName("\t\n", whitespaceName) && NetProtocol::NormalizePlayerName("Host", whitespaceName) && whitespaceName == "Host", "NormalizePlayerName rejects empty/whitespace-only names and preserves valid names");

		NetProtocol::NetWriter cappedWriter;
		Check(!cappedWriter.WriteString(std::string(25, 'A'), NetProtocol::c_MaxPlayerNameBytes), "NetWriter rejects player names over 24 UTF-8 bytes");
		NetProtocol::NetWriter invalidWriter;
		Check(!invalidWriter.WriteString(std::string("\xFF", 1), NetProtocol::c_MaxPlayerNameBytes), "NetWriter rejects invalid UTF-8 strings");
		NetProtocol::NetWriter chatWriter;
		Check(chatWriter.WriteString(std::string(240, 'c'), NetProtocol::c_MaxChatBytes) && !chatWriter.WriteString(std::string(241, 'c'), NetProtocol::c_MaxChatBytes), "chat string cap of 240 UTF-8 bytes is enforced");

		NetProtocol::NetWriter stringWriter;
		const bool stringWriteOk = stringWriter.WriteString("Loopback", NetProtocol::c_MaxPlayerNameBytes);
		std::string readStringValue;
		NetProtocol::NetReader stringReader(stringWriter.GetData().data(), stringWriter.GetSize());
		Check(stringWriteOk && stringReader.ReadString(readStringValue, NetProtocol::c_MaxPlayerNameBytes) && readStringValue == "Loopback" && stringReader.ExpectEnd(), "str16 string round-trip preserves UTF-8 text");

		const std::vector<uint8_t> samplePayload = {1, 2, 3};
		std::vector<uint8_t> frame;
		const bool frameOk = NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::Ping), samplePayload.data(), samplePayload.size(), frame);
		uint16_t decodedType = 0;
		uint32_t decodedLength = 0;
		Check(frameOk && frame.size() == 9 && frame[0] == 3 && frame[1] == 0 && frame[2] == 0 && frame[3] == 0 && frame[4] == 0x01 && frame[5] == 0x02 && NetProtocol::DecodeFrameHeader(frame.data(), frame.size(), decodedType, decodedLength) && decodedType == static_cast<uint16_t>(NetProtocol::MessageType::Ping) && decodedLength == 3, "control frame header encodes payload length LE then type LE");

		const std::vector<uint8_t> oversizedPayload(NetProtocol::c_MaxMessagePayloadBytes + 1, 0);
		std::vector<uint8_t> unusedFrame;
		Check(!NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::Ping), oversizedPayload.data(), oversizedPayload.size(), unusedFrame), "EncodeFrame rejects payloads over 64 KiB");
		const uint8_t oversizeHeader[NetProtocol::c_FrameHeaderBytes] = {0x01, 0x00, 0x01, 0x00, 0x01, 0x02};
		Check(!NetProtocol::DecodeFrameHeader(oversizeHeader, sizeof(oversizeHeader), decodedType, decodedLength), "DecodeFrameHeader rejects frame payload over 64 KiB");
		Check(!NetProtocol::DecodeFrameHeader(frame.data(), 5, decodedType, decodedLength), "DecodeFrameHeader rejects truncated headers");
		Check(!NetProtocol::IsKnownMessageType(0x7777) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest)), "unknown control message IDs are rejected");

		NetProtocol::HandshakeRequest request = MakeRequest();
		std::vector<uint8_t> requestPayload;
		NetProtocol::HandshakeRequest decodedRequest;
		const bool requestRoundTrip = NetProtocol::EncodeHandshakeRequestPayload(request, requestPayload) && NetProtocol::DecodeHandshakeRequestPayload(Bytes(requestPayload), decodedRequest) && decodedRequest.GameVersion == request.GameVersion && decodedRequest.ActivityName == request.ActivityName && decodedRequest.ScenarioName == request.ScenarioName && decodedRequest.PlayerName == request.PlayerName && decodedRequest.ModManifestDigest == request.ModManifestDigest && decodedRequest.ClientNonce == request.ClientNonce && request.ModManifestDigest == NetProtocol::ModManifestDigest{};
		Check(requestRoundTrip, "HandshakeRequest round-trips with the 32-byte zero digest placeholder");

		std::vector<uint8_t> truncatedRequest = requestPayload;
		if (!truncatedRequest.empty()) {
			truncatedRequest.pop_back();
		}
		NetProtocol::HandshakeRequest ignoredRequest;
		Check(!requestPayload.empty() && !NetProtocol::DecodeHandshakeRequestPayload(Bytes(truncatedRequest), ignoredRequest), "HandshakeRequest decode rejects truncated payloads");
		std::vector<uint8_t> trailingRequest = requestPayload;
		trailingRequest.push_back(0);
		Check(!NetProtocol::DecodeHandshakeRequestPayload(Bytes(trailingRequest), ignoredRequest), "HandshakeRequest decode rejects trailing bytes");

		NetProtocol::NetWriter badNameWriter;
		badNameWriter.WriteU32(NetProtocol::c_ProtocolMagic);
		badNameWriter.WriteU16(NetProtocol::c_ProtocolVersion);
		badNameWriter.WriteString(c_VersionString, NetProtocol::c_MaxGameVersionBytes);
		badNameWriter.WriteString("NetTest", NetProtocol::c_MaxActivityNameBytes);
		badNameWriter.WriteString("NetTestArena", NetProtocol::c_MaxScenarioNameBytes);
		badNameWriter.WriteU16(2);
		const uint8_t badNameBytes[2] = {0xFF, 0xFE};
		badNameWriter.WriteBytes(badNameBytes, 2);
		NetProtocol::ModManifestDigest zeroDigest{};
		badNameWriter.WriteDigest(zeroDigest);
		badNameWriter.WriteU64(0);
		Check(!NetProtocol::DecodeHandshakeRequestPayload(Bytes(badNameWriter.GetData()), ignoredRequest), "HandshakeRequest decode rejects invalid UTF-8 player names");

		NetProtocol::HandshakeResponse response;
		response.AssignedSlot = 15;
		response.SessionToken = 0x12345678U;
		response.UdpPort = NetProtocol::c_DefaultPort;
		response.HostNonce = 0xAAAABBBBCCCCDDDDULL;
		std::vector<uint8_t> responsePayload;
		NetProtocol::HandshakeResponse decodedResponse;
		const bool responseRoundTrip = NetProtocol::EncodeHandshakeResponsePayload(response, responsePayload) && NetProtocol::DecodeHandshakeResponsePayload(Bytes(responsePayload), decodedResponse) && decodedResponse.AssignedSlot == 15 && decodedResponse.SessionToken == response.SessionToken && decodedResponse.UdpPort == response.UdpPort && decodedResponse.HostNonce == response.HostNonce;
		Check(responseRoundTrip, "HandshakeResponse round-trips slot, token, UDP port and host nonce");

		std::vector<uint8_t> badSlot = responsePayload;
		badSlot[6] = 16;
		Check(!NetProtocol::DecodeHandshakeResponsePayload(Bytes(badSlot), decodedResponse), "HandshakeResponse decode rejects slot >= 16");
		std::vector<uint8_t> zeroToken = responsePayload;
		for (size_t index = 8; index < 12; ++index) {
			zeroToken[index] = 0;
		}
		Check(!NetProtocol::DecodeHandshakeResponsePayload(Bytes(zeroToken), decodedResponse), "HandshakeResponse decode rejects zero session token");
		std::vector<uint8_t> zeroPort = responsePayload;
		zeroPort[12] = 0;
		zeroPort[13] = 0;
		Check(!NetProtocol::DecodeHandshakeResponsePayload(Bytes(zeroPort), decodedResponse), "HandshakeResponse decode rejects zero UDP port");
		std::vector<uint8_t> badVersion = responsePayload;
		const uint16_t wrongProtocolVersion = static_cast<uint16_t>(NetProtocol::c_ProtocolVersion + 1);
		badVersion[4] = static_cast<uint8_t>(wrongProtocolVersion & 0xFFU);
		badVersion[5] = static_cast<uint8_t>((wrongProtocolVersion >> 8) & 0xFFU);
		Check(!NetProtocol::DecodeHandshakeResponsePayload(Bytes(badVersion), decodedResponse), "HandshakeResponse decode rejects wrong protocol version");
		std::vector<uint8_t> badResponseMagic = responsePayload;
		badResponseMagic[0] = 0;
		Check(!NetProtocol::DecodeHandshakeResponsePayload(Bytes(badResponseMagic), decodedResponse), "HandshakeResponse decode rejects bad magic");
		NetProtocol::HandshakeResponse badEncodeResponse = response;
		badEncodeResponse.Magic = 0x12345678U;
		std::vector<uint8_t> unusedResponsePayload;
		Check(!NetProtocol::EncodeHandshakeResponsePayload(badEncodeResponse, unusedResponsePayload), "HandshakeResponse encode rejects bad magic");

		bool allRejectReasonsRoundTrip = true;
		std::vector<uint8_t> rejectPayload;
		for (uint8_t value = 0; value < static_cast<uint8_t>(NetProtocol::HandshakeRejectReason::Count); ++value) {
			NetProtocol::HandshakeReject reject;
			reject.Reason = static_cast<NetProtocol::HandshakeRejectReason>(value);
			reject.Detail = std::string("reject-") + std::to_string(value);
			NetProtocol::HandshakeReject decodedReject;
			if (!NetProtocol::EncodeHandshakeRejectPayload(reject, rejectPayload) || !NetProtocol::DecodeHandshakeRejectPayload(Bytes(rejectPayload), decodedReject) || decodedReject.Reason != reject.Reason || decodedReject.Detail != reject.Detail) {
				allRejectReasonsRoundTrip = false;
			}
			const char* reasonName = NetProtocol::HandshakeRejectReasonName(reject.Reason);
			if (reasonName == nullptr || reasonName[0] == '\0' || std::string(reasonName) == "Unknown") {
				allRejectReasonsRoundTrip = false;
			}
		}
		Check(allRejectReasonsRoundTrip, "HandshakeReject round-trips every typed reason with names");
		std::vector<uint8_t> badReason = rejectPayload;
		badReason[6] = 0xFF;
		NetProtocol::HandshakeReject ignoredReject;
		Check(!NetProtocol::DecodeHandshakeRejectPayload(Bytes(badReason), ignoredReject), "HandshakeReject decode rejects unknown reason values");
		std::vector<uint8_t> badRejectMagic = rejectPayload;
		badRejectMagic[0] = 0;
		Check(!NetProtocol::DecodeHandshakeRejectPayload(Bytes(badRejectMagic), ignoredReject), "HandshakeReject decode rejects bad magic");

		NetProtocol::PingMessage ping;
		ping.Sequence = 7;
		ping.SentTimestampUs = 123456789ULL;
		std::vector<uint8_t> pingPayload;
		NetProtocol::PingMessage decodedPing;
		const bool pingRoundTrip = NetProtocol::EncodePingPayload(ping, pingPayload) && NetProtocol::DecodePingPayload(Bytes(pingPayload), decodedPing) && decodedPing.Sequence == 7 && decodedPing.SentTimestampUs == 123456789ULL;
		const std::vector<uint8_t> truncatedPing(pingPayload.begin(), pingPayload.end() - 1);
		Check(pingRoundTrip && !NetProtocol::DecodePingPayload(Bytes(truncatedPing), decodedPing), "Ping payload round-trips and rejects truncation");

		NetProtocol::PongMessage pong;
		pong.Sequence = 8;
		pong.EchoedTimestampUs = 987654321ULL;
		std::vector<uint8_t> pongPayload;
		NetProtocol::PongMessage decodedPong;
		Check(NetProtocol::EncodePongPayload(pong, pongPayload) && NetProtocol::DecodePongPayload(Bytes(pongPayload), decodedPong) && decodedPong.Sequence == 8 && decodedPong.EchoedTimestampUs == 987654321ULL, "Pong payload round-trips");

		NetProtocol::DisconnectMessage disconnect;
		disconnect.Reason = 1;
		disconnect.Detail = "bye";
		std::vector<uint8_t> disconnectPayload;
		NetProtocol::DisconnectMessage decodedDisconnect;
		Check(NetProtocol::EncodeDisconnectPayload(disconnect, disconnectPayload) && NetProtocol::DecodeDisconnectPayload(Bytes(disconnectPayload), decodedDisconnect) && decodedDisconnect.Reason == 1 && decodedDisconnect.Detail == "bye", "Disconnect payload round-trips");

		const auto basePolicy = MakePolicy();
		const auto baseRequest = MakeRequest();
		NetProtocol::HandshakeRejectReason outReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		bool admissionOk = NetProtocol::ValidateHandshakeRequest(baseRequest, basePolicy, outReason);
		auto expectReject = [](const NetProtocol::HandshakeRequest& candidateRequest, const NetProtocol::AdmissionPolicy& candidatePolicy, NetProtocol::HandshakeRejectReason expected) {
			NetProtocol::HandshakeRejectReason result = NetProtocol::HandshakeRejectReason::ProtocolError;
			return !NetProtocol::ValidateHandshakeRequest(candidateRequest, candidatePolicy, result) && result == expected;
		};
		{
			auto candidate = baseRequest;
			candidate.ProtocolVersion = static_cast<uint16_t>(NetProtocol::c_ProtocolVersion + 1);
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::VersionMismatch);
		}
		{
			auto candidate = baseRequest;
			candidate.Magic = 0x12345678U;
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::VersionMismatch);
		}
		{
			auto candidate = baseRequest;
			candidate.GameVersion = "0.0.1";
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::GameVersionMismatch);
		}
		{
			auto candidate = baseRequest;
			candidate.ActivityName = "OtherActivity";
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::ActivityMismatch);
		}
		{
			auto candidate = baseRequest;
			candidate.ScenarioName = "OtherScenario";
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::ScenarioMismatch);
		}
		{
			auto candidate = baseRequest;
			candidate.ModManifestDigest[0] = 1;
			admissionOk = admissionOk && expectReject(candidate, basePolicy, NetProtocol::HandshakeRejectReason::ModMismatch);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.CurrentPlayerCount = candidatePolicy.MaxPlayers;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::Full);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.PasswordRequired = true;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::PasswordRequired);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.ForcedReject = NetProtocol::HandshakeRejectReason::AuthFailed;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::AuthFailed);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.ForcedReject = NetProtocol::HandshakeRejectReason::ProtocolError;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::ProtocolError);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.ForcedReject = NetProtocol::HandshakeRejectReason::Timeout;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::Timeout);
		}
		{
			auto candidatePolicy = basePolicy;
			candidatePolicy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
			admissionOk = admissionOk && expectReject(baseRequest, candidatePolicy, NetProtocol::HandshakeRejectReason::ShuttingDown);
		}
		Check(admissionOk, "ValidateHandshakeRequest accepts valid identity and returns every typed reject reason");

		NetProtocol::TokenBucketRateLimiter limiter(4, 4);
		bool rateLimiterOk = limiter.Consume(0, 1) && limiter.Consume(0, 1) && limiter.Consume(0, 1) && limiter.Consume(0, 1) && !limiter.Consume(0, 1);
		rateLimiterOk = rateLimiterOk && limiter.Consume(1000001ULL, 1) && limiter.Consume(1000001ULL, 1) && limiter.Consume(1000001ULL, 1) && limiter.Consume(1000001ULL, 1) && !limiter.Consume(1000001ULL, 1);
		rateLimiterOk = rateLimiterOk && !limiter.Consume(1000001ULL, 5);
		NetProtocol::TokenBucketRateLimiter boundedLimiter(8, 4);
		const uint64_t hugeTime = std::numeric_limits<uint64_t>::max() / 2ULL;
		bool hugeOk = boundedLimiter.Consume(0, 1) && boundedLimiter.Consume(hugeTime, 1);
		int consumedAfterHuge = 0;
		for (int index = 0; index < 20; ++index) {
			if (boundedLimiter.Consume(hugeTime, 1)) {
				consumedAfterHuge++;
			}
		}
		Check(rateLimiterOk && hugeOk && consumedAfterHuge == 7, "TokenBucketRateLimiter enforces integer tokens, refill, cost and overflow bounds");

		NetProtocol::TokenBucketRateLimiter resetLimiter(4, 4);
		bool resetOk = resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && !resetLimiter.Consume(0, 1);
		resetLimiter.Reset();
		resetOk = resetOk && resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && resetLimiter.Consume(0, 1) && !resetLimiter.Consume(0, 1) && resetLimiter.Consume(1000001ULL, 1);
		Check(resetOk, "TokenBucketRateLimiter Reset restores full burst and preserves the configured refill rate");

		NetProtocol::TokenBucketRateLimiter pollLimiter(4, 4);
		bool pollOk = pollLimiter.Consume(0, 1) && pollLimiter.Consume(0, 1) && pollLimiter.Consume(0, 1) && pollLimiter.Consume(0, 1) && !pollLimiter.Consume(0, 1);
		int pollSuccesses = 0;
		bool pollExact = true;
		for (int step = 1; step <= 10; ++step) {
			const bool consumed = pollLimiter.Consume(static_cast<uint64_t>(step) * 100000ULL, 1);
			if (consumed) {
				pollSuccesses++;
			}
			const bool expectSuccess = (step == 3 || step == 5 || step == 8 || step == 10);
			if (consumed != expectSuccess) {
				pollExact = false;
			}
		}
		Check(pollOk && pollExact && pollSuccesses == 4, "sub-second 100 ms polling accumulates fractional tokens without starvation");

		NetProtocol::TokenBucketRateLimiter highFrequencyLimiter(4, 4);
		bool highFrequencyOk = highFrequencyLimiter.Consume(0, 1) && highFrequencyLimiter.Consume(0, 1) && highFrequencyLimiter.Consume(0, 1) && highFrequencyLimiter.Consume(0, 1) && !highFrequencyLimiter.Consume(0, 1);
		int highFrequencySuccesses = 0;
		for (int step = 1; step <= 60; ++step) {
			if (highFrequencyLimiter.Consume(static_cast<uint64_t>(step) * 16667ULL, 1)) {
				highFrequencySuccesses++;
			}
		}
		Check(highFrequencyOk && highFrequencySuccesses == 4, "60 Hz-style 16667 us polling sustains ~4 tokens/second refill");

		NetProtocol::SessionState sessionState = NetProtocol::SessionState::Idle;
		const bool sessionOk = NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::WaitingForConfig) && !NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::Ready) && NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::ConfigAck) && NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::Ready) && NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::Started) && !NetProtocol::AdvanceSessionState(sessionState, NetProtocol::SessionState::Idle);
		Check(sessionOk && NetProtocol::SessionStateName(NetProtocol::SessionState::Started)[0] != '\0', "session state machine enforces Idle->WaitingForConfig->ConfigAck->Ready->Started");

		const uint8_t udpPayload[3] = {9, 8, 7};
		std::vector<uint8_t> udpPacket;
		NetProtocol::UdpHeader udpHeader;
		const uint8_t* decodedUdpPayload = nullptr;
		size_t decodedUdpPayloadSize = 0;
		const bool udpOk = NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), 0xDEADBEEFU, udpPayload, sizeof(udpPayload), udpPacket) && udpPacket.size() == NetProtocol::c_UdpHeaderBytes + 3 && NetProtocol::DecodeUdpPacket(Bytes(udpPacket), udpHeader, decodedUdpPayload, decodedUdpPayloadSize) && udpHeader.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket) && udpHeader.SessionToken == 0xDEADBEEFU && decodedUdpPayloadSize == 3 && decodedUdpPayload[0] == 9 && decodedUdpPayload[2] == 7;
		Check(udpOk, "UDP packet encodes magic/version/type/token and payload");

		const std::vector<uint8_t> maxUdpPayload(NetProtocol::c_MaxUdpPayloadBytes, 0x5A);
		const std::vector<uint8_t> oversizedUdpPayload(NetProtocol::c_MaxUdpPayloadBytes + 1, 0x5A);
		std::vector<uint8_t> maxUdpPacket;
		std::vector<uint8_t> unusedUdpPacket;
		Check(NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), 1, maxUdpPayload.data(), maxUdpPayload.size(), maxUdpPacket) && maxUdpPacket.size() == NetProtocol::c_MaxUdpPacketBytes && !NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), 1, oversizedUdpPayload.data(), oversizedUdpPayload.size(), unusedUdpPacket), "UDP payload cap of 1200 bytes (1212-byte packet) is enforced");

		Check(!NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(udpPacket.data(), NetProtocol::c_UdpHeaderBytes - 1), udpHeader, decodedUdpPayload, decodedUdpPayloadSize), "UDP decode rejects truncated headers");
		std::vector<uint8_t> badUdpMagic = udpPacket;
		badUdpMagic[0] = 0;
		Check(!NetProtocol::DecodeUdpPacket(Bytes(badUdpMagic), udpHeader, decodedUdpPayload, decodedUdpPayloadSize), "UDP decode rejects bad magic");
		std::vector<uint8_t> badUdpVersion = udpPacket;
		const uint16_t wrongUdpVersion = static_cast<uint16_t>(NetProtocol::c_ProtocolVersion + 1);
		badUdpVersion[4] = static_cast<uint8_t>(wrongUdpVersion & 0xFFU);
		badUdpVersion[5] = static_cast<uint8_t>((wrongUdpVersion >> 8) & 0xFFU);
		Check(!NetProtocol::DecodeUdpPacket(Bytes(badUdpVersion), udpHeader, decodedUdpPayload, decodedUdpPayloadSize), "UDP decode rejects wrong protocol version");
		Check(NetProtocol::IsKnownUdpMessageType(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket)) && !NetProtocol::IsKnownUdpMessageType(0x7777), "unknown UDP message types are rejected");
	}

	void TestSockets() {
		NetAddress parsed;
		bool parseOk = NetAddress::ParseHostPort("127.0.0.1:47600", 0, parsed) && parsed.Port == 47600 && parsed.IsLoopback() && parsed == NetAddress::FromLoopback(47600);
		parseOk = parseOk && NetAddress::ParseHostPort("127.0.0.1", 47600, parsed) && parsed.Port == 47600;
		parseOk = parseOk && !NetAddress::ParseHostPort("999.0.0.1:1", 0, parsed) && !NetAddress::ParseHostPort("[::1]:47600", 0, parsed) && !NetAddress::ParseHostPort("127.0.0.1:70000", 0, parsed) && !NetAddress::ParseHostPort("127.0.0.1:0", 0, parsed);
		Check(parseOk, "IPv4 direct IP:port parsing accepts dotted-quad and rejects IPv6/out-of-range");

		NetSocket listener;
		const bool listenOk = listener.Listen(0, true);
		const uint16_t tcpPort = listener.GetLocalPort();
		Check(listenOk && tcpPort != 0, "TCP listener binds an ephemeral IPv4 port");
		if (listenOk && tcpPort != 0) {
			NetSocket client;
			const bool connectOk = client.Connect(NetAddress::FromLoopback(tcpPort), 1000);
			std::unique_ptr<NetSocket> accepted;
			WaitFor(
			    [&]() {
				    accepted = listener.Accept();
				    return accepted != nullptr;
			    },
			    1000);
			Check(connectOk && accepted != nullptr, "TCP non-blocking loopback connect/accept succeeds");
			if (connectOk && accepted) {
				const uint8_t outBytes[5] = {'h', 'e', 'l', 'l', 'o'};
				const bool sendOk = RawSendAll(client, outBytes, sizeof(outBytes));
				uint8_t received[16] = {};
				size_t receivedCount = 0;
				const bool receiveOk = WaitFor(
				                           [&]() {
					                           const NetSocket::IoStatus status = accepted->Receive(received, sizeof(received), receivedCount);
					                           return status == NetSocket::IoStatus::Ok;
				                           },
				                           1000) &&
				                       receivedCount == 5 && std::string(reinterpret_cast<const char*>(received), receivedCount) == "hello";
				Check(sendOk && receiveOk, "TCP loopback send/recv carries bytes");

				size_t wouldBlockCount = 0;
				const NetSocket::IoStatus emptyStatus = accepted->Receive(received, sizeof(received), wouldBlockCount);
				Check(emptyStatus == NetSocket::IoStatus::WouldBlock && wouldBlockCount == 0, "TCP non-blocking receive reports WouldBlock when empty");

				const uint8_t reply[4] = {'b', 'a', 'c', 'k'};
				const bool replySendOk = RawSendAll(*accepted, reply, sizeof(reply));
				uint8_t replyBuffer[16] = {};
				size_t replyCount = 0;
				const bool replyReceiveOk = WaitFor(
				                                [&]() {
					                                const NetSocket::IoStatus status = client.Receive(replyBuffer, sizeof(replyBuffer), replyCount);
					                                return status == NetSocket::IoStatus::Ok;
				                                },
				                                1000) &&
				                            replyCount == 4 && replyBuffer[0] == 'b';
				Check(replySendOk && replyReceiveOk, "TCP loopback bidirectional send/recv works");
			}
		}

		// Prefer OS-assigned ephemeral TCP ports, but retry because Windows excluded port ranges
		// (netsh int ipv4 show excludedportrange protocol=udp) can reject the matching UDP bind
		// with WSAEACCES even though the port is free. Fall back to fixed unprivileged ports
		// near the protocol default when every ephemeral candidate is rejected.
		NetSocket tcpShared;
		NetSocket udpShared;
		uint16_t sharedPort = 0;
		std::string lastSharedBindError;
		const auto tryBindSharedPort = [&](uint16_t tcpListenPort) {
			NetSocket tcpCandidate;
			if (!tcpCandidate.Listen(tcpListenPort, true)) {
				lastSharedBindError = NetSocket::GetLastErrorString();
				return false;
			}
			const uint16_t candidatePort = tcpCandidate.GetLocalPort();
			if (candidatePort == 0) {
				lastSharedBindError = "TCP listener returned ephemeral port 0";
				return false;
			}
			NetSocket udpCandidate;
			if (!udpCandidate.BindUdp(candidatePort, true, false)) {
				lastSharedBindError = NetSocket::GetLastErrorString();
				return false;
			}
			tcpShared = std::move(tcpCandidate);
			udpShared = std::move(udpCandidate);
			sharedPort = candidatePort;
			return true;
		};
		bool sharedPortBound = false;
		for (int attempt = 0; attempt < 16 && !sharedPortBound; ++attempt) {
			sharedPortBound = tryBindSharedPort(0);
		}
		static constexpr uint16_t c_FallbackSharedPorts[] = {47600, 47601, 47602, 47610, 47611, 47612, 47620, 47621, 47622};
		for (const uint16_t fallbackPort: c_FallbackSharedPorts) {
			if (sharedPortBound) {
				break;
			}
			sharedPortBound = tryBindSharedPort(fallbackPort);
		}
		if (!sharedPortBound) {
			std::cerr << "[netselftest] shared TCP/UDP port bind attempts failed; last socket error: " << lastSharedBindError << "\n";
		}
		Check(sharedPortBound && sharedPort != 0 && tcpShared.GetLocalPort() == sharedPort && udpShared.GetLocalPort() == sharedPort, "TCP listener and UDP socket share the same numeric ephemeral port");

		NetSocket udpA;
		NetSocket udpB;
		const bool bindA = udpA.BindUdp(0, true, false);
		const bool bindB = udpB.BindUdp(0, true, false);
		const uint16_t portA = udpA.GetLocalPort();
		const uint16_t portB = udpB.GetLocalPort();
		const bool broadcastOk = udpB.SetBroadcast(true);
		Check(bindA && bindB && portA != 0 && portB != 0 && broadcastOk, "UDP sockets bind ephemeral ports and set SO_BROADCAST");
		if (bindA && bindB && portA != 0 && portB != 0) {
			const uint8_t datagram[4] = {1, 2, 3, 4};
			const bool udpSendOk = RawSendTo(udpB, NetAddress::FromLoopback(portA), datagram, sizeof(datagram));
			uint8_t recvBuffer[16] = {};
			NetAddress source;
			size_t recvCount = 0;
			const bool udpRecvOk = WaitFor(
			    [&]() {
				    const NetSocket::IoStatus status = udpA.ReceiveFrom(recvBuffer, sizeof(recvBuffer), source, recvCount);
				    return status == NetSocket::IoStatus::Ok;
			    },
			    1000);
			Check(udpSendOk && udpRecvOk && recvCount == 4 && source.Port == portB && recvBuffer[3] == 4, "UDP loopback sendto/recvfrom carries a datagram and source address");
		}
	}

	void TestHandshakeAccept() {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		const uint8_t slot = 3;
		const uint32_t token = 0xA1B2C3D4U;
		const uint64_t hostNonce = 0x0102030405060708ULL;
		const bool established = EstablishConnectionPair(client, host, MakePolicy(), MakeRequest(), slot, token, NetProtocol::c_DefaultPort, hostNonce);
		Check(established, "loopback handshake accepted (both sides Established)");
		if (!established) {
			return;
		}
		const bool fieldsOk = client->GetAssignedSlot() == slot && host->GetAssignedSlot() == slot && client->GetSessionToken() == token && host->GetSessionToken() == token && client->GetUdpPort() == NetProtocol::c_DefaultPort && host->GetUdpPort() == NetProtocol::c_DefaultPort && client->GetHostNonce() == hostNonce && host->GetHostNonce() == hostNonce && !client->HasReject() && !host->HasReject();
		Check(fieldsOk, "handshake response binds slot, session token, UDP port and host nonce");

		client->RequestDisconnect(0, "done");
		const bool clientClosed = client->GetState() == NetConnection::State::Closed || client->GetState() == NetConnection::State::Closing;
		const bool hostClosed = WaitFor(
		    [&]() {
			    host->Update();
			    return host->GetState() == NetConnection::State::Closed;
		    },
		    500);
		Check(clientClosed && hostClosed, "clean disconnect closes connection and peer observes it");
		Check(host->GetPendingSendBytes() == 0 && client->GetPendingSendBytes() == 0, "disconnect clears pending send bytes");
	}

	bool RunRejectCase(const NetProtocol::AdmissionPolicy& policy, const NetProtocol::HandshakeRequest& request, NetProtocol::HandshakeRejectReason expected) {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!CreateConnectionPair(client, host)) {
			return false;
		}
		host->ConfigureHostHandshake(policy, 0, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
		if (!client->SendHandshakeRequest(request)) {
			return false;
		}
		const bool rejected = WaitFor(
		    [&]() {
			    host->Update();
			    client->Update();
			    return client->GetState() == NetConnection::State::Rejected && host->GetState() == NetConnection::State::Rejected;
		    },
		    1000);
		return rejected && client->HasReject() && client->GetRejectReason() == expected && host->HasReject() && host->GetRejectReason() == expected;
	}

	void TestHandshakeRejectReasons() {
		const auto basePolicy = MakePolicy();
		const auto baseRequest = MakeRequest();
		bool allOk = true;
		{
			auto request = baseRequest;
			request.ProtocolVersion = static_cast<uint16_t>(NetProtocol::c_ProtocolVersion + 1);
			allOk = allOk && RunRejectCase(basePolicy, request, NetProtocol::HandshakeRejectReason::VersionMismatch);
		}
		{
			auto request = baseRequest;
			request.GameVersion = "0.0.1";
			allOk = allOk && RunRejectCase(basePolicy, request, NetProtocol::HandshakeRejectReason::GameVersionMismatch);
		}
		{
			auto request = baseRequest;
			request.ActivityName = "OtherActivity";
			allOk = allOk && RunRejectCase(basePolicy, request, NetProtocol::HandshakeRejectReason::ActivityMismatch);
		}
		{
			auto request = baseRequest;
			request.ScenarioName = "OtherScenario";
			allOk = allOk && RunRejectCase(basePolicy, request, NetProtocol::HandshakeRejectReason::ScenarioMismatch);
		}
		{
			auto request = baseRequest;
			request.ModManifestDigest[0] = 1;
			allOk = allOk && RunRejectCase(basePolicy, request, NetProtocol::HandshakeRejectReason::ModMismatch);
		}
		{
			auto policy = basePolicy;
			policy.CurrentPlayerCount = policy.MaxPlayers;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::Full);
		}
		{
			auto policy = basePolicy;
			policy.PasswordRequired = true;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::PasswordRequired);
		}
		{
			auto policy = basePolicy;
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::AuthFailed;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::AuthFailed);
		}
		{
			auto policy = basePolicy;
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::ProtocolError;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::ProtocolError);
		}
		{
			auto policy = basePolicy;
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::Timeout;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::Timeout);
		}
		{
			auto policy = basePolicy;
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
			allOk = allOk && RunRejectCase(policy, baseRequest, NetProtocol::HandshakeRejectReason::ShuttingDown);
		}
		Check(allOk, "loopback handshake returns every typed reject reason (11 cases)");
	}

	void TestDuplicateHandshake() {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
			Check(false, "duplicate handshake after Established is rejected as ProtocolError");
			return;
		}
		std::vector<uint8_t> payload;
		const bool encoded = NetProtocol::EncodeHandshakeRequestPayload(MakeRequest(), payload);
		const bool sent = encoded && client->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), payload);
		const bool rejected = sent && WaitFor(
		                                  [&]() {
			                                  host->Update();
			                                  client->Update();
			                                  return host->GetState() == NetConnection::State::ProtocolError && client->GetState() == NetConnection::State::Rejected;
		                                  },
		                                  1000);
		Check(rejected && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::ProtocolError && client->GetRejectReason() == NetProtocol::HandshakeRejectReason::ProtocolError, "duplicate handshake after Established is rejected as ProtocolError");
	}

	void TestRawFraming() {
		{
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			if (!CreateRawHostPair(rawClient, host, MakePolicy())) {
				Check(false, "fragmented TCP handshake frame reassembled across reads");
				Check(false, "host sends a valid HandshakeResponse frame");
				Check(false, "coalesced Ping frames in one TCP read are processed in order");
				return;
			}
			std::vector<uint8_t> frame;
			const bool frameBuilt = BuildHandshakeFrame(MakeRequest(), frame) && frame.size() > 12;
			bool fragmentedOk = frameBuilt && RawSendAll(*rawClient, frame.data(), 2);
			host->Update();
			fragmentedOk = fragmentedOk && host->GetState() == NetConnection::State::Handshaking;
			fragmentedOk = fragmentedOk && RawSendAll(*rawClient, frame.data() + 2, 4);
			host->Update();
			fragmentedOk = fragmentedOk && host->GetState() == NetConnection::State::Handshaking;
			fragmentedOk = fragmentedOk && RawSendAll(*rawClient, frame.data() + 6, frame.size() - 6);
			const bool established = fragmentedOk && WaitFor(
			                                             [&]() {
				                                             host->Update();
				                                             return host->GetState() == NetConnection::State::Established;
			                                             },
			                                             1000);
			Check(fragmentedOk && established, "fragmented TCP handshake frame reassembled across reads");

			std::vector<uint8_t> rawBuffer;
			uint16_t responseType = 0;
			std::vector<uint8_t> responsePayload;
			const bool gotResponse = RawReceiveFrame(*rawClient, rawBuffer, responseType, responsePayload, 1000);
			NetProtocol::HandshakeResponse decodedResponse;
			const bool responseOk = gotResponse && responseType == static_cast<uint16_t>(NetProtocol::MessageType::HandshakeResponse) && NetProtocol::DecodeHandshakeResponsePayload(Bytes(responsePayload), decodedResponse) && decodedResponse.AssignedSlot == 0 && decodedResponse.SessionToken == 0x55667788U;
			Check(responseOk, "host sends a valid HandshakeResponse frame");

			NetProtocol::PingMessage pingOne;
			pingOne.Sequence = 11;
			pingOne.SentTimestampUs = 1000;
			NetProtocol::PingMessage pingTwo;
			pingTwo.Sequence = 12;
			pingTwo.SentTimestampUs = 2000;
			std::vector<uint8_t> pingOnePayload;
			std::vector<uint8_t> pingTwoPayload;
			std::vector<uint8_t> pingOneFrame;
			std::vector<uint8_t> pingTwoFrame;
			std::vector<uint8_t> combined;
			const bool built = NetProtocol::EncodePingPayload(pingOne, pingOnePayload) && NetProtocol::EncodePingPayload(pingTwo, pingTwoPayload) && NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingOnePayload.data(), pingOnePayload.size(), pingOneFrame) && NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingTwoPayload.data(), pingTwoPayload.size(), pingTwoFrame);
			if (built) {
				combined.insert(combined.end(), pingOneFrame.begin(), pingOneFrame.end());
				combined.insert(combined.end(), pingTwoFrame.begin(), pingTwoFrame.end());
			}
			const bool coalescedSent = built && RawSendAll(*rawClient, combined.data(), combined.size());
			uint16_t pongTypeOne = 0;
			uint16_t pongTypeTwo = 0;
			std::vector<uint8_t> pongPayloadOne;
			std::vector<uint8_t> pongPayloadTwo;
			bool pongReceivedOne = false;
			bool pongReceivedTwo = false;
			const bool coalescedPumped = coalescedSent && WaitFor(
			                                                  [&]() {
				                                                  host->Update();
				                                                  if (!pongReceivedOne) {
					                                                  pongReceivedOne = RawReceiveFrame(*rawClient, rawBuffer, pongTypeOne, pongPayloadOne, 0);
				                                                  }
				                                                  if (pongReceivedOne && !pongReceivedTwo) {
					                                                  pongReceivedTwo = RawReceiveFrame(*rawClient, rawBuffer, pongTypeTwo, pongPayloadTwo, 0);
				                                                  }
				                                                  return pongReceivedTwo;
			                                                  },
			                                                  1000);
			NetProtocol::PongMessage pongOne;
			NetProtocol::PongMessage pongTwo;
			const bool coalescedOk = coalescedPumped && pongReceivedOne && pongReceivedTwo && pongTypeOne == static_cast<uint16_t>(NetProtocol::MessageType::Pong) && pongTypeTwo == static_cast<uint16_t>(NetProtocol::MessageType::Pong) && NetProtocol::DecodePongPayload(Bytes(pongPayloadOne), pongOne) && NetProtocol::DecodePongPayload(Bytes(pongPayloadTwo), pongTwo) && pongOne.Sequence == 11 && pongTwo.Sequence == 12;
			Check(coalescedOk, "coalesced Ping frames in one TCP read are processed in order");
		}

		{
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			bool ok = CreateRawHostPair(rawClient, host, MakePolicy());
			std::vector<uint8_t> frame;
			ok = ok && BuildHandshakeFrame(MakeRequest(), frame);
			ok = ok && RawSendAll(*rawClient, frame.data(), 5);
			if (ok) {
				host->Update();
			}
			const bool stillHandshaking = ok && host->GetState() == NetConnection::State::Handshaking;
			if (ok) {
				rawClient->Close();
			}
			const bool closed = ok && WaitFor(
			                              [&]() {
				                              host->Update();
				                              return host->GetState() == NetConnection::State::Closed;
			                              },
			                              500);
			Check(stillHandshaking && closed, "truncated TCP stream closes cleanly when peer closes");
		}

		{
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			const bool created = CreateRawHostPair(rawClient, host, MakePolicy());
			const uint8_t oversizeHeader[NetProtocol::c_FrameHeaderBytes] = {0x01, 0x00, 0x01, 0x00, 0x01, 0x02};
			const bool sent = created && RawSendAll(*rawClient, oversizeHeader, sizeof(oversizeHeader));
			const bool protocolError = sent && WaitFor(
			                                       [&]() {
				                                       host->Update();
				                                       return host->GetState() == NetConnection::State::ProtocolError;
			                                       },
			                                       500);
			Check(protocolError, "oversize frame header fails closed with ProtocolError");
		}

		{
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			const bool created = CreateRawHostPair(rawClient, host, MakePolicy());
			const std::vector<uint8_t> unknownPayload = {1, 2};
			std::vector<uint8_t> unknownFrame;
			const bool built = NetProtocol::EncodeFrame(0x7777, unknownPayload.data(), unknownPayload.size(), unknownFrame);
			const bool sent = created && built && RawSendAll(*rawClient, unknownFrame.data(), unknownFrame.size());
			const bool protocolError = sent && WaitFor(
			                                       [&]() {
				                                       host->Update();
				                                       return host->GetState() == NetConnection::State::ProtocolError;
			                                       },
			                                       500);
			Check(protocolError, "unknown message ID frame fails closed with ProtocolError");
		}

		{
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			const bool created = CreateRawHostPair(rawClient, host, MakePolicy());
			NetProtocol::NetWriter badNameWriter;
			badNameWriter.WriteU32(NetProtocol::c_ProtocolMagic);
			badNameWriter.WriteU16(NetProtocol::c_ProtocolVersion);
			badNameWriter.WriteString(c_VersionString, NetProtocol::c_MaxGameVersionBytes);
			badNameWriter.WriteString("NetTest", NetProtocol::c_MaxActivityNameBytes);
			badNameWriter.WriteString("NetTestArena", NetProtocol::c_MaxScenarioNameBytes);
			badNameWriter.WriteU16(2);
			const uint8_t badNameBytes[2] = {0xFF, 0xFE};
			badNameWriter.WriteBytes(badNameBytes, 2);
			NetProtocol::ModManifestDigest zeroDigest{};
			badNameWriter.WriteDigest(zeroDigest);
			badNameWriter.WriteU64(0);
			std::vector<uint8_t> badFrame;
			const bool built = NetProtocol::EncodeFrame(static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), badNameWriter.GetData().data(), badNameWriter.GetSize(), badFrame);
			const bool sent = created && built && RawSendAll(*rawClient, badFrame.data(), badFrame.size());
			const bool protocolError = sent && WaitFor(
			                                       [&]() {
				                                       host->Update();
				                                       return host->GetState() == NetConnection::State::ProtocolError;
			                                       },
			                                       500);
			Check(protocolError, "bad UTF-8 handshake request fails closed with ProtocolError");
		}
	}

	void TestRateLimitAndBackpressure() {
		{
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
				Check(false, "rate-limit flood transitions connection to RateLimited");
			} else {
				host->SetInboundRateLimit(4, 0);
				for (uint32_t sequence = 1; sequence <= 6; ++sequence) {
					client->SendPing(sequence);
				}
				client->Update();
				const bool rateLimited = WaitFor(
				    [&]() {
					    host->Update();
					    return host->GetState() == NetConnection::State::RateLimited;
				    },
				    1000);
				Check(rateLimited, "rate-limit flood transitions connection to RateLimited");
			}
		}
		{
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
				Check(false, "send queue backpressure rejects frames beyond 256 KiB bound");
			} else {
				const std::vector<uint8_t> largePayload(NetProtocol::c_MaxMessagePayloadBytes, 0x5A);
				const bool first = client->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Ping), largePayload);
				const bool second = client->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Ping), largePayload);
				const bool third = client->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Ping), largePayload);
				const bool fourth = client->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Ping), largePayload);
				const size_t expectedPending = 3 * (NetProtocol::c_FrameHeaderBytes + largePayload.size());
				Check(first && second && third && !fourth && client->GetPendingSendBytes() == expectedPending, "send queue backpressure rejects frames beyond 256 KiB bound");
			}
		}
		{
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
				Check(false, "inbound control queue byte bound rejects oversized queued match-control traffic");
			} else {
				const std::vector<uint8_t> payload(2000, 0x33);
				const uint16_t type = static_cast<uint16_t>(NetProtocol::MessageType::StartConfig);
				bool queuedAll = true;
				for (int index = 0; index < 40; ++index) {
					if (!client->SendControlMessage(type, payload)) {
						queuedAll = false;
						break;
					}
				}
				bool hostProtocolError = false;
				if (queuedAll) {
					for (int iteration = 0; iteration < 100 && !hostProtocolError; ++iteration) {
						client->Update();
						host->Update();
						hostProtocolError = host->GetState() == NetConnection::State::ProtocolError;
					}
				}
				Check(queuedAll && hostProtocolError, "inbound control queue byte bound rejects oversized queued match-control traffic");
			}
		}
		{
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
				Check(false, "inbound control queue message count bound rejects more than 64 queued messages");
			} else {
				const std::vector<uint8_t> payload(6, 0);
				const uint16_t type = static_cast<uint16_t>(NetProtocol::MessageType::TickWait);
				bool queuedAll = true;
				for (int index = 0; index < 65; ++index) {
					if (!client->SendControlMessage(type, payload)) {
						queuedAll = false;
						break;
					}
				}
				bool hostProtocolError = false;
				if (queuedAll) {
					for (int iteration = 0; iteration < 100 && !hostProtocolError; ++iteration) {
						client->Update();
						host->Update();
						hostProtocolError = host->GetState() == NetConnection::State::ProtocolError;
					}
				}
				Check(queuedAll && hostProtocolError, "inbound control queue message count bound rejects more than 64 queued messages");
			}
		}
	}

	void TestTimeoutAndRtt() {
		bool timeoutOk = false;
		NetSocket listener;
		if (listener.Listen(0, true)) {
			const uint16_t port = listener.GetLocalPort();
			auto idleClient = std::make_unique<NetConnection>();
			idleClient->SetHandshakeTimeoutMs(20);
			if (port != 0 && idleClient->Connect(NetAddress::FromLoopback(port), 1000)) {
				std::unique_ptr<NetSocket> accepted;
				WaitFor(
				    [&]() {
					    accepted = listener.Accept();
					    return accepted != nullptr;
				    },
				    1000);
				if (accepted) {
					timeoutOk = WaitFor(
					    [&]() {
						    idleClient->Update();
						    return idleClient->GetState() == NetConnection::State::TimedOut;
					    },
					    500);
				}
			}
		}
		Check(timeoutOk, "handshake timeout expires with bounded time and closes connection");

		bool heartbeatTimeoutOk = false;
		{
			std::unique_ptr<NetConnection> hbClient;
			std::unique_ptr<NetConnection> hbHost;
			if (EstablishConnectionPair(hbClient, hbHost, MakePolicy(), MakeRequest())) {
				hbClient->SetHeartbeatIntervalMs(0);
				hbClient->SetHeartbeatTimeoutMs(30);
				heartbeatTimeoutOk = WaitFor(
				    [&]() {
					    hbClient->Update();
					    return hbClient->GetState() == NetConnection::State::TimedOut;
				    },
				    500);
			}
		}
		Check(heartbeatTimeoutOk, "heartbeat timeout expires after inactivity and closes connection");

		bool connectRefusedOk = false;
		{
			NetSocket closedListener;
			if (closedListener.Listen(0, true)) {
				const uint16_t closedPort = closedListener.GetLocalPort();
				closedListener.Close();
				if (closedPort != 0) {
					auto refused = std::make_unique<NetConnection>();
					const auto startTime = std::chrono::steady_clock::now();
					const bool connected = refused->Connect(NetAddress::FromLoopback(closedPort), 200);
					const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
					connectRefusedOk = !connected && refused->GetState() == NetConnection::State::Closed && elapsedMs < 2000;
				}
			}
		}
		Check(connectRefusedOk, "connect to closed loopback port fails bounded with Closed state");

		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
			Check(false, "integer RTT/jitter probe updates bounded microsecond values");
			return;
		}
		const bool pingSent = client->SendPing(42);
		const bool gotSample = pingSent && WaitFor(
		                                       [&]() {
			                                       host->Update();
			                                       client->Update();
			                                       return client->HasRttSample();
		                                       },
		                                       1000);
		Check(gotSample && client->GetRttMicroseconds() <= 2000000U && client->GetJitterMicroseconds() <= 2000000U, "integer RTT/jitter probe updates bounded microsecond values");
	}

	void TestPingPongHardening() {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
			Check(false, "unsolicited Pong before Ping is ignored and does not poison RTT");
			Check(false, "Ping/Pong matching sequence and echoed timestamp updates bounded RTT");
			Check(false, "tampered Pong timestamp is ignored and does not poison RTT");
			Check(false, "multi-sample Ping/Pong EWMA stays bounded over consecutive rounds");
			return;
		}
		NetProtocol::PongMessage unsolicited;
		unsolicited.Sequence = 0;
		unsolicited.EchoedTimestampUs = 0;
		std::vector<uint8_t> unsolicitedPayload;
		const bool unsolicitedQueued = NetProtocol::EncodePongPayload(unsolicited, unsolicitedPayload) && host->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Pong), unsolicitedPayload);
		bool unsolicitedPumped = unsolicitedQueued;
		for (int iteration = 0; iteration < 50 && unsolicitedPumped; ++iteration) {
			host->Update();
			client->Update();
			SleepOneMs();
		}
		Check(unsolicitedPumped && !client->HasRttSample() && !client->HasOutstandingPing() && client->GetRttMicroseconds() == 0 && client->GetJitterMicroseconds() == 0, "unsolicited Pong before Ping is ignored and does not poison RTT");

		const bool pingSent = client->SendPing(42);
		const bool pingOutstanding = pingSent && client->HasOutstandingPing();
		const bool gotSample = pingOutstanding && WaitFor(
		                                              [&]() {
			                                              host->Update();
			                                              client->Update();
			                                              return client->HasRttSample() && !client->HasOutstandingPing();
		                                              },
		                                              1000);
		const bool firstBounded = gotSample && client->GetRttMicroseconds() <= 2000000U && client->GetJitterMicroseconds() <= 2000000U;
		Check(firstBounded, "Ping/Pong matching sequence and echoed timestamp updates bounded RTT");

		// Matching sequence but mismatched echoed timestamp must be ignored (RTT unchanged, Ping stays outstanding).
		const uint32_t rttBeforeMismatch = client->GetRttMicroseconds();
		const uint32_t jitterBeforeMismatch = client->GetJitterMicroseconds();
		const bool mismatchPingSent = firstBounded && client->SendPing(44);
		const bool mismatchOutstanding = mismatchPingSent && client->HasOutstandingPing();
		NetProtocol::PongMessage mismatched;
		mismatched.Sequence = 44;
		mismatched.EchoedTimestampUs = 0xDEADULL;
		std::vector<uint8_t> mismatchedPayload;
		const bool mismatchQueued = mismatchOutstanding && NetProtocol::EncodePongPayload(mismatched, mismatchedPayload) && host->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::Pong), mismatchedPayload);
		bool mismatchPumped = mismatchQueued;
		if (mismatchPumped) {
			host->Update(); // flush the mismatched Pong (client Ping is still queued locally)
			client->Update(); // flush client Ping, consume mismatched Pong -> ignored
			const bool mismatchIgnored = client->GetRttMicroseconds() == rttBeforeMismatch && client->GetJitterMicroseconds() == jitterBeforeMismatch && client->HasOutstandingPing();
			mismatchPumped = mismatchIgnored && WaitFor(
			                                        [&]() {
				                                        host->Update();
				                                        client->Update();
				                                        return !client->HasOutstandingPing();
			                                        },
			                                        1000);
		}
		Check(mismatchPumped && client->GetRttMicroseconds() <= 2000000U && client->GetJitterMicroseconds() <= 2000000U, "tampered Pong timestamp is ignored and does not poison RTT");

		const bool secondSent = firstBounded && client->SendPing(43);
		const bool secondOutstanding = secondSent && client->HasOutstandingPing();
		const bool secondPumped = secondOutstanding && WaitFor(
		                                                   [&]() {
			                                                   host->Update();
			                                                   client->Update();
			                                                   return !client->HasOutstandingPing();
		                                                   },
		                                                   1000);
		Check(secondPumped && client->HasRttSample() && client->GetRttMicroseconds() <= 2000000U && client->GetJitterMicroseconds() <= 2000000U, "multi-sample Ping/Pong EWMA stays bounded over consecutive rounds");
	}

	void TestConnectionReuseAfterReject() {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!CreateConnectionPair(client, host)) {
			Check(false, "handshake reject clears pending send bytes");
			Check(false, "reused NetConnection starts with clean session state");
			Check(false, "reused NetConnection completes a fresh handshake");
			return;
		}
		host->ConfigureHostHandshake(MakePolicy(), 0, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
		auto badRequest = MakeRequest();
		badRequest.GameVersion = "0.0.1";
		const bool sent = client->SendHandshakeRequest(badRequest);
		const bool rejected = sent && WaitFor(
		                                  [&]() {
			                                  host->Update();
			                                  client->Update();
			                                  return client->GetState() == NetConnection::State::Rejected && host->GetState() == NetConnection::State::Rejected;
		                                  },
		                                  1000);
		Check(rejected && client->GetPendingSendBytes() == 0 && host->GetPendingSendBytes() == 0, "handshake reject clears pending send bytes");
		client->Close();
		Check(client->HasReject() && client->GetRejectReason() == NetProtocol::HandshakeRejectReason::GameVersionMismatch && client->GetSessionToken() == 0 && client->GetAssignedSlot() == 0, "Close clears session identity while preserving reject diagnostics");

		NetSocket listener;
		const bool listenOk = listener.Listen(0, true);
		const uint16_t port = listenOk ? listener.GetLocalPort() : 0;
		const bool reconnect = port != 0 && client->Connect(NetAddress::FromLoopback(port), 1000);
		std::unique_ptr<NetSocket> accepted;
		if (reconnect) {
			WaitFor(
			    [&]() {
				    accepted = listener.Accept();
				    return accepted != nullptr;
			    },
			    1000);
		}
		listener.Close();
		const bool cleanState = reconnect && client->GetState() == NetConnection::State::Handshaking && client->GetAssignedSlot() == 0 && client->GetSessionToken() == 0 && client->GetUdpPort() == NetProtocol::c_DefaultPort && client->GetHostNonce() == 0 && client->GetRttMicroseconds() == 0 && client->GetJitterMicroseconds() == 0 && !client->HasRttSample() && !client->HasReject() && client->GetRejectDetail().empty() && client->GetPendingSendBytes() == 0;
		Check(cleanState, "reused NetConnection starts with clean session state");

		bool reestablished = false;
		if (accepted && reconnect) {
			auto newHost = std::make_unique<NetConnection>();
			newHost->SetHeartbeatIntervalMs(0);
			newHost->AttachAcceptedSocket(std::move(accepted));
			newHost->ConfigureHostHandshake(MakePolicy(), 5, 0xC0DEC0DEU, NetProtocol::c_DefaultPort, 0x0102030405060708ULL);
			const bool requestSent = client->SendHandshakeRequest(MakeRequest());
			reestablished = requestSent && WaitFor([&]() {
				                newHost->Update();
				                client->Update();
				                return client->IsEstablished() && newHost->IsEstablished();
			                },
			                                       1000) &&
			                client->GetAssignedSlot() == 5 && client->GetSessionToken() == 0xC0DEC0DEU && client->GetUdpPort() == NetProtocol::c_DefaultPort && !client->HasRttSample() && !client->HasReject();
		}
		Check(reestablished, "reused NetConnection completes a fresh handshake");
	}

	void TestUdpBinding() {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!EstablishConnectionPair(client, host, MakePolicy(), MakeRequest())) {
			Check(false, "UDP input packet send/recv succeeds with bound token");
			return;
		}
		const bool bindOk = host->BindUdpSocket(0, true) && client->BindUdpSocket(0, true);
		const uint16_t hostPort = host->GetLocalUdpPort();
		const uint16_t clientPort = client->GetLocalUdpPort();
		Check(bindOk && hostPort != 0 && clientPort != 0, "UDP input sockets bind ephemeral ports");
		if (!bindOk || hostPort == 0 || clientPort == 0) {
			return;
		}
		const uint32_t token = client->GetSessionToken();
		const bool endpointOk = token != 0 && host->BindUdpEndpoint(NetAddress::FromLoopback(clientPort), token) && client->BindUdpEndpoint(NetAddress::FromLoopback(hostPort), token);
		Check(endpointOk, "UDP endpoints bind peer address and session token");
		if (!endpointOk) {
			return;
		}
		const uint8_t payload[5] = {10, 20, 30, 40, 50};
		bool sent = client->SendUdpMessage(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), payload, sizeof(payload));
		if (!sent) {
			WaitFor(
			    [&]() {
				    sent = client->SendUdpMessage(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), payload, sizeof(payload));
				    return sent;
			    },
			    100);
		}
		uint16_t receivedType = 0;
		std::vector<uint8_t> receivedPayload;
		NetConnection::UdpReceiveStatus receiveStatus = NetConnection::UdpReceiveStatus::None;
		const bool received = WaitFor(
		    [&]() {
			    receiveStatus = host->PollUdp(receivedType, receivedPayload);
			    return receiveStatus == NetConnection::UdpReceiveStatus::Received;
		    },
		    500);
		Check(sent && received && receivedType == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket) && receivedPayload.size() == 5 && receivedPayload[4] == 50, "UDP input packet send/recv succeeds with bound token");

		NetSocket rawUdp;
		const bool rawBind = rawUdp.BindUdp(0, true, false);
		Check(rawBind, "raw UDP test socket binds an ephemeral port");
		if (!rawBind) {
			return;
		}
		const NetAddress hostEndpoint = NetAddress::FromLoopback(hostPort);
		auto expectUdpReject = [&](NetConnection::UdpReceiveStatus expected, const std::string& description) {
			uint16_t type = 0;
			std::vector<uint8_t> polledPayload;
			NetConnection::UdpReceiveStatus status = NetConnection::UdpReceiveStatus::None;
			const bool ok = WaitFor(
			                    [&]() {
				                    status = host->PollUdp(type, polledPayload);
				                    return status != NetConnection::UdpReceiveStatus::None;
			                    },
			                    500) &&
			                status == expected;
			Check(ok, description);
		};
		{
			std::vector<uint8_t> packet;
			const bool encoded = NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), token ^ 1U, payload, sizeof(payload), packet);
			const bool rawSent = encoded && RawSendTo(rawUdp, hostEndpoint, packet.data(), packet.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedToken, "UDP token mismatch is rejected");
			} else {
				Check(false, "UDP token mismatch is rejected");
			}
		}
		{
			std::vector<uint8_t> packet;
			const bool encoded = NetProtocol::EncodeUdpPacket(0x7777, token, payload, sizeof(payload), packet);
			const bool rawSent = encoded && RawSendTo(rawUdp, hostEndpoint, packet.data(), packet.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedUnknownType, "unknown UDP type is rejected");
			} else {
				Check(false, "unknown UDP type is rejected");
			}
		}
		{
			std::vector<uint8_t> packet;
			const bool encoded = NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), token, payload, sizeof(payload), packet);
			const bool rawSent = encoded && RawSendTo(rawUdp, hostEndpoint, packet.data(), packet.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedSource, "UDP source endpoint mismatch is rejected");
			} else {
				Check(false, "UDP source endpoint mismatch is rejected");
			}
		}
		{
			const uint8_t junk[4] = {1, 2, 3, 4};
			const bool rawSent = RawSendTo(rawUdp, hostEndpoint, junk, sizeof(junk));
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedMalformed, "malformed UDP packet is rejected");
			} else {
				Check(false, "malformed UDP packet is rejected");
			}
		}
		{
			const std::vector<uint8_t> oversized(NetProtocol::c_MaxUdpPacketBytes + 1, 0xAA);
			const bool rawSent = RawSendTo(rawUdp, hostEndpoint, oversized.data(), oversized.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedMalformed, "oversize UDP datagram is rejected");
			} else {
				Check(false, "oversize UDP datagram is rejected");
			}
		}
		{
			const std::vector<uint8_t> oversize1400(1400, 0x55);
			const bool rawSent = RawSendTo(rawUdp, hostEndpoint, oversize1400.data(), oversize1400.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedMalformed, "1400-byte UDP datagram is rejected as malformed");
			} else {
				Check(false, "1400-byte UDP datagram is rejected as malformed");
			}
		}
		{
			const std::vector<uint8_t> oversize3000(3000, 0x77);
			const bool rawSent = RawSendTo(rawUdp, hostEndpoint, oversize3000.data(), oversize3000.size());
			if (rawSent) {
				expectUdpReject(NetConnection::UdpReceiveStatus::RejectedMalformed, "3000-byte UDP datagram is rejected as malformed");
			} else {
				Check(false, "3000-byte UDP datagram is rejected as malformed");
			}
		}

		// Terminal transitions must clear the bound UDP endpoint and stop accepting/sending UDP input.
		client->RequestDisconnect(0, "done");
		const bool hostDisconnected = WaitFor(
		    [&]() {
			    host->Update();
			    return host->GetState() == NetConnection::State::Closed;
		    },
		    500);
		client->Update();
		uint16_t clientTerminalType = 0;
		std::vector<uint8_t> clientTerminalPayload;
		const NetConnection::UdpReceiveStatus clientTerminalPoll = client->PollUdp(clientTerminalType, clientTerminalPayload);
		uint16_t hostTerminalType = 0;
		std::vector<uint8_t> hostTerminalPayload;
		const NetConnection::UdpReceiveStatus hostTerminalPoll = host->PollUdp(hostTerminalType, hostTerminalPayload);
		const bool terminalCleared = client->GetState() == NetConnection::State::Closed && hostDisconnected && !client->HasUdpEndpointBinding() && !host->HasUdpEndpointBinding() && !client->HasOutstandingPing() && !host->HasOutstandingPing() && clientTerminalPoll == NetConnection::UdpReceiveStatus::None && hostTerminalPoll == NetConnection::UdpReceiveStatus::None && clientTerminalPayload.empty() && hostTerminalPayload.empty() && !client->SendUdpMessage(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), payload, sizeof(payload)) && !host->SendUdpMessage(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), payload, sizeof(payload));
		Check(terminalCleared, "terminal disconnect clears UDP endpoint binding and rejects UDP send/poll");
		const bool identityCleared = client->GetSessionToken() == 0 && client->GetAssignedSlot() == 0 && client->GetUdpPort() == NetProtocol::c_DefaultPort && client->GetHostNonce() == 0 && host->GetSessionToken() == 0 && !client->HasUdpEndpointBinding() && !host->HasUdpEndpointBinding();
		Check(identityCleared, "closed connection clears session identity (token/slot/udp port/host nonce)");
	}

	void TestFuzzVectors() {
		uint32_t randomState = 0x12345678U;
		auto nextRandom = [&randomState]() {
			randomState ^= randomState << 13;
			randomState ^= randomState >> 17;
			randomState ^= randomState << 5;
			return randomState;
		};
		bool protocolFuzzOk = true;
		for (int iteration = 0; iteration < 200; ++iteration) {
			const size_t length = static_cast<size_t>(nextRandom() % 300U);
			std::vector<uint8_t> buffer(length);
			for (size_t index = 0; index < length; ++index) {
				buffer[index] = static_cast<uint8_t>(nextRandom() & 0xFFU);
			}
			const std::span<const uint8_t> span = Bytes(buffer);
			NetProtocol::HandshakeRequest request;
			NetProtocol::HandshakeResponse response;
			NetProtocol::HandshakeReject reject;
			NetProtocol::PingMessage ping;
			NetProtocol::PongMessage pong;
			NetProtocol::DisconnectMessage disconnect;
			NetProtocol::UdpHeader udpHeader;
			const uint8_t* udpPayload = nullptr;
			size_t udpPayloadSize = 0;
			uint16_t frameType = 0;
			uint32_t frameLength = 0;
			NetProtocol::DecodeHandshakeRequestPayload(span, request);
			NetProtocol::DecodeHandshakeResponsePayload(span, response);
			NetProtocol::DecodeHandshakeRejectPayload(span, reject);
			NetProtocol::DecodePingPayload(span, ping);
			NetProtocol::DecodePongPayload(span, pong);
			NetProtocol::DecodeDisconnectPayload(span, disconnect);
			if (NetProtocol::DecodeUdpPacket(span, udpHeader, udpPayload, udpPayloadSize)) {
				protocolFuzzOk = protocolFuzzOk && udpPayloadSize <= NetProtocol::c_MaxUdpPayloadBytes;
			}
			if (NetProtocol::DecodeFrameHeader(buffer.data(), buffer.size(), frameType, frameLength)) {
				protocolFuzzOk = protocolFuzzOk && frameLength <= NetProtocol::c_MaxMessagePayloadBytes;
			}
		}
		Check(protocolFuzzOk, "deterministic malformed protocol fuzz vectors do not crash or over-allocate");

		bool connectionFuzzOk = true;
		for (int iteration = 0; iteration < 12; ++iteration) {
			std::unique_ptr<NetSocket> rawClient;
			std::unique_ptr<NetConnection> host;
			if (!CreateRawHostPair(rawClient, host, MakePolicy())) {
				connectionFuzzOk = false;
				break;
			}
			const size_t length = 1 + static_cast<size_t>(nextRandom() % 128U);
			std::vector<uint8_t> bytes(length);
			for (size_t index = 0; index < length; ++index) {
				bytes[index] = static_cast<uint8_t>(nextRandom() & 0xFFU);
			}
			RawSendAll(*rawClient, bytes.data(), bytes.size());
			host->Update();
			host->Update();
			rawClient->Close();
			host->Update();
		}
		Check(connectionFuzzOk, "malformed loopback streams are handled without crash or hang");
	}

	void TestLockstepProtocol() {
		PlayerInputFrame frame0;
		frame0.SetElementHeld(0, true);
		frame0.SetElementPressed(1, true);
		frame0.SetAnalogMoveRaw(1234, -2345);
		frame0.SetAnalogAimRaw(321, -432);
		frame0.SetAnalogCursorRaw(11, -12);
		frame0.SetMouseDeltaRaw(16, -32);
		frame0.SetAbsoluteMousePositionRaw(100000, -200000);
		frame0.SetMouseWheelRaw(7);
		frame0.SetMouseButtonMasks(1, 1, 0);
		frame0.SetModifiers(PlayerInputFrame::ModifierLShift | PlayerInputFrame::ModifierLCtrl);
		frame0.SetDeviceClass(0);
		frame0.SetDigitalAimSpeedRaw(256);
		PlayerInputFrame frame1;
		frame1.SetAnalogMoveRaw(-77, 88);
		frame1.SetMouseButtonMasks(2, 0, 2);

		NetProtocol::InputBundle bundle;
		bundle.Tick = 5;
		bundle.SlotMask = 0x0003;
		bundle.Frames[0] = frame0;
		bundle.Frames[1] = frame1;
		std::vector<uint8_t> bundlePayload;
		const bool bundleEncoded = NetProtocol::EncodeInputBundlePayload(bundle, bundlePayload);
		NetProtocol::InputBundle decodedBundle;
		const bool bundleRoundTrip = bundleEncoded && NetProtocol::DecodeInputBundlePayload(Bytes(bundlePayload), decodedBundle) && decodedBundle.Tick == 5 && decodedBundle.SlotMask == 0x0003 && decodedBundle.Frames[0] == frame0 && decodedBundle.Frames[1] == frame1 && bundlePayload.size() == NetProtocol::c_InputBundleHeaderBytes + 2 * PlayerInputFrame::c_SerializedSize;
		Check(bundleRoundTrip && NetProtocol::GetInputBundleFrameCount(bundle) == 2 && bundlePayload.size() <= NetProtocol::c_MaxUdpPayloadBytes, "input bundle round-trips explicit PlayerInputFrame fields (48 bytes/frame, <=1200 bytes)");

		std::vector<uint8_t> truncatedBundle = bundlePayload;
		truncatedBundle.pop_back();
		NetProtocol::InputBundle ignoredBundle;
		Check(!NetProtocol::DecodeInputBundlePayload(Bytes(truncatedBundle), ignoredBundle), "input bundle decode rejects truncated payloads");
		std::vector<uint8_t> trailingBundle = bundlePayload;
		trailingBundle.push_back(0);
		Check(!NetProtocol::DecodeInputBundlePayload(Bytes(trailingBundle), ignoredBundle), "input bundle decode rejects trailing bytes");
		std::vector<uint8_t> badCountBundle = bundlePayload;
		badCountBundle[6] = 3;
		Check(!NetProtocol::DecodeInputBundlePayload(Bytes(badCountBundle), ignoredBundle), "input bundle decode rejects frameCount/mask mismatch");
		std::vector<uint8_t> zeroMaskBundle = bundlePayload;
		zeroMaskBundle[4] = 0;
		zeroMaskBundle[5] = 0;
		zeroMaskBundle[6] = 0;
		Check(!NetProtocol::DecodeInputBundlePayload(Bytes(zeroMaskBundle), ignoredBundle), "input bundle decode rejects an empty slot mask");
		const std::vector<uint8_t> oversizeBundle(NetProtocol::c_MaxUdpPayloadBytes + 1, 0);
		Check(!NetProtocol::DecodeInputBundlePayload(Bytes(oversizeBundle), ignoredBundle), "input bundle decode rejects oversize payloads");

		NetProtocol::InputBundle zeroMaskInput;
		zeroMaskInput.Tick = 3;
		zeroMaskInput.SlotMask = 0;
		std::vector<uint8_t> unusedPayload;
		NetProtocol::InputBundleRejectReason reason = NetProtocol::InputBundleRejectReason::None;
		Check(!NetProtocol::EncodeInputBundlePayload(zeroMaskInput, unusedPayload) && !NetProtocol::ValidateInputBundleStructure(zeroMaskInput, reason) && reason == NetProtocol::InputBundleRejectReason::SlotMaskInvalid, "input bundle encode/structure rejects zero slot mask");

		NetProtocol::InputBundle peerBundle;
		peerBundle.Tick = 5;
		peerBundle.SlotMask = 0x0002;
		peerBundle.Frames[1] = frame1;
		Check(NetProtocol::ValidateInputBundleFromPeer(peerBundle, 1, 0x0003, 0, 10, reason) && reason == NetProtocol::InputBundleRejectReason::None, "peer input bundle accepted for owned slot and valid tick window");
		NetProtocol::InputBundle forgedBundle = peerBundle;
		forgedBundle.SlotMask = 0x0003;
		Check(!NetProtocol::ValidateInputBundleFromPeer(forgedBundle, 1, 0x0003, 0, 10, reason) && reason == NetProtocol::InputBundleRejectReason::SlotNotOwned, "forged multi-slot peer bundle is rejected as SlotNotOwned");
		NetProtocol::InputBundle otherSlotBundle = peerBundle;
		otherSlotBundle.SlotMask = 0x0001;
		Check(!NetProtocol::ValidateInputBundleFromPeer(otherSlotBundle, 1, 0x0003, 0, 10, reason) && reason == NetProtocol::InputBundleRejectReason::SlotNotOwned, "peer bundle for another slot is rejected as SlotNotOwned");
		NetProtocol::InputBundle lateBundle = peerBundle;
		lateBundle.Tick = 4;
		Check(!NetProtocol::ValidateInputBundleFromPeer(lateBundle, 1, 0x0003, 5, 10, reason) && reason == NetProtocol::InputBundleRejectReason::TickOutOfWindow, "late/duplicate peer bundle tick is rejected as TickOutOfWindow");
		NetProtocol::InputBundle farBundle = peerBundle;
		farBundle.Tick = 11;
		Check(!NetProtocol::ValidateInputBundleFromPeer(farBundle, 1, 0x0003, 5, 10, reason) && reason == NetProtocol::InputBundleRejectReason::TickOutOfWindow, "future out-of-window peer bundle tick is rejected as TickOutOfWindow");
		Check(!NetProtocol::ValidateInputBundleFromPeer(peerBundle, 1, 0x0001, 0, 10, reason) && reason == NetProtocol::InputBundleRejectReason::SlotNotOwned, "peer bundle for a non-human roster slot is rejected as SlotNotOwned");
		Check(NetProtocol::IsTickInWindow(5, 5, 5) && !NetProtocol::IsTickInWindow(4, 5, 10) && !NetProtocol::IsTickInWindow(11, 5, 10), "tick window bounds are inclusive");

		NetProtocol::InputBundle ordered;
		ordered.Tick = 5;
		ordered.SlotMask = 0x0003;
		ordered.Frames[0] = frame0;
		ordered.Frames[1] = frame1;
		Check(NetProtocol::ValidateOrderedBundleFromHost(ordered, 0x0003, 5, reason) && reason == NetProtocol::InputBundleRejectReason::None, "ordered host bundle validates full human mask and expected tick");
		NetProtocol::InputBundle missingSlot = ordered;
		missingSlot.SlotMask = 0x0001;
		Check(!NetProtocol::ValidateOrderedBundleFromHost(missingSlot, 0x0003, 5, reason) && reason == NetProtocol::InputBundleRejectReason::MissingHumanSlot, "ordered host bundle missing a human slot is rejected as MissingHumanSlot");
		NetProtocol::InputBundle extraSlot = ordered;
		extraSlot.SlotMask = 0x0007;
		Check(!NetProtocol::ValidateOrderedBundleFromHost(extraSlot, 0x0003, 5, reason) && reason == NetProtocol::InputBundleRejectReason::SlotNotOwned, "ordered host bundle with an extra slot is rejected as SlotNotOwned");
		NetProtocol::InputBundle wrongTick = ordered;
		wrongTick.Tick = 6;
		Check(!NetProtocol::ValidateOrderedBundleFromHost(wrongTick, 0x0003, 5, reason) && reason == NetProtocol::InputBundleRejectReason::TickOutOfWindow, "ordered host bundle for an unexpected tick is rejected as TickOutOfWindow");

		const NetProtocol::DelayDecision noSample = NetProtocol::EvaluateInputDelay(0, 0, false);
		const NetProtocol::DelayDecision lanBoundary = NetProtocol::EvaluateInputDelay(NetProtocol::c_LanMaxRttMicroseconds, NetProtocol::c_LanMaxJitterMicroseconds, true);
		const NetProtocol::DelayDecision justUnderLanRtt = NetProtocol::EvaluateInputDelay(NetProtocol::c_LanMaxRttMicroseconds - 1, 0, true);
		const NetProtocol::DelayDecision justOverLan = NetProtocol::EvaluateInputDelay(NetProtocol::c_LanMaxRttMicroseconds + 1, 0, true);
		const NetProtocol::DelayDecision jitterOnlyOverLan = NetProtocol::EvaluateInputDelay(0, 20001, true);
		const NetProtocol::DelayDecision maxInternet = NetProtocol::EvaluateInputDelay(224999, 0, true);
		const NetProtocol::DelayDecision aboveCap = NetProtocol::EvaluateInputDelay(225000, 0, true);
		const NetProtocol::DelayDecision huge = NetProtocol::EvaluateInputDelay(0xFFFFFFFFU, 0xFFFFFFFFU, true);
		Check(noSample.Status == NetProtocol::DelayPolicyStatus::Ok && noSample.DelayTicks == 2, "D policy: no RTT sample defaults to LAN 2 ticks");
		Check(lanBoundary.Status == NetProtocol::DelayPolicyStatus::Ok && lanBoundary.DelayTicks == 2, "D policy: LAN RTT/jitter boundary (30000,10000) uses 2 ticks");
		Check(justUnderLanRtt.Status == NetProtocol::DelayPolicyStatus::Ok && justUnderLanRtt.DelayTicks == 2, "D policy: 29999 us RTT with zero jitter stays LAN 2 ticks");
		Check(justOverLan.Status == NetProtocol::DelayPolicyStatus::Ok && justOverLan.DelayTicks == 5, "D policy: just over LAN threshold (30001,0) maps to 5 ticks");
		Check(jitterOnlyOverLan.Status == NetProtocol::DelayPolicyStatus::Ok && jitterOnlyOverLan.DelayTicks == 4, "D policy: jitter-only 20001 us maps to internet minimum 4 ticks");
		Check(maxInternet.Status == NetProtocol::DelayPolicyStatus::Ok && maxInternet.DelayTicks == 12, "D policy: 224999 us RTT+jitter maps to internet cap 12 ticks");
		Check(aboveCap.Status == NetProtocol::DelayPolicyStatus::AboveCap && aboveCap.DelayTicks == 0, "D policy: 225000 us RTT+jitter is rejected as AboveCap");
		Check(huge.Status == NetProtocol::DelayPolicyStatus::AboveCap && std::string(NetProtocol::DelayPolicyStatusName(huge.Status)) == "AboveCap", "D policy: extreme RTT/jitter saturates safely to AboveCap");

		Check(NetProtocol::IsChecksumTickInWindow(60, 0) && NetProtocol::IsChecksumTickInWindow(60, 59) && !NetProtocol::IsChecksumTickInWindow(120, 59) && NetProtocol::IsChecksumTickInWindow(120, 60) && !NetProtocol::IsChecksumTickInWindow(180, 60), "checksum report window allows one boundary ahead and rejects far-future ticks");
		Check(NetProtocol::IsChecksumTickInWindow(60, 180) && NetProtocol::IsChecksumTickInWindow(240, 180) && !NetProtocol::IsChecksumTickInWindow(60, 181) && NetProtocol::IsChecksumTickInWindow(120, 181) && !NetProtocol::IsChecksumTickInWindow(61, 180) && !NetProtocol::IsChecksumTickInWindow(0, 0), "checksum report window prunes boundaries older than two behind and rejects non-cadence ticks");

		NetProtocol::ChecksumComparison comparison;
		Check(NetProtocol::CompareChecksumReports(60, 1, 0xAAAABBBBULL, 0xAAAABBBBULL, comparison) && comparison.Match && comparison.Tick == 60 && comparison.Slot == 1, "checksum comparator accepts identical hashes");
		Check(!NetProtocol::CompareChecksumReports(60, 1, 0xAAAABBBBULL, 0xAAAABBBBULL + 1, comparison) && !comparison.Match && comparison.HostHash == 0xAAAABBBBULL && comparison.PeerHash == 0xAAAABBBBULL + 1, "checksum comparator reports mismatch hashes");

		NetProtocol::DesyncNotice notice;
		Check(NetProtocol::EvaluateDesyncPause(60, 7, 0, 1, 7, false, notice) == NetProtocol::DesyncAction::None, "desync helper: equal hashes never pause");
		Check(NetProtocol::EvaluateDesyncPause(60, 7, 0, 1, 8, false, notice) == NetProtocol::DesyncAction::Pause && notice.Tick == 60 && notice.ReporterSlot == 0 && notice.OffendingSlot == 1 && notice.HostHash == 7 && notice.PeerHash == 8, "desync helper: first mismatch fills DesyncPause notice");
		Check(NetProtocol::EvaluateDesyncPause(60, 7, 0, 1, 8, true, notice) == NetProtocol::DesyncAction::AlreadyPaused, "desync helper: later mismatches stay paused without re-reporting");

		NetProtocol::StartConfigMessage startConfig;
		startConfig.DelayTicks = 2;
		startConfig.TotalSlots = 2;
		SimConfig simConfig;
		simConfig.SeedOffset = 7;
		simConfig.AIUpdateInterval = 2;
		simConfig.NumberOfLuaStatesOverride = SimConfig::c_DeterministicLuaStateCount;
		simConfig.ForceImmediatePathingRequestCompletion = 1;
		simConfig.PathFinderGridNodeSize = 24;
		simConfig.SimTickRateHz = SimConfig::c_FixedSimTickRateHz;
		startConfig.MatchSimConfig = simConfig;
		startConfig.Seed = simConfig.SeedOffset;
		startConfig.ActivityType = "NetGameActivity";
		startConfig.ActivityName = "Net Test";
		startConfig.ScenarioName = "Net Test Arena";
		NetProtocol::RosterEntry hostEntry;
		hostEntry.Slot = 0;
		hostEntry.Active = true;
		hostEntry.Human = true;
		hostEntry.Remote = false;
		hostEntry.Team = 0;
		hostEntry.ColorIndex = 0;
		hostEntry.PlayerName = "Host";
		NetProtocol::RosterEntry clientEntry;
		clientEntry.Slot = 1;
		clientEntry.Active = true;
		clientEntry.Human = true;
		clientEntry.Remote = true;
		clientEntry.Team = 1;
		clientEntry.ColorIndex = 1;
		clientEntry.PlayerName = "Client";
		startConfig.Roster = {hostEntry, clientEntry};
		std::vector<uint8_t> startPayload;
		NetProtocol::StartConfigMessage decodedStart;
		const bool startRoundTrip = NetProtocol::EncodeStartConfigPayload(startConfig, startPayload) && NetProtocol::DecodeStartConfigPayload(Bytes(startPayload), decodedStart) && decodedStart.DelayTicks == 2 && decodedStart.TotalSlots == 2 && decodedStart.Seed == 7 && decodedStart.ActivityType == "NetGameActivity" && decodedStart.ActivityName == "Net Test" && decodedStart.ScenarioName == "Net Test Arena" && decodedStart.Roster.size() == 2 && decodedStart.Roster[1].Remote && decodedStart.Roster[1].PlayerName == "Client" && decodedStart.MatchSimConfig.AIUpdateInterval == 2 && NetProtocol::GetHumanSlotMask(decodedStart.Roster) == 0x0003;
		Check(startRoundTrip, "StartConfig round-trips activity/scenario/seed/SimConfig/D/roster with human mask");
		NetProtocol::StartConfigMessage badStartConfig = startConfig;
		badStartConfig.Roster[1].Remote = true;
		badStartConfig.Roster[1].Human = false;
		std::vector<uint8_t> unusedStartPayload;
		Check(!NetProtocol::EncodeStartConfigPayload(badStartConfig, unusedStartPayload), "StartConfig encode rejects remote non-human roster entries");
		NetProtocol::StartConfigMessage badDelayConfig = startConfig;
		badDelayConfig.DelayTicks = 13;
		Check(!NetProtocol::EncodeStartConfigPayload(badDelayConfig, unusedStartPayload), "StartConfig encode rejects D above cap");
		NetProtocol::StartConfigMessage badStartTickConfig = startConfig;
		badStartTickConfig.MatchStartTick = 1;
		Check(!NetProtocol::EncodeStartConfigPayload(badStartTickConfig, unusedStartPayload), "StartConfig encode rejects non-zero matchStartTick in Phase 5");
		std::vector<uint8_t> badStartTickPayload = startPayload;
		badStartTickPayload[66] = 1;
		NetProtocol::StartConfigMessage ignoredDecodedStart;
		Check(!NetProtocol::DecodeStartConfigPayload(Bytes(badStartTickPayload), ignoredDecodedStart), "StartConfig decode rejects non-zero matchStartTick in Phase 5");
		NetProtocol::StartConfigMessage allAiConfig = startConfig;
		allAiConfig.Roster[0].Human = false;
		allAiConfig.Roster[0].Remote = false;
		allAiConfig.Roster[1].Human = false;
		allAiConfig.Roster[1].Remote = false;
		Check(!NetProtocol::EncodeStartConfigPayload(allAiConfig, unusedStartPayload), "StartConfig encode rejects an all-AI roster (no active human)");

		NetProtocol::StartReadyMessage ready;
		ready.Slot = 1;
		ready.UdpPort = 40000;
		std::vector<uint8_t> readyPayload;
		NetProtocol::StartReadyMessage decodedReady;
		Check(NetProtocol::EncodeStartReadyPayload(ready, readyPayload) && NetProtocol::DecodeStartReadyPayload(Bytes(readyPayload), decodedReady) && decodedReady.Slot == 1 && decodedReady.UdpPort == 40000 && readyPayload.size() == 3, "StartReady round-trips slot and UDP port");
		ready.UdpPort = 0;
		Check(!NetProtocol::EncodeStartReadyPayload(ready, unusedStartPayload), "StartReady encode rejects zero UDP port");

		NetProtocol::StartAckMessage ack;
		ack.StartTick = 0;
		ack.DelayTicks = 2;
		ack.ActiveHumanMask = 0x0003;
		std::vector<uint8_t> ackPayload;
		NetProtocol::StartAckMessage decodedAck;
		Check(NetProtocol::EncodeStartAckPayload(ack, ackPayload) && NetProtocol::DecodeStartAckPayload(Bytes(ackPayload), decodedAck) && decodedAck.StartTick == 0 && decodedAck.DelayTicks == 2 && decodedAck.ActiveHumanMask == 0x0003 && ackPayload.size() == 7, "StartAck round-trips start tick, D and active human mask");
		ack.DelayTicks = 1;
		Check(!NetProtocol::EncodeStartAckPayload(ack, unusedStartPayload), "StartAck encode rejects D below LAN minimum");

		NetProtocol::ChecksumReportMessage report;
		report.Tick = 60;
		report.Slot = 1;
		report.Reserved = 0;
		report.Hash = 0x1122334455667788ULL;
		std::vector<uint8_t> reportPayload;
		NetProtocol::ChecksumReportMessage decodedReport;
		Check(NetProtocol::EncodeChecksumReportPayload(report, reportPayload) && NetProtocol::DecodeChecksumReportPayload(Bytes(reportPayload), decodedReport) && decodedReport.Tick == 60 && decodedReport.Slot == 1 && decodedReport.Hash == report.Hash && reportPayload.size() == 14, "ChecksumReport round-trips tick/slot/64-bit hash");
		report.Tick = 61;
		Check(!NetProtocol::EncodeChecksumReportPayload(report, unusedStartPayload), "ChecksumReport encode rejects non-cadence tick");
		report.Tick = 60;
		std::vector<uint8_t> truncatedReport = reportPayload;
		truncatedReport.pop_back();
		Check(!NetProtocol::DecodeChecksumReportPayload(Bytes(truncatedReport), decodedReport), "ChecksumReport decode rejects truncated payload");
		report.Reserved = 1;
		Check(!NetProtocol::EncodeChecksumReportPayload(report, unusedStartPayload), "ChecksumReport encode rejects non-zero reserved");
		report.Reserved = 0;
		std::vector<uint8_t> badReservedReport = reportPayload;
		badReservedReport[5] = 1;
		Check(!NetProtocol::DecodeChecksumReportPayload(Bytes(badReservedReport), decodedReport), "ChecksumReport decode rejects non-zero reserved");

		NetProtocol::DesyncNotice desync;
		desync.Tick = 60;
		desync.ReporterSlot = 0;
		desync.OffendingSlot = 1;
		desync.HostHash = 11;
		desync.PeerHash = 22;
		desync.Detail = "checksum mismatch";
		std::vector<uint8_t> desyncPayload;
		NetProtocol::DesyncNotice decodedDesync;
		Check(NetProtocol::EncodeDesyncNoticePayload(desync, desyncPayload) && NetProtocol::DecodeDesyncNoticePayload(Bytes(desyncPayload), decodedDesync) && decodedDesync.Tick == 60 && decodedDesync.ReporterSlot == 0 && decodedDesync.OffendingSlot == 1 && decodedDesync.HostHash == 11 && decodedDesync.PeerHash == 22 && decodedDesync.Detail == "checksum mismatch", "DesyncReport/DesyncPause round-trip tick/slot/hashes/detail");
		NetProtocol::DesyncNotice badDesync = desync;
		badDesync.Tick = 61;
		Check(!NetProtocol::EncodeDesyncNoticePayload(badDesync, unusedStartPayload), "DesyncNotice encode rejects non-cadence tick");
		badDesync = desync;
		badDesync.OffendingSlot = 16;
		Check(!NetProtocol::EncodeDesyncNoticePayload(badDesync, unusedStartPayload), "DesyncNotice encode rejects slot >= 16");
		std::vector<uint8_t> badDesyncTickPayload = desyncPayload;
		badDesyncTickPayload[0] = 61;
		Check(!NetProtocol::DecodeDesyncNoticePayload(Bytes(badDesyncTickPayload), decodedDesync), "DesyncNotice decode rejects non-cadence tick");
		std::vector<uint8_t> badDesyncSlotPayload = desyncPayload;
		badDesyncSlotPayload[5] = 16;
		Check(!NetProtocol::DecodeDesyncNoticePayload(Bytes(badDesyncSlotPayload), decodedDesync), "DesyncNotice decode rejects slot >= 16");

		NetProtocol::TickWaitMessage wait;
		wait.Tick = 5;
		wait.WaitingSlotMask = 0x0002;
		std::vector<uint8_t> waitPayload;
		NetProtocol::TickWaitMessage decodedWait;
		Check(NetProtocol::EncodeTickWaitPayload(wait, waitPayload) && NetProtocol::DecodeTickWaitPayload(Bytes(waitPayload), decodedWait) && decodedWait.Tick == 5 && decodedWait.WaitingSlotMask == 0x0002 && waitPayload.size() == 6, "TickWait round-trips tick and waiting slot mask");

		const bool knownNewTypes = NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::StartConfig)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::StartReady)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::StartAck)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::ChecksumReport)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::DesyncReport)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::DesyncPause)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::TickWait)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::StartConfig)) && !NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::Ping)) && !NetProtocol::IsKnownMessageType(0x0400);
		Check(knownNewTypes, "Phase 5 match-control message IDs are known and outside existing 0x0101-0x0203/0x0400 range");
	}

	void TestPhase6LobbyProtocol() {
		const bool knownLobbyTypes = NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::LobbyRoster)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::LobbyClientUpdate)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::LobbyError)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::ChatSend)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::ChatMessage)) && NetProtocol::IsLobbyControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::LobbyRoster)) && !NetProtocol::IsLobbyControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::Ping)) && !NetProtocol::IsKnownMessageType(0x0300) && !NetProtocol::IsKnownMessageType(0x0700) && NetProtocol::IsKnownUdpMessageType(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery)) && NetProtocol::IsKnownUdpMessageType(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse)) && NetProtocol::IsDiscoveryUdpMessageType(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery)) && !NetProtocol::IsDiscoveryUdpMessageType(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket));
		Check(knownLobbyTypes, "Phase 6 lobby/chat message IDs and discovery UDP types are known outside legacy/reserved-zero ranges");
		const bool unknownLobbyTypesRejected = !NetProtocol::IsKnownMessageType(0x0000) && !NetProtocol::IsKnownMessageType(0x0100) && !NetProtocol::IsKnownMessageType(0x0204) && !NetProtocol::IsKnownMessageType(0x0304) && !NetProtocol::IsKnownMessageType(0x0408) && !NetProtocol::IsKnownMessageType(0x0703) && !NetProtocol::IsKnownMessageType(0xFFFF);
		Check(unknownLobbyTypesRejected, "IsKnownMessageType rejects unassigned/reserved/legacy-range message IDs");
		const bool privateOrLoopback = NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(127, 0, 0, 1, 0).IPv4NetworkOrder) && NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(127, 255, 1, 2, 0).IPv4NetworkOrder) && NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(10, 1, 2, 3, 0).IPv4NetworkOrder) && NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(172, 16, 0, 1, 0).IPv4NetworkOrder) && NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(172, 31, 255, 254, 0).IPv4NetworkOrder) && NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(192, 168, 1, 1, 0).IPv4NetworkOrder);
		const bool publicOrBoundaryRejected = !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(172, 15, 0, 1, 0).IPv4NetworkOrder) && !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(172, 32, 0, 1, 0).IPv4NetworkOrder) && !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(8, 8, 8, 8, 0).IPv4NetworkOrder) && !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(192, 169, 1, 1, 0).IPv4NetworkOrder) && !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(11, 0, 0, 1, 0).IPv4NetworkOrder) && !NetProtocol::IsPrivateOrLoopbackIPv4(NetAddress::FromIPv4Bytes(0, 0, 0, 0, 0).IPv4NetworkOrder);
		Check(privateOrLoopback && publicOrBoundaryRejected, "IsPrivateOrLoopbackIPv4 accepts 127/8, 10/8, 172.16/12, 192.168/16 and rejects public/boundary addresses");
		NetProtocol::AdmissionPolicy deferPolicy = MakePolicy();
		deferPolicy.ActivityName = "ExpectedActivity";
		deferPolicy.ScenarioName = "ExpectedScene";
		deferPolicy.MaxPlayers = 4;
		deferPolicy.DeferActivitySelection = true;
		NetProtocol::HandshakeRequest deferredRequest = MakeRequest();
		deferredRequest.ActivityName = "OtherActivity";
		deferredRequest.ScenarioName = "OtherScene";
		NetProtocol::HandshakeRejectReason deferReason = NetProtocol::HandshakeRejectReason::ProtocolError;
		const bool deferAccepts = NetProtocol::ValidateHandshakeRequest(deferredRequest, deferPolicy, deferReason);
		deferPolicy.DeferActivitySelection = false;
		const bool deferRejectsActivity = !NetProtocol::ValidateHandshakeRequest(deferredRequest, deferPolicy, deferReason) && deferReason == NetProtocol::HandshakeRejectReason::ActivityMismatch;
		NetProtocol::HandshakeRequest scenarioMismatchRequest = MakeRequest();
		scenarioMismatchRequest.ActivityName = deferPolicy.ActivityName;
		scenarioMismatchRequest.ScenarioName = "OtherScene";
		const bool deferRejectsScenario = !NetProtocol::ValidateHandshakeRequest(scenarioMismatchRequest, deferPolicy, deferReason) && deferReason == NetProtocol::HandshakeRejectReason::ScenarioMismatch;
		Check(deferAccepts && deferRejectsActivity && deferRejectsScenario, "DeferActivitySelection accepts deferred activity/scenario identity and non-deferred mode rejects mismatches with typed reasons");

		std::string normalizedChat;
		const std::string controlChat = std::string("hi") + '\x01' + "there" + '\x7F';
		const bool chatControlOk = NetProtocol::NormalizeChatText(controlChat, normalizedChat) && normalizedChat == "hithere";
		const bool chatInvalidUtf8Rejected = !NetProtocol::NormalizeChatText(std::string("\xFF\xFE", 2), normalizedChat);
		const bool chatOverCapRejected = !NetProtocol::NormalizeChatText(std::string(NetProtocol::c_MaxChatBytes + 1, 'c'), normalizedChat);
		const bool chatEmptyRejected = !NetProtocol::NormalizeChatText("", normalizedChat);
		const bool chatExactCapOk = NetProtocol::NormalizeChatText(std::string(NetProtocol::c_MaxChatBytes, 'c'), normalizedChat) && normalizedChat.size() == NetProtocol::c_MaxChatBytes;
		Check(chatControlOk && chatInvalidUtf8Rejected && chatOverCapRejected && chatEmptyRejected && chatExactCapOk, "NormalizeChatText strips controls, rejects invalid UTF-8/empty/>240 bytes and accepts exactly 240 bytes");

		NetProtocol::ChatSendMessage chatSend;
		chatSend.Scope = static_cast<uint8_t>(NetProtocol::ChatScope::All);
		chatSend.Text = "hello";
		std::vector<uint8_t> chatSendPayload;
		NetProtocol::ChatSendMessage decodedChatSend;
		Check(NetProtocol::EncodeChatSendPayload(chatSend, chatSendPayload) && NetProtocol::DecodeChatSendPayload(Bytes(chatSendPayload), decodedChatSend) && decodedChatSend.Text == "hello" && decodedChatSend.Scope == 0 && chatSendPayload.size() == 8 + 2 + 5, "ChatSend payload round-trips (header + str16 text)");
		chatSend.Text = std::string(241, 'a');
		Check(!NetProtocol::EncodeChatSendPayload(chatSend, chatSendPayload), "ChatSend encode rejects >240-byte text");
		chatSend.Text = "hello";
		chatSend.Scope = 2;
		Check(!NetProtocol::EncodeChatSendPayload(chatSend, chatSendPayload), "ChatSend encode rejects invalid scope");
		chatSend.Scope = 0;
		chatSend.Reserved = 1;
		Check(!NetProtocol::EncodeChatSendPayload(chatSend, chatSendPayload), "ChatSend encode rejects non-zero reserved");
		std::vector<uint8_t> truncatedChat = chatSendPayload;
		if (!truncatedChat.empty()) {
			truncatedChat.pop_back();
		}
		Check(!NetProtocol::DecodeChatSendPayload(Bytes(truncatedChat), decodedChatSend) && !NetProtocol::DecodeChatSendPayload(std::span<const uint8_t>(), decodedChatSend), "ChatSend decode rejects truncated/empty payloads");

		NetProtocol::ChatMessage chatMessage;
		chatMessage.Scope = static_cast<uint8_t>(NetProtocol::ChatScope::Team);
		chatMessage.SenderSlot = 3;
		chatMessage.SenderName = "Client1";
		chatMessage.Text = "team push";
		std::vector<uint8_t> chatMessagePayload;
		NetProtocol::ChatMessage decodedChatMessage;
		Check(NetProtocol::EncodeChatMessagePayload(chatMessage, chatMessagePayload) && NetProtocol::DecodeChatMessagePayload(Bytes(chatMessagePayload), decodedChatMessage) && decodedChatMessage.Scope == 1 && decodedChatMessage.SenderSlot == 3 && decodedChatMessage.SenderName == "Client1" && decodedChatMessage.Text == "team push", "ChatMessage payload round-trips sender slot/name/scope/text");
		std::vector<uint8_t> badChatMessagePayload = chatMessagePayload;
		badChatMessagePayload.pop_back();
		Check(!NetProtocol::DecodeChatMessagePayload(Bytes(badChatMessagePayload), decodedChatMessage), "ChatMessage decode rejects truncation");
		badChatMessagePayload = chatMessagePayload;
		badChatMessagePayload.push_back(0);
		Check(!NetProtocol::DecodeChatMessagePayload(Bytes(badChatMessagePayload), decodedChatMessage), "ChatMessage decode rejects trailing bytes");
		chatMessage.SenderSlot = 16;
		Check(!NetProtocol::EncodeChatMessagePayload(chatMessage, chatMessagePayload), "ChatMessage encode rejects sender slot >= 16");
		chatMessage.SenderSlot = 1;
		chatMessage.Text = std::string("\xFF", 1);
		Check(!NetProtocol::EncodeChatMessagePayload(chatMessage, chatMessagePayload), "ChatMessage encode rejects invalid UTF-8");
		chatMessage.Text = "ok";
		chatMessage.SenderName = "";
		Check(!NetProtocol::EncodeChatMessagePayload(chatMessage, chatMessagePayload), "ChatMessage encode rejects empty sender name");

		NetProtocol::TokenBucketRateLimiter chatLimiter(NetProtocol::c_ChatRateBurst, NetProtocol::c_ChatRatePerSecond);
		bool chatRateOk = true;
		for (int index = 0; index < 5; ++index) {
			chatRateOk = chatRateOk && chatLimiter.Consume(0, 1);
		}
		chatRateOk = chatRateOk && !chatLimiter.Consume(0, 1) && !chatLimiter.Consume(199999ULL, 1) && chatLimiter.Consume(200000ULL, 1);
		Check(chatRateOk, "chat rate limit token bucket enforces burst 5 and refill 5/s");

		NetProtocol::TokenBucketRateLimiter lobbyUpdateLimiter(NetProtocol::c_LobbyUpdateRateBurst, NetProtocol::c_LobbyUpdateRatePerSecond);
		bool lobbyUpdateRateOk = true;
		for (int index = 0; index < 10; ++index) {
			lobbyUpdateRateOk = lobbyUpdateRateOk && lobbyUpdateLimiter.Consume(0, 1);
		}
		lobbyUpdateRateOk = lobbyUpdateRateOk && !lobbyUpdateLimiter.Consume(0, 1) && !lobbyUpdateLimiter.Consume(99999ULL, 1) && lobbyUpdateLimiter.Consume(100000ULL, 1);
		Check(lobbyUpdateRateOk, "lobby update rate limit token bucket enforces burst 10 and refill 10/s");

		Check(NetProtocol::ResolveLobbyColorIndex(0x0000, 3) == 3 && NetProtocol::ResolveLobbyColorIndex(0x0001, 0) == 1 && NetProtocol::ResolveLobbyColorIndex(0x0003, 0) == 2 && NetProtocol::ResolveLobbyColorIndex(0x7FFF, 5) == 15 && NetProtocol::ResolveLobbyColorIndex(0xFFFF, 0) == -1, "ResolveLobbyColorIndex keeps free requests and resolves collisions to lowest free index");

		NetProtocol::LobbyRosterStateMessage roster;
		roster.Revision = 1;
		roster.MaxPlayers = 4;
		roster.TotalSlots = 4;
		roster.ActivityType = "NetGameActivity";
		roster.ActivityName = "Net Test";
		roster.ScenarioName = "Net Test Arena";
		for (uint8_t slot = 0; slot < 4; ++slot) {
			NetProtocol::LobbyRosterEntry entry;
			entry.Slot = slot;
			entry.Active = true;
			entry.Human = slot == 0 || slot == 1;
			entry.Remote = slot == 1;
			entry.Ready = false;
			entry.Spectator = false;
			entry.Team = slot;
			entry.ColorIndex = slot;
			entry.PlayerName = slot == 0 ? "Host" : (slot == 1 ? "Client1" : ("AI " + std::to_string(slot + 1)));
			roster.Roster.push_back(entry);
		}
		std::vector<uint8_t> rosterPayload;
		NetProtocol::LobbyRosterStateMessage decodedRoster;
		Check(NetProtocol::ValidateLobbyRoster(roster) && NetProtocol::EncodeLobbyRosterPayload(roster, rosterPayload) && NetProtocol::DecodeLobbyRosterPayload(Bytes(rosterPayload), decodedRoster) && decodedRoster.TotalSlots == 4 && decodedRoster.MaxPlayers == 4 && decodedRoster.Revision == 1 && decodedRoster.Roster.size() == 4 && decodedRoster.Roster[1].Remote && decodedRoster.Roster[1].Human && decodedRoster.ActivityName == "Net Test", "LobbyRoster payload round-trips flags/selection/maxPlayers/16-slot-style roster");

		NetProtocol::LobbyRosterStateMessage badRoster = roster;
		badRoster.Roster[1].Slot = 0;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster) && !NetProtocol::EncodeLobbyRosterPayload(badRoster, rosterPayload), "LobbyRoster validation rejects duplicate slot coverage");
		badRoster = roster;
		badRoster.Roster[2].Remote = true;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects remote without human");
		badRoster = roster;
		badRoster.Roster[1].Team = 16;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects team >= 16");
		badRoster = roster;
		badRoster.Roster[1].PlayerName = std::string(25, 'A');
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects names > 24 UTF-8 bytes");
		badRoster = roster;
		badRoster.Roster[1].PlayerName = "   ";
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects whitespace-only player names");
		badRoster = roster;
		badRoster.Roster[2].Spectator = true;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects spectator without human");
		badRoster = roster;
		badRoster.MaxPlayers = 5;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects totalSlots/maxPlayers mismatch");
		badRoster = roster;
		badRoster.Roster[0].Human = false;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects host slot 0 not human");
		badRoster = roster;
		badRoster.Roster[0].Remote = true;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects remote host slot 0");
		badRoster = roster;
		badRoster.Roster[0].Spectator = true;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects spectator host slot 0");
		badRoster = roster;
		badRoster.Roster[0].Active = false;
		badRoster.Roster[0].Human = false;
		Check(!NetProtocol::ValidateLobbyRoster(badRoster), "LobbyRoster validation rejects inactive host slot 0");

		std::vector<uint8_t> badRosterPayload = rosterPayload;
		badRosterPayload[10] = 0x08; // unknown flags bit
		Check(!NetProtocol::DecodeLobbyRosterPayload(Bytes(badRosterPayload), decodedRoster), "LobbyRoster decode rejects unknown flags");
		badRosterPayload = rosterPayload;
		badRosterPayload.pop_back();
		Check(!NetProtocol::DecodeLobbyRosterPayload(Bytes(badRosterPayload), decodedRoster), "LobbyRoster decode rejects truncation");
		badRosterPayload = rosterPayload;
		badRosterPayload.push_back(0);
		Check(!NetProtocol::DecodeLobbyRosterPayload(Bytes(badRosterPayload), decodedRoster), "LobbyRoster decode rejects trailing bytes");
		badRosterPayload = rosterPayload;
		badRosterPayload[0] = 0;
		Check(!NetProtocol::DecodeLobbyRosterPayload(Bytes(badRosterPayload), decodedRoster), "LobbyRoster decode rejects bad magic");

		NetProtocol::LobbyClientUpdateMessage update;
		update.RequestedFlags = static_cast<uint8_t>(NetProtocol::c_LobbyUpdateReady | NetProtocol::c_LobbyUpdateTeam | NetProtocol::c_LobbyUpdateColor | NetProtocol::c_LobbyUpdateSpectator | NetProtocol::c_LobbyUpdateName);
		update.Ready = 1;
		update.Team = 2;
		update.ColorIndex = 0; // collides with host slot 0 color 0 -> resolves to lowest free (1)
		update.Spectator = 0;
		update.PlayerName = "Client1";
		std::vector<uint8_t> updatePayload;
		NetProtocol::LobbyClientUpdateMessage decodedUpdate;
		Check(NetProtocol::ValidateLobbyClientUpdate(update) && NetProtocol::EncodeLobbyClientUpdatePayload(update, updatePayload) && NetProtocol::DecodeLobbyClientUpdatePayload(Bytes(updatePayload), decodedUpdate) && decodedUpdate.Team == 2 && decodedUpdate.ColorIndex == 0 && decodedUpdate.Ready == 1, "LobbyClientUpdate payload round-trips requested fields");

		NetProtocol::LobbyRosterStateMessage applied = roster;
		NetProtocol::LobbyErrorReason applyError = NetProtocol::LobbyErrorReason::None;
		const bool appliedOk = NetProtocol::ApplyLobbyClientUpdate(applied, 1, update, applyError) && applied.Roster[1].ColorIndex == 1 && applied.Roster[1].Team == 2 && applied.Roster[1].Ready && applied.Roster[1].PlayerName == "Client1" && applied.Revision == roster.Revision + 1;
		Check(appliedOk, "ApplyLobbyClientUpdate applies client fields with color collision resolved to lowest free index and increments revision");
		applied = roster;
		update.ColorIndex = 5;
		Check(NetProtocol::ApplyLobbyClientUpdate(applied, 1, update, applyError) && applied.Roster[1].ColorIndex == 5, "ApplyLobbyClientUpdate keeps a free requested color");
		applied = roster;
		update.ColorIndex = 0;
		Check(!NetProtocol::ApplyLobbyClientUpdate(applied, 2, update, applyError) && applyError == NetProtocol::LobbyErrorReason::InvalidSlot && applied.Revision == roster.Revision, "ApplyLobbyClientUpdate rejects non-human slot without mutating roster");
		applied = roster;
		update.Team = 16;
		Check(!NetProtocol::ValidateLobbyClientUpdate(update) && !NetProtocol::ApplyLobbyClientUpdate(applied, 1, update, applyError) && applied.Roster[1].Team == roster.Roster[1].Team, "ApplyLobbyClientUpdate rejects team >= 16 without mutation");
		update.Team = 2;
		update.PlayerName = std::string("\xFF\xFE", 2);
		Check(!NetProtocol::ValidateLobbyClientUpdate(update), "ValidateLobbyClientUpdate rejects invalid UTF-8 names");
		update.PlayerName = "Client1";
		applied = roster;
		applied.Started = true;
		Check(!NetProtocol::ApplyLobbyClientUpdate(applied, 1, update, applyError) && applyError == NetProtocol::LobbyErrorReason::AlreadyStarted, "ApplyLobbyClientUpdate rejects changes after start requested (AlreadyStarted)");
		update.RequestedFlags = 0xFF;
		Check(!NetProtocol::ValidateLobbyClientUpdate(update), "ValidateLobbyClientUpdate rejects unknown requested flag bits");
		update.RequestedFlags = 0;
		update.PlayerName = "";
		Check(!NetProtocol::ValidateLobbyClientUpdate(update), "ValidateLobbyClientUpdate rejects RequestedFlags == 0");
		const uint8_t allUpdateFlags = static_cast<uint8_t>(NetProtocol::c_LobbyUpdateReady | NetProtocol::c_LobbyUpdateTeam | NetProtocol::c_LobbyUpdateColor | NetProtocol::c_LobbyUpdateSpectator | NetProtocol::c_LobbyUpdateName);
		update.RequestedFlags = allUpdateFlags;
		update.Ready = 1;
		update.Team = 2;
		update.ColorIndex = 0;
		update.Spectator = 0;
		update.PlayerName = "Client1";
		applied = roster;
		Check(!NetProtocol::ApplyLobbyClientUpdate(applied, 0, update, applyError) && applyError == NetProtocol::LobbyErrorReason::InvalidSlot && applied.Revision == roster.Revision && applied.Roster[0].PlayerName == roster.Roster[0].PlayerName, "ApplyLobbyClientUpdate rejects slot 0 host update without host authority");
		applied = roster;
		Check(NetProtocol::ApplyLobbyClientUpdate(applied, 0, update, applyError, true) && applied.Revision == roster.Revision + 1 && applied.Roster[0].Team == 2 && applied.Roster[0].PlayerName == "Client1", "ApplyLobbyClientUpdate accepts host-authority slot 0 update");
		NetProtocol::LobbyClientUpdateMessage noopUpdate;
		noopUpdate.RequestedFlags = allUpdateFlags;
		noopUpdate.Ready = roster.Roster[1].Ready ? 1 : 0;
		noopUpdate.Team = roster.Roster[1].Team;
		noopUpdate.ColorIndex = roster.Roster[1].ColorIndex;
		noopUpdate.Spectator = roster.Roster[1].Spectator ? 1 : 0;
		noopUpdate.PlayerName = roster.Roster[1].PlayerName;
		applied = roster;
		Check(NetProtocol::ValidateLobbyClientUpdate(noopUpdate) && NetProtocol::ApplyLobbyClientUpdate(applied, 1, noopUpdate, applyError) && applyError == NetProtocol::LobbyErrorReason::None && applied.Revision == roster.Revision && applied.Roster[1].Team == roster.Roster[1].Team, "ApplyLobbyClientUpdate treats a no-op update as unchanged without revision bump");
		std::vector<uint8_t> badUpdatePayload = updatePayload;
		badUpdatePayload.pop_back();
		Check(!NetProtocol::DecodeLobbyClientUpdatePayload(Bytes(badUpdatePayload), decodedUpdate), "LobbyClientUpdate decode rejects truncation");
		badUpdatePayload = updatePayload;
		badUpdatePayload.push_back(0);
		Check(!NetProtocol::DecodeLobbyClientUpdatePayload(Bytes(badUpdatePayload), decodedUpdate), "LobbyClientUpdate decode rejects trailing bytes");

		NetProtocol::LobbyErrorMessage lobbyError;
		lobbyError.Reason = NetProtocol::LobbyErrorReason::InvalidTeam;
		lobbyError.Detail = "bad team";
		std::vector<uint8_t> lobbyErrorPayload;
		NetProtocol::LobbyErrorMessage decodedLobbyError;
		Check(NetProtocol::EncodeLobbyErrorPayload(lobbyError, lobbyErrorPayload) && NetProtocol::DecodeLobbyErrorPayload(Bytes(lobbyErrorPayload), decodedLobbyError) && decodedLobbyError.Reason == NetProtocol::LobbyErrorReason::InvalidTeam && decodedLobbyError.Detail == "bad team", "LobbyError payload round-trips typed reason and detail");
		std::vector<uint8_t> badLobbyError = lobbyErrorPayload;
		badLobbyError[6] = 0xFF;
		Check(!NetProtocol::DecodeLobbyErrorPayload(Bytes(badLobbyError), decodedLobbyError), "LobbyError decode rejects unknown reason");
		lobbyError.Reason = NetProtocol::LobbyErrorReason::Count;
		Check(!NetProtocol::EncodeLobbyErrorPayload(lobbyError, lobbyErrorPayload), "LobbyError encode rejects out-of-range reason");

		NetProtocol::DiscoveryResponse discovery;
		discovery.Flags = 0x01;
		discovery.PlayerCount = 2;
		discovery.MaxPlayers = 4;
		discovery.GamePort = 47600;
		discovery.GameVersion = c_VersionString;
		discovery.HostName = "Host";
		discovery.ActivityType = "NetGameActivity";
		discovery.ActivityName = "Net Test";
		discovery.ScenarioName = "Net Test Arena";
		std::vector<uint8_t> discoveryPayload;
		NetProtocol::DiscoveryResponse decodedDiscovery;
		Check(NetProtocol::EncodeDiscoveryResponsePayload(discovery, discoveryPayload) && discoveryPayload.size() <= NetProtocol::c_MaxDiscoveryResponseBytes && NetProtocol::DecodeDiscoveryResponsePayload(Bytes(discoveryPayload), decodedDiscovery) && decodedDiscovery.Flags == 1 && decodedDiscovery.PlayerCount == 2 && decodedDiscovery.MaxPlayers == 4 && decodedDiscovery.GamePort == 47600 && decodedDiscovery.HostName == "Host" && decodedDiscovery.ActivityName == "Net Test" && decodedDiscovery.ModManifestDigest == NetProtocol::ModManifestDigest{}, "DiscoveryResponse payload round-trips bounded host summary");
		discovery.Flags = 2;
		Check(!NetProtocol::EncodeDiscoveryResponsePayload(discovery, discoveryPayload), "DiscoveryResponse encode rejects unknown flags");
		discovery.Flags = 0;
		discovery.PlayerCount = 5;
		Check(!NetProtocol::EncodeDiscoveryResponsePayload(discovery, discoveryPayload), "DiscoveryResponse encode rejects playerCount > maxPlayers");
		discovery.PlayerCount = 1;
		discovery.GamePort = 0;
		Check(!NetProtocol::EncodeDiscoveryResponsePayload(discovery, discoveryPayload), "DiscoveryResponse encode rejects zero game port");
		discovery.GamePort = 47600;
		Check(NetProtocol::EncodeDiscoveryResponsePayload(discovery, discoveryPayload), "DiscoveryResponse encode accepts valid summary");
		std::vector<uint8_t> truncatedDiscovery = discoveryPayload;
		truncatedDiscovery.pop_back();
		Check(!NetProtocol::DecodeDiscoveryResponsePayload(Bytes(truncatedDiscovery), decodedDiscovery), "DiscoveryResponse decode rejects truncation");
		std::vector<uint8_t> trailingDiscovery = discoveryPayload;
		trailingDiscovery.push_back(0);
		Check(!NetProtocol::DecodeDiscoveryResponsePayload(Bytes(trailingDiscovery), decodedDiscovery), "DiscoveryResponse decode rejects trailing bytes");

		std::vector<uint8_t> queryPacket;
		NetProtocol::UdpHeader queryHeader;
		const uint8_t* queryPayload = nullptr;
		size_t queryPayloadSize = 0;
		const bool queryOk = NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery), 0x12345678U, nullptr, 0, queryPacket) && NetProtocol::DecodeUdpPacket(Bytes(queryPacket), queryHeader, queryPayload, queryPayloadSize) && queryHeader.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery) && queryHeader.SessionToken == 0x12345678U && queryPayloadSize == 0;
		Check(queryOk, "DiscoveryQuery UDP packet carries nonce token with empty payload");
		std::vector<uint8_t> responsePacket;
		NetProtocol::UdpHeader responseHeader;
		const bool responsePacketOk = NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse), 0x12345678U, discoveryPayload.data(), discoveryPayload.size(), responsePacket) && NetProtocol::DecodeUdpPacket(Bytes(responsePacket), responseHeader, queryPayload, queryPayloadSize) && responseHeader.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse) && queryPayloadSize == discoveryPayload.size();
		Check(responsePacketOk, "DiscoveryResponse UDP packet encodes bounded payload with echoed nonce");
	}

	void TestPhase7Hardening() {
		// New message IDs live in the 0x0400 match-control range, outside legacy and previously used IDs.
		const bool knownPhase7Ids = NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::BundleNack)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::SlotControlOrder)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlOrder)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlRequest)) && NetProtocol::IsKnownMessageType(static_cast<uint16_t>(NetProtocol::MessageType::OrderAck)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::BundleNack)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::SlotControlOrder)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlOrder)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::MatchControlRequest)) && NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::OrderAck)) && !NetProtocol::IsMatchControlMessageType(static_cast<uint16_t>(NetProtocol::MessageType::Ping)) && !NetProtocol::IsKnownMessageType(0x0408) && !NetProtocol::IsKnownMessageType(0x04FF);
		Check(knownPhase7Ids, "Phase 7 message IDs 0x0410-0x0414 are known match-control IDs; 0x0408/0x04FF remain rejected");

		NetProtocol::BundleNackMessage nack;
		nack.FirstTick = 100;
		nack.LastTick = 108;
		nack.Slot = 3;
		nack.Reserved = 0;
		std::vector<uint8_t> nackPayload;
		NetProtocol::BundleNackMessage decodedNack;
		const bool nackOk = NetProtocol::EncodeBundleNackPayload(nack, nackPayload) && nackPayload.size() == 12 && NetProtocol::DecodeBundleNackPayload(Bytes(nackPayload), decodedNack) && decodedNack.FirstTick == 100 && decodedNack.LastTick == 108 && decodedNack.Slot == 3;
		Check(nackOk, "BundleNack payload round-trips 12-byte bounded range");
		std::vector<uint8_t> badNack = nackPayload;
		badNack.pop_back();
		Check(!NetProtocol::DecodeBundleNackPayload(Bytes(badNack), decodedNack), "BundleNack decode rejects truncation");
		badNack = nackPayload;
		badNack.push_back(0);
		Check(!NetProtocol::DecodeBundleNackPayload(Bytes(badNack), decodedNack), "BundleNack decode rejects trailing bytes");
		nack.FirstTick = 20;
		nack.LastTick = 10;
		Check(!NetProtocol::EncodeBundleNackPayload(nack, nackPayload), "BundleNack encode rejects firstTick > lastTick");
		nack.FirstTick = 0;
		nack.LastTick = NetProtocol::c_NackMaxRangeTicks;
		Check(!NetProtocol::EncodeBundleNackPayload(nack, nackPayload), "BundleNack encode rejects span >= c_NackMaxRangeTicks");
		nack.LastTick = 1;
		nack.Slot = 16;
		Check(!NetProtocol::EncodeBundleNackPayload(nack, nackPayload), "BundleNack encode rejects slot >= 16");

		NetProtocol::SlotControlOrderMessage slotOrder;
		slotOrder.EffectiveTick = 1234;
		slotOrder.Slot = 5;
		slotOrder.Mode = static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
		slotOrder.Reason = static_cast<uint8_t>(NetProtocol::SlotControlReason::GraceTimeout);
		slotOrder.OrderSequence = 7;
		std::vector<uint8_t> slotOrderPayload;
		NetProtocol::SlotControlOrderMessage decodedSlotOrder;
		const bool slotOrderOk = NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotOrderPayload) && slotOrderPayload.size() == 12 && NetProtocol::DecodeSlotControlOrderPayload(Bytes(slotOrderPayload), decodedSlotOrder) && decodedSlotOrder.EffectiveTick == 1234 && decodedSlotOrder.Slot == 5 && decodedSlotOrder.Mode == static_cast<uint8_t>(NetProtocol::SlotControlMode::AI) && decodedSlotOrder.Reason == static_cast<uint8_t>(NetProtocol::SlotControlReason::GraceTimeout) && decodedSlotOrder.OrderSequence == 7;
		Check(slotOrderOk, "SlotControlOrder payload round-trips effective tick, slot, mode, reason, sequence");
		slotOrder.OrderSequence = 0;
		Check(!NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotOrderPayload), "SlotControlOrder encode rejects zero idempotency sequence");
		slotOrder.OrderSequence = 7;
		slotOrder.Mode = 3;
		Check(!NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotOrderPayload), "SlotControlOrder encode rejects unknown mode");
		slotOrder.Mode = static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
		slotOrder.Slot = 16;
		Check(!NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotOrderPayload), "SlotControlOrder encode rejects slot >= 16");
		slotOrder.Slot = 0;
		Check(!NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotOrderPayload), "SlotControlOrder encode rejects slot 0 (host stays human)");
		std::vector<uint8_t> badSlotOrder = slotOrderPayload;
		badSlotOrder.pop_back();
		Check(!NetProtocol::DecodeSlotControlOrderPayload(Bytes(badSlotOrder), decodedSlotOrder), "SlotControlOrder decode rejects truncation");
		std::vector<uint8_t> slotZeroOrder;
		slotOrder.Slot = 5;
		Check(NetProtocol::EncodeSlotControlOrderPayload(slotOrder, slotZeroOrder) && slotZeroOrder.size() == 12, "SlotControlOrder encode accepts valid slot 5");
		slotZeroOrder[4] = 0; // slot field offset after u32 effectiveTick
		Check(!NetProtocol::DecodeSlotControlOrderPayload(Bytes(slotZeroOrder), decodedSlotOrder), "SlotControlOrder decode rejects slot 0 (host stays human)");

		NetProtocol::MatchControlOrderMessage matchOrder;
		matchOrder.EffectiveTick = 600;
		matchOrder.Action = static_cast<uint8_t>(NetProtocol::MatchControlAction::Pause);
		matchOrder.SourceSlot = 1;
		matchOrder.OrderSequence = 9;
		std::vector<uint8_t> matchOrderPayload;
		NetProtocol::MatchControlOrderMessage decodedMatchOrder;
		const bool matchOrderOk = NetProtocol::EncodeMatchControlOrderPayload(matchOrder, matchOrderPayload) && matchOrderPayload.size() == 12 && NetProtocol::DecodeMatchControlOrderPayload(Bytes(matchOrderPayload), decodedMatchOrder) && decodedMatchOrder.EffectiveTick == 600 && decodedMatchOrder.Action == static_cast<uint8_t>(NetProtocol::MatchControlAction::Pause) && decodedMatchOrder.SourceSlot == 1 && decodedMatchOrder.OrderSequence == 9;
		Check(matchOrderOk, "MatchControlOrder payload round-trips effective tick, action, source slot, sequence");
		matchOrder.Action = 4;
		Check(!NetProtocol::EncodeMatchControlOrderPayload(matchOrder, matchOrderPayload), "MatchControlOrder encode rejects unknown action");
		matchOrder.Action = static_cast<uint8_t>(NetProtocol::MatchControlAction::Resume);
		matchOrder.Reserved = 1;
		Check(!NetProtocol::EncodeMatchControlOrderPayload(matchOrder, matchOrderPayload), "MatchControlOrder encode rejects non-zero reserved");
		std::vector<uint8_t> badMatchOrder = matchOrderPayload;
		badMatchOrder.resize(11);
		Check(!NetProtocol::DecodeMatchControlOrderPayload(Bytes(badMatchOrder), decodedMatchOrder), "MatchControlOrder decode rejects truncation");

		NetProtocol::MatchControlRequestMessage request;
		request.Action = static_cast<uint8_t>(NetProtocol::MatchControlAction::Surrender);
		request.Slot = 2;
		request.ClientSequence = 3;
		std::vector<uint8_t> requestPayload;
		NetProtocol::MatchControlRequestMessage decodedRequest;
		const bool requestOk = NetProtocol::EncodeMatchControlRequestPayload(request, requestPayload) && requestPayload.size() == 8 && NetProtocol::DecodeMatchControlRequestPayload(Bytes(requestPayload), decodedRequest) && decodedRequest.Action == request.Action && decodedRequest.Slot == 2 && decodedRequest.ClientSequence == 3;
		Check(requestOk, "MatchControlRequest payload round-trips request fields");
		request.ClientSequence = 0;
		Check(!NetProtocol::EncodeMatchControlRequestPayload(request, requestPayload), "MatchControlRequest encode rejects zero sequence");
		request.ClientSequence = 3;
		request.Reserved = 1;
		Check(!NetProtocol::EncodeMatchControlRequestPayload(request, requestPayload), "MatchControlRequest encode rejects non-zero reserved");

		NetProtocol::OrderAckMessage ack;
		ack.OrderSequence = 9;
		ack.Kind = static_cast<uint8_t>(NetProtocol::OrderKind::MatchControl);
		ack.Slot = 1;
		std::vector<uint8_t> ackPayload;
		NetProtocol::OrderAckMessage decodedAck;
		const bool ackOk = NetProtocol::EncodeOrderAckPayload(ack, ackPayload) && ackPayload.size() == 8 && NetProtocol::DecodeOrderAckPayload(Bytes(ackPayload), decodedAck) && decodedAck.OrderSequence == 9 && decodedAck.Kind == static_cast<uint8_t>(NetProtocol::OrderKind::MatchControl) && decodedAck.Slot == 1;
		Check(ackOk, "OrderAck payload round-trips sequence, kind and slot");
		ack.Kind = 0;
		Check(!NetProtocol::EncodeOrderAckPayload(ack, ackPayload), "OrderAck encode rejects unknown kind");
		ack.Kind = static_cast<uint8_t>(NetProtocol::OrderKind::SlotControl);
		ack.OrderSequence = 0;
		Check(!NetProtocol::EncodeOrderAckPayload(ack, ackPayload), "OrderAck encode rejects zero sequence");

		Check(NetProtocol::ComputeOrderEffectiveTick(100, 2) == 102 && NetProtocol::IsOrderEffectiveTickInWindow(101, 100, 64) && !NetProtocol::IsOrderEffectiveTickInWindow(99, 100, 64) && !NetProtocol::IsOrderEffectiveTickInWindow(200, 100, 64) && std::string(NetProtocol::SlotControlModeName(NetProtocol::SlotControlMode::AI)) == "AI" && std::string(NetProtocol::SlotControlModeName(NetProtocol::SlotControlMode::NoInput)) == "NoInput" && std::string(NetProtocol::MatchControlActionName(NetProtocol::MatchControlAction::End)) == "End", "order effective tick window and name helpers are deterministic and integer-only");
		Check(NetProtocol::EvaluateOrderBarrier(0x0002, 0x0002, 0, 5000) == NetProtocol::OrderBarrierDecision::Apply && NetProtocol::EvaluateOrderBarrier(0x0000, 0x0000, 0, 5000) == NetProtocol::OrderBarrierDecision::Apply && NetProtocol::EvaluateOrderBarrier(0x0000, 0x0002, 4999999ULL, 5000) == NetProtocol::OrderBarrierDecision::Wait && NetProtocol::EvaluateOrderBarrier(0x0000, 0x0002, 5000000ULL, 5000) == NetProtocol::OrderBarrierDecision::Timeout && NetProtocol::EvaluateOrderBarrier(0x0002, 0x0003, 9000000ULL, 5000) == NetProtocol::OrderBarrierDecision::Timeout, "order barrier helper applies only on full acks and reports timeout instead of proceeding");

		NetProtocol::StartConfigMessage startConfig;
		startConfig.Magic = NetProtocol::c_ProtocolMagic;
		startConfig.ProtocolVersion = NetProtocol::c_ProtocolVersion;
		startConfig.DelayTicks = 2;
		startConfig.TotalSlots = 2;
		SimConfig simConfig;
		simConfig.SeedOffset = 0x12345678U;
		simConfig.Normalize();
		startConfig.MatchSimConfig = simConfig;
		startConfig.Seed = simConfig.SeedOffset;
		startConfig.MatchStartTick = 0;
		startConfig.ActivityType = "NetGameActivity";
		startConfig.ActivityName = "Net Test";
		startConfig.ScenarioName = "Net Test Arena";
		NetProtocol::RosterEntry hostEntry;
		hostEntry.Slot = 0;
		hostEntry.Active = true;
		hostEntry.Human = true;
		hostEntry.Remote = false;
		hostEntry.PlayerName = "Host";
		NetProtocol::RosterEntry clientEntry;
		clientEntry.Slot = 1;
		clientEntry.Active = true;
		clientEntry.Human = true;
		clientEntry.Remote = true;
		clientEntry.Team = 1;
		clientEntry.ColorIndex = 1;
		clientEntry.PlayerName = "Client";
		startConfig.Roster = {hostEntry, clientEntry};
		NetProtocol::InputLogHeader logHeader;
		logHeader.StartConfig = startConfig;
		logHeader.TotalTicks = 0;
		std::vector<uint8_t> headerBytes;
		Check(NetProtocol::EncodeInputLogHeader(logHeader, headerBytes), "InputLog header encodes fixed config header");
		NetProtocol::InputLogHeader decodedLogHeader;
		size_t consumed = 0;
		const bool logHeaderOk = NetProtocol::DecodeInputLogHeader(Bytes(headerBytes), decodedLogHeader, consumed) && consumed == headerBytes.size() && decodedLogHeader.StartConfig.Seed == simConfig.SeedOffset && decodedLogHeader.StartConfig.DelayTicks == 2 && decodedLogHeader.StartConfig.TotalSlots == 2 && decodedLogHeader.StartConfig.Roster.size() == 2 && decodedLogHeader.StartConfig.ActivityName == "Net Test";
		Check(logHeaderOk, "InputLog header round-trips StartConfig, seed, roster and exact consumed size");
		std::vector<uint8_t> badHeader = headerBytes;
		badHeader[0] = 0;
		Check(!NetProtocol::DecodeInputLogHeader(Bytes(badHeader), decodedLogHeader, consumed), "InputLog header rejects bad magic");
		badHeader = headerBytes;
		badHeader.resize(headerBytes.size() - 1);
		Check(!NetProtocol::DecodeInputLogHeader(Bytes(badHeader), decodedLogHeader, consumed), "InputLog header rejects truncation");
		headerBytes.push_back(0xAA);
		Check(NetProtocol::DecodeInputLogHeader(Bytes(headerBytes), decodedLogHeader, consumed) && consumed == headerBytes.size() - 1, "InputLog header decodes with chunk bytes following");

		NetProtocol::InputLogRecordType recordType = NetProtocol::InputLogRecordType::OrderedBundle;
		std::vector<uint8_t> samplePayload(40, 0x5A);
		std::vector<uint8_t> recordBytes;
		uint8_t decodedType = 0;
		uint16_t decodedLength = 0;
		size_t recordHeaderBytes = 0;
		const bool recordOk = NetProtocol::EncodeInputLogRecord(recordType, samplePayload.data(), samplePayload.size(), recordBytes) && NetProtocol::DecodeInputLogRecordHeader(Bytes(recordBytes), decodedType, decodedLength, recordHeaderBytes) && decodedType == static_cast<uint8_t>(recordType) && decodedLength == samplePayload.size() && recordHeaderBytes == 3;
		Check(recordOk, "InputLog record header round-trips type and bounded payload length");
		Check(!NetProtocol::EncodeInputLogRecord(static_cast<NetProtocol::InputLogRecordType>(99), samplePayload.data(), samplePayload.size(), recordBytes), "InputLog record encode rejects unknown type");
		const uint8_t badRecordHeader[3] = {1, 0xFF, 0xFF};
		Check(!NetProtocol::DecodeInputLogRecordHeader(std::span<const uint8_t>(badRecordHeader, 3), decodedType, decodedLength, recordHeaderBytes), "InputLog record header rejects payload over cap");
		const std::vector<uint8_t> maxRecordPayload(NetProtocol::c_MaxInputLogRecordBytes, 0x33);
		const std::vector<uint8_t> overRecordPayload(NetProtocol::c_MaxInputLogRecordBytes + 1, 0x33);
		Check(NetProtocol::EncodeInputLogRecord(NetProtocol::InputLogRecordType::OrderedBundle, maxRecordPayload.data(), maxRecordPayload.size(), recordBytes) && recordBytes.size() == 3 + NetProtocol::c_MaxInputLogRecordBytes && !NetProtocol::EncodeInputLogRecord(NetProtocol::InputLogRecordType::OrderedBundle, overRecordPayload.data(), overRecordPayload.size(), recordBytes), "InputLog record encode enforces the 2048-byte payload cap exactly");
		Check(!NetProtocol::DecodeInputLogRecordHeader(std::span<const uint8_t>(recordBytes.data(), 2), decodedType, decodedLength, recordHeaderBytes) && !NetProtocol::DecodeInputLogRecordHeader(std::span<const uint8_t>(), decodedType, decodedLength, recordHeaderBytes), "InputLog record header rejects truncated/empty headers");

		NetProtocol::InputLogChecksumRecord checksumRecord;
		checksumRecord.Tick = 60;
		checksumRecord.Hash = 0x1122334455667788ULL;
		std::vector<uint8_t> checksumPayload;
		NetProtocol::InputLogChecksumRecord decodedChecksum;
		Check(NetProtocol::EncodeInputLogChecksumRecord(checksumRecord, checksumPayload) && NetProtocol::DecodeInputLogChecksumRecord(Bytes(checksumPayload), decodedChecksum) && decodedChecksum.Tick == 60 && decodedChecksum.Hash == checksumRecord.Hash, "InputLog checksum record round-trips tick/hash");
		checksumRecord.Tick = 61;
		Check(!NetProtocol::EncodeInputLogChecksumRecord(checksumRecord, checksumPayload), "InputLog checksum record rejects non-cadence tick");
		NetProtocol::InputLogEndRecord endRecord;
		endRecord.FinalTick = 600;
		endRecord.FinalHash = 0xAABBCCDDEEFF0011ULL;
		std::vector<uint8_t> endPayload;
		NetProtocol::InputLogEndRecord decodedEnd;
		Check(NetProtocol::EncodeInputLogEndRecord(endRecord, endPayload) && NetProtocol::DecodeInputLogEndRecord(Bytes(endPayload), decodedEnd) && decodedEnd.FinalTick == 600 && decodedEnd.FinalHash == endRecord.FinalHash, "InputLog end record round-trips final tick/hash");

		std::vector<uint8_t> chunkData;
		for (int index = 0; index < 200; ++index) {
			chunkData.push_back(static_cast<uint8_t>(index % 7));
		}
		for (int index = 0; index < 100; ++index) {
			chunkData.push_back(0x42);
		}
		std::vector<uint8_t> compressed;
		std::vector<uint8_t> decompressed;
		const bool rleOk = NetProtocol::CompressInputLogChunkRle(chunkData.data(), chunkData.size(), compressed) && compressed.size() < chunkData.size() && compressed.size() <= NetProtocol::c_InputLogMaxStoredChunkBytes && NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(compressed.data(), compressed.size()), chunkData.size(), decompressed) && decompressed == chunkData;
		Check(rleOk, "InputLog RLE chunk compresses and decompresses byte-identically within bounds");
		Check(!NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(compressed.data(), compressed.size()), chunkData.size() + 1, decompressed), "InputLog RLE decompress rejects wrong expected size");
		Check(!NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(compressed.data(), compressed.size() - 1), chunkData.size(), decompressed), "InputLog RLE decompress rejects truncated compressed data");
		std::vector<uint8_t> chunkHeader;
		bool chunkCompressed = false;
		uint32_t chunkUncompressed = 0;
		uint32_t chunkStored = 0;
		const bool chunkHeaderOk = NetProtocol::EncodeInputLogChunkHeader(true, static_cast<uint32_t>(chunkData.size()), static_cast<uint32_t>(compressed.size()), chunkHeader) && chunkHeader.size() == NetProtocol::c_InputLogChunkHeaderBytes && chunkHeader.size() == 16 && NetProtocol::DecodeInputLogChunkHeader(Bytes(chunkHeader), chunkCompressed, chunkUncompressed, chunkStored) && chunkCompressed && chunkUncompressed == chunkData.size() && chunkStored == compressed.size();
		Check(chunkHeaderOk, "InputLog chunk header round-trips flags and bounded sizes (16-byte header)");
		Check(!NetProtocol::EncodeInputLogChunkHeader(true, static_cast<uint32_t>(NetProtocol::c_InputLogMaxChunkUncompressedBytes + 1), 10, chunkHeader), "InputLog chunk header rejects oversized uncompressed size");
		std::vector<uint8_t> shortChunkHeader;
		Check(NetProtocol::EncodeInputLogChunkHeader(false, 4, 4, shortChunkHeader) && shortChunkHeader.size() == 16, "InputLog chunk header encodes exactly 16 bytes");
		shortChunkHeader.pop_back();
		Check(!NetProtocol::DecodeInputLogChunkHeader(Bytes(shortChunkHeader), chunkCompressed, chunkUncompressed, chunkStored), "InputLog chunk header decode rejects 15-byte truncated headers");

		// RLE edges: single byte, maximal run (4096 same bytes), incompressible alternating bytes, invalid streams.
		const std::vector<uint8_t> oneByte = {0x7A};
		std::vector<uint8_t> oneCompressed;
		std::vector<uint8_t> oneOut;
		const bool oneRleOk = NetProtocol::CompressInputLogChunkRle(oneByte.data(), oneByte.size(), oneCompressed) && !oneCompressed.empty() && NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(oneCompressed.data(), oneCompressed.size()), 1, oneOut) && oneOut == oneByte;
		Check(oneRleOk, "InputLog RLE handles a single-byte chunk");
		const std::vector<uint8_t> maxRun(NetProtocol::c_InputLogMaxChunkUncompressedBytes, 0x5A);
		std::vector<uint8_t> maxRunCompressed;
		std::vector<uint8_t> maxRunOut;
		const bool maxRunOk = NetProtocol::CompressInputLogChunkRle(maxRun.data(), maxRun.size(), maxRunCompressed) && maxRunCompressed.size() <= NetProtocol::c_InputLogMaxStoredChunkBytes && maxRunCompressed.size() < maxRun.size() && NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(maxRunCompressed.data(), maxRunCompressed.size()), maxRun.size(), maxRunOut) && maxRunOut == maxRun;
		Check(maxRunOk, "InputLog RLE compresses/decompresses a maximal 4096-byte run within bounds");
		std::vector<uint8_t> alternating(NetProtocol::c_InputLogMaxChunkUncompressedBytes);
		for (size_t index = 0; index < alternating.size(); ++index) {
			alternating[index] = static_cast<uint8_t>((index & 1U) != 0 ? 0xA5U : 0x5AU);
		}
		std::vector<uint8_t> alternatingCompressed;
		std::vector<uint8_t> alternatingOut;
		const bool alternatingOk = NetProtocol::CompressInputLogChunkRle(alternating.data(), alternating.size(), alternatingCompressed) && alternatingCompressed.size() <= NetProtocol::c_InputLogMaxStoredChunkBytes && NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(alternatingCompressed.data(), alternatingCompressed.size()), alternating.size(), alternatingOut) && alternatingOut == alternating;
		Check(alternatingOk, "InputLog RLE compresses/decompresses incompressible alternating 4096-byte data");
		Check(!NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(), 0, alternatingOut) && !NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(), 1, alternatingOut), "InputLog RLE rejects empty compressed data and zero expected size");
		const std::vector<uint8_t> truncatedRun = {0xFF}; // repeat marker with missing value byte
		Check(!NetProtocol::DecompressInputLogChunkRle(std::span<const uint8_t>(truncatedRun.data(), truncatedRun.size()), 2, alternatingOut), "InputLog RLE rejects truncated repeat control bytes");
		Check(!NetProtocol::CompressInputLogChunkRle(nullptr, 1, alternatingCompressed) && !NetProtocol::CompressInputLogChunkRle(maxRun.data(), 0, alternatingCompressed) && !NetProtocol::CompressInputLogChunkRle(maxRun.data(), NetProtocol::c_InputLogMaxChunkUncompressedBytes + 1, alternatingCompressed), "InputLog RLE compress rejects null/empty/oversize chunks");
	}

	void TestPhase7FuzzVectors() {
		// Bounded deterministic fuzz: mutate frame/udp/message bytes; decoders must fail closed without crash/hang.
		uint32_t state = 0x7F4A7C15U;
		auto next = [&state]() {
			state = 1664525U * state + 1013904223U;
			return state;
		};
		const size_t iterations = 2048;
		bool allBounded = true;
		for (size_t iteration = 0; iteration < iterations; ++iteration) {
			const size_t length = static_cast<size_t>(next() % 96U);
			std::vector<uint8_t> bytes(length);
			for (size_t index = 0; index < length; ++index) {
				bytes[index] = static_cast<uint8_t>(next() & 0xFFU);
			}
			if (length >= 4) {
				if ((iteration & 3U) == 0) {
					bytes[0] = static_cast<uint8_t>(NetProtocol::c_ProtocolMagic & 0xFFU);
					bytes[1] = static_cast<uint8_t>((NetProtocol::c_ProtocolMagic >> 8) & 0xFFU);
					bytes[2] = static_cast<uint8_t>((NetProtocol::c_ProtocolMagic >> 16) & 0xFFU);
					bytes[3] = static_cast<uint8_t>((NetProtocol::c_ProtocolMagic >> 24) & 0xFFU);
				}
			}
			NetProtocol::BundleNackMessage nack;
			NetProtocol::SlotControlOrderMessage slotOrder;
			NetProtocol::MatchControlOrderMessage matchOrder;
			NetProtocol::MatchControlRequestMessage request;
			NetProtocol::OrderAckMessage ack;
			NetProtocol::InputBundle bundle;
			NetProtocol::HandshakeRequest handshake;
			NetProtocol::StartConfigMessage startConfig;
			NetProtocol::ChatSendMessage chatSend;
			NetProtocol::LobbyRosterStateMessage roster;
			NetProtocol::DiscoveryResponse discovery;
			NetProtocol::UdpHeader udpHeader;
			NetProtocol::InputLogHeader logHeader;
			NetProtocol::InputLogChecksumRecord checksumRecord;
			NetProtocol::InputLogEndRecord endRecord;
			size_t logConsumed = 0;
			uint8_t inputLogRecordType = 0;
			uint16_t inputLogRecordLength = 0;
			size_t inputLogRecordHeaderBytes = 0;
			bool chunkCompressed = false;
			uint32_t chunkUncompressedSize = 0;
			uint32_t chunkStoredSize = 0;
			std::vector<uint8_t> fuzzCompressed;
			std::vector<uint8_t> fuzzDecompressed;
			const uint8_t* payloadPtr = nullptr;
			size_t payloadSize = 0;
			uint16_t frameType = 0;
			uint32_t frameLength = 0;
			(void)NetProtocol::DecodeInputLogHeader(Bytes(bytes), logHeader, logConsumed);
			(void)NetProtocol::DecodeInputLogRecordHeader(Bytes(bytes), inputLogRecordType, inputLogRecordLength, inputLogRecordHeaderBytes);
			(void)NetProtocol::DecodeInputLogChunkHeader(Bytes(bytes), chunkCompressed, chunkUncompressedSize, chunkStoredSize);
			(void)NetProtocol::DecodeInputLogChecksumRecord(Bytes(bytes), checksumRecord);
			(void)NetProtocol::DecodeInputLogEndRecord(Bytes(bytes), endRecord);
			if (chunkUncompressedSize > NetProtocol::c_InputLogMaxChunkUncompressedBytes || chunkStoredSize > NetProtocol::c_InputLogMaxStoredChunkBytes || inputLogRecordLength > NetProtocol::c_MaxInputLogRecordBytes) {
				allBounded = false;
			}
			(void)NetProtocol::DecompressInputLogChunkRle(Bytes(bytes), static_cast<size_t>(next() % 5000U), fuzzDecompressed);
			if (NetProtocol::CompressInputLogChunkRle(bytes.data(), bytes.size(), fuzzCompressed) && fuzzCompressed.size() > NetProtocol::c_InputLogMaxStoredChunkBytes) {
				allBounded = false;
			}
			(void)NetProtocol::DecodeBundleNackPayload(Bytes(bytes), nack);
			(void)NetProtocol::DecodeSlotControlOrderPayload(Bytes(bytes), slotOrder);
			(void)NetProtocol::DecodeMatchControlOrderPayload(Bytes(bytes), matchOrder);
			(void)NetProtocol::DecodeMatchControlRequestPayload(Bytes(bytes), request);
			(void)NetProtocol::DecodeOrderAckPayload(Bytes(bytes), ack);
			(void)NetProtocol::DecodeInputBundlePayload(Bytes(bytes), bundle);
			(void)NetProtocol::DecodeHandshakeRequestPayload(Bytes(bytes), handshake);
			(void)NetProtocol::DecodeStartConfigPayload(Bytes(bytes), startConfig);
			(void)NetProtocol::DecodeChatSendPayload(Bytes(bytes), chatSend);
			(void)NetProtocol::DecodeLobbyRosterPayload(Bytes(bytes), roster);
			(void)NetProtocol::DecodeDiscoveryResponsePayload(Bytes(bytes), discovery);
			(void)NetProtocol::DecodeUdpPacket(Bytes(bytes), udpHeader, payloadPtr, payloadSize);
			(void)NetProtocol::DecodeFrameHeader(bytes.data(), bytes.size(), frameType, frameLength);
			if (payloadSize > NetProtocol::c_MaxUdpPayloadBytes || frameLength > NetProtocol::c_MaxMessagePayloadBytes) {
				allBounded = false;
			}
		}
		Check(allBounded, "Phase 7 bounded fuzz vectors (2048 malformed/truncated/oversize/unknown-ID inputs) decode without crash or unbounded allocation");
	}

	void TestNetLogAndAutoPing() {
		Check(NetLog::SanitizeValue("a\nb\tc\r", 96) == "a_b_c_" && NetLog::SanitizeValue(std::string(200, 'x'), 16).size() == 16, "NetLog SanitizeValue strips controls and truncates to maxBytes");
		Check(NetLog::RedactValue("password", "hunter2") == "<redacted>" && NetLog::RedactValue("token", "abc") == "<redacted>" && NetLog::RedactValue("chat", "hello") == "<redacted>" && NetLog::RedactValue("detail", "ok value") == "ok_value", "NetLog RedactValue redacts sensitive keys and sanitizes safe values");
		Check(NetLog::RedactValue("host_auth", "password") == "password" && NetLog::RedactValue("host_auth", "unauthenticated") == "unauthenticated" && NetLog::RedactValue("host_auth", "none") == "none" && NetLog::RedactValue("auth", "auth-secret") == "<redacted>" && NetLog::RedactValue("auth_proof", "proof-secret") == "<redacted>" && NetLog::RedactValue("secret", "s3cr3t") == "<redacted>" && NetLog::RedactValue("key", "key-material") == "<redacted>", "NetLog RedactValue logs the non-secret host_auth status field verbatim and keeps auth/secret/key redacted");
		const std::string formatted = NetLog::FormatLine(7, "state", "password=secret detail=ok\nline", 1234);
		std::string manyFields;
		for (int index = 0; index < 80; ++index) {
			manyFields += "detail=0123456789abcdef ";
		}
		const std::string longFormatted = NetLog::FormatLine(7, "state", manyFields, 1234);
		Check(formatted.find("secret") == std::string::npos && formatted.find("password=<redacted>") != std::string::npos && formatted.find('\n') == std::string::npos && formatted.size() <= NetProtocol::c_NetLogMaxLineBytes && longFormatted.size() <= NetProtocol::c_NetLogMaxLineBytes && longFormatted.find('\n') == std::string::npos, "NetLog FormatLine redacts raw key=value fields and caps lines at 512 bytes");

		NetLog& log = NetLog::Instance();
		const auto tempDir = std::filesystem::temp_directory_path();
		const std::string unique = std::to_string(static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
		const std::filesystem::path invalidPath = tempDir / ("cccp-netselftest-missing-" + unique) / "net.log";
		log.Configure(invalidPath.string(), false, 256);
		const bool invalidSafe = !log.IsFileEnabled();
		log.Log(0, "test", "password=secret token=abc");
		log.Shutdown();
		Check(invalidSafe, "NetLog Configure with an invalid path fails closed without crashing");

		const std::filesystem::path logPath = tempDir / ("cccp-netselftest-netlog-" + unique + ".log");
		const std::filesystem::path rotatedPath = std::filesystem::path(logPath.string() + ".1");
		std::error_code removeError;
		std::filesystem::remove(logPath, removeError);
		std::filesystem::remove(rotatedPath, removeError);
		log.Configure(logPath.string(), false, 256);
		const bool openOk = log.IsFileEnabled();
		if (openOk) {
			for (int index = 0; index < 12; ++index) {
				log.LogFields(static_cast<uint64_t>(index), "rotate", {{"detail", std::string(96, 'x')}, {"password", "neverlogged"}});
			}
		}
		log.Shutdown();
		std::error_code sizeError;
		const uint64_t mainSize = openOk ? std::filesystem::file_size(logPath, sizeError) : 0;
		const bool rotatedExists = std::filesystem::exists(rotatedPath);
		const uint64_t rotatedSize = rotatedExists ? std::filesystem::file_size(rotatedPath, sizeError) : 0;
		std::string fileText;
		if (openOk) {
			std::ifstream reader(logPath);
			fileText.assign(std::istreambuf_iterator<char>(reader), std::istreambuf_iterator<char>());
		}
		Check(openOk && rotatedExists && mainSize <= 256 && rotatedSize <= 256 && fileText.find("neverlogged") == std::string::npos && fileText.find("password=<redacted>") != std::string::npos, "NetLog rotates bounded files and never writes sensitive values");
		std::filesystem::remove(logPath, removeError);
		std::filesystem::remove(rotatedPath, removeError);
		log.Configure("", true);

		bool autoPingOk = false;
		{
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			if (CreateConnectionPair(client, host)) {
				client->SetHeartbeatIntervalMs(100);
				host->SetHeartbeatIntervalMs(100);
				host->ConfigureHostHandshake(MakePolicy(), 4, 0x12345678U, NetProtocol::c_DefaultPort, 0x5555AAAAULL);
				if (client->SendHandshakeRequest(MakeRequest())) {
					const bool established = WaitFor(
					    [&]() {
						    host->Update();
						    client->Update();
						    return client->IsEstablished() && host->IsEstablished();
					    },
					    1000);
					const bool sampled = established && WaitFor(
					                                        [&]() {
						                                        host->Update();
						                                        client->Update();
						                                        return client->HasRttSample() && host->HasRttSample();
					                                        },
					                                        1000);
					autoPingOk = sampled && client->GetRttMicroseconds() <= 2000000U && host->GetRttMicroseconds() <= 2000000U && client->GetJitterMicroseconds() <= 2000000U && host->GetJitterMicroseconds() <= 2000000U;
				}
			}
		}
		Check(autoPingOk, "Established connections send an immediate Ping so the host samples RTT/jitter before computing D");
	}

	NetProtocol::ModManifestDigest DigestOfByte(uint8_t value) {
		NetProtocol::ModManifestDigest digest{};
		digest.fill(value);
		return digest;
	}

	ModManifest::ModuleRecord MakeTestModule(const std::string& name, ModManifest::ModuleKind kind, const std::vector<std::pair<std::string, uint8_t>>& files) {
		ModManifest::ModuleRecord module;
		module.Name = name;
		module.Kind = kind;
		for (const auto& [path, hashByte]: files) {
			ModManifest::FileRecord file;
			file.Path = path;
			file.Size = static_cast<uint64_t>(path.size()) + static_cast<uint64_t>(hashByte);
			file.Hash = DigestOfByte(hashByte);
			module.Files.push_back(std::move(file));
		}
		ModManifest::CanonicalizeModule(module);
		return module;
	}

	void TestPhase8Sha256AndManifest() {
		auto digestHex = [](const std::string& input) {
			const Sha256::Digest digest = Sha256::HashBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(input.data()), input.size()));
			return Sha256::ToHex(digest);
		};
		Check(Sha256::ToHex(Sha256::HashBytes(std::span<const uint8_t>())) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 empty string FIPS vector");
		Check(digestHex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 'abc' FIPS vector");
		Check(digestHex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "SHA-256 two-block FIPS vector");

		{
			Sha256::Hasher hasher;
			std::array<uint8_t, 1000> chunk{};
			chunk.fill(0x61);
			for (int index = 0; index < 1000; ++index) {
				hasher.Update(chunk.data(), chunk.size());
			}
			Check(Sha256::ToHex(hasher.Final()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 1,000,000 'a' bytes streaming vector");
		}
		{
			const std::vector<uint8_t> zeros55(55, 0);
			const std::vector<uint8_t> zeros56(56, 0);
			const std::vector<uint8_t> zeros57(57, 0);
			const std::vector<uint8_t> zeros64(64, 0);
			Check(Sha256::ToHex(Sha256::HashBytes(zeros55)) == "02779466cdec163811d078815c633f21901413081449002f24aa3e80f0b88ef7", "SHA-256 55 zero-byte padding boundary vector");
			Check(Sha256::ToHex(Sha256::HashBytes(zeros56)) == "d4817aa5497628e7c77e6b606107042bbba3130888c5f47a375e6179be789fbb", "SHA-256 56 zero-byte padding boundary vector");
			Check(Sha256::ToHex(Sha256::HashBytes(zeros57)) == "65a16cb7861335d5ace3c60718b5052e44660726da4cd13bb745381b235a1785", "SHA-256 57 zero-byte padding boundary vector");
			Check(Sha256::ToHex(Sha256::HashBytes(zeros64)) == "f5a5fd42d16a20302798ef6ed309979b43003d2320d9f0e8ea9831a92759fb4b", "SHA-256 64 zero-byte block vector");
		}
		{
			Sha256::Digest parsed{};
			Check(Sha256::FromHex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", parsed) && Sha256::ToHex(parsed) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 hex round-trip");
			Check(!Sha256::FromHex("xyz", parsed) && !Sha256::FromHex(std::string(64, 'g'), parsed), "SHA-256 hex parser rejects invalid input");
		}

		const ModManifest::ModuleRecord baseA = MakeTestModule("Base.rte", ModManifest::ModuleKind::Official, {{"Scripts/b.lua", 2}, {"Index.ini", 1}});
		const ModManifest::ModuleRecord baseB = MakeTestModule("Base.rte", ModManifest::ModuleKind::Official, {{"Index.ini", 1}, {"Scripts/b.lua", 2}});
		Check(baseA.Files.size() == 2 && baseA.Files[0].Path == "Index.ini" && baseA.Files[1].Path == "Scripts/b.lua" && Sha256::Equal(baseA.Digest, baseB.Digest), "manifest canonical file ordering is stable and digest order-independent");
		ModManifest::ModuleRecord baseChanged = baseA;
		baseChanged.Files[0].Hash[0] ^= 0x01;
		ModManifest::CanonicalizeModule(baseChanged);
		Check(!Sha256::Equal(baseA.Digest, baseChanged.Digest), "one-byte file change alters the module digest");

		const ModManifest::ModuleRecord userMod = MakeTestModule("TestMod.rte", ModManifest::ModuleKind::User, {{"Data/Hello.txt", 7}});
		ModManifest::Manifest manifestForward;
		manifestForward.Modules = {baseA, userMod};
		ModManifest::CanonicalizeManifest(manifestForward);
		ModManifest::Manifest manifestReverse;
		manifestReverse.Modules = {userMod, baseA};
		ModManifest::CanonicalizeManifest(manifestReverse);
		Check(Sha256::Equal(manifestForward.Digest, manifestReverse.Digest) && manifestForward.Digest != NetProtocol::ModManifestDigest(), "overall manifest digest is independent of module input order");

		ModManifest::Manifest manifestUserChanged = manifestForward;
		manifestUserChanged.Modules[1].Files[0].Hash[0] ^= 0x01;
		ModManifest::CanonicalizeManifest(manifestUserChanged);
		Check(!Sha256::Equal(manifestForward.Digest, manifestUserChanged.Digest), "changed user file alters the overall manifest digest");

		Check(ModManifest::IsVolatilePath(".hidden/x") && ModManifest::IsVolatilePath("a/.x") && ModManifest::IsVolatilePath("a/Log.log") && ModManifest::IsVolatilePath("Thumbs.db") && ModManifest::IsVolatilePath("!NEW") && !ModManifest::IsVolatilePath("Scripts/Test.lua"), "manifest excludes volatile/hidden/log files");
		Check(ModManifest::IsSafeModuleName("TestMod.rte") && !ModManifest::IsSafeModuleName("../x.rte") && !ModManifest::IsSafeModuleName("a/b.rte") && !ModManifest::IsSafeModuleName("") && !ModManifest::IsSafeModuleName(std::string(65, 'a')), "manifest module name validation");

		ModManifest::Manifest localClient;
		localClient.Modules = {baseA};
		ModManifest::CanonicalizeManifest(localClient);
		const ModManifest::DiffSummary addedDiff = ModManifest::Diff(localClient, manifestForward);
		Check(addedDiff.ModulesAdded == 1 && addedDiff.ModulesRemoved == 0 && addedDiff.FilesAdded == 1 && addedDiff.AddedModules.size() == 1 && addedDiff.AddedModules[0] == "TestMod.rte", "diff summary reports added module/file for sync UI");
		const ModManifest::DiffSummary removedDiff = ModManifest::Diff(manifestForward, localClient);
		Check(removedDiff.ModulesRemoved == 1 && removedDiff.FilesRemoved == 1, "diff summary reports removed module/file");
		const ModManifest::DiffSummary sameDiff = ModManifest::Diff(manifestForward, manifestForward);
		Check(sameDiff.Identical() && sameDiff.Format(4).find("mods +0 -0 ~0") != std::string::npos, "diff summary identical manifests and header format");
		const ModManifest::DiffSummary changedDiff = ModManifest::Diff(manifestForward, manifestUserChanged);
		Check(changedDiff.ModulesChanged == 1 && changedDiff.FilesChanged == 1, "diff summary reports changed file hash");

		// Phase 8 wire codec vectors.
		const uint16_t firstSyncId = static_cast<uint16_t>(NetProtocol::MessageType::ModManifestRequest);
		const uint16_t lastSyncId = static_cast<uint16_t>(NetProtocol::MessageType::ModSyncProgress);
		bool allSyncIdsKnown = true;
		for (uint16_t id = firstSyncId; id <= lastSyncId; ++id) {
			allSyncIdsKnown = allSyncIdsKnown && NetProtocol::IsKnownMessageType(id) && NetProtocol::IsModSyncControlMessageType(id);
		}
		Check(firstSyncId == 0x0501 && lastSyncId == 0x050E && allSyncIdsKnown && !NetProtocol::IsKnownMessageType(0x0500) && !NetProtocol::IsKnownMessageType(0x050F) && !NetProtocol::IsKnownMessageType(0x0801) && !NetProtocol::IsModSyncControlMessageType(0x0401), "Phase 8 mod-sync IDs 0x0501-0x050E are known; 0x0500/0x050F/0x0801 remain rejected");

		{
			NetProtocol::ModManifestRequestMessage request;
			request.RequestId = 7;
			std::vector<uint8_t> payload;
			NetProtocol::ModManifestRequestMessage decoded;
			Check(NetProtocol::EncodeModManifestRequestPayload(request, payload) && NetProtocol::DecodeModManifestRequestPayload(Bytes(payload), decoded) && decoded.RequestId == 7, "ModManifestRequest round-trip");
			auto truncated = payload;
			truncated.pop_back();
			auto trailing = payload;
			trailing.push_back(0);
			NetProtocol::ModManifestRequestMessage badFlags = request;
			badFlags.Flags = 1;
			std::vector<uint8_t> ignoredPayload;
			Check(!NetProtocol::DecodeModManifestRequestPayload(Bytes(truncated), decoded) && !NetProtocol::DecodeModManifestRequestPayload(Bytes(trailing), decoded) && !NetProtocol::EncodeModManifestRequestPayload(badFlags, ignoredPayload), "ModManifestRequest rejects truncated/trailing/bad flags");
		}
		{
			NetProtocol::ModManifestResponseMessage response;
			response.RequestId = 3;
			response.OverallDigest = DigestOfByte(9);
			NetProtocol::ModManifestModuleSummary module;
			module.Kind = NetProtocol::c_ModSyncKindUser;
			module.Name = "TestMod.rte";
			module.Digest = DigestOfByte(8);
			module.FileCount = 2;
			module.TotalBytes = 123;
			response.Modules.push_back(module);
			std::vector<uint8_t> payload;
			NetProtocol::ModManifestResponseMessage decoded;
			Check(NetProtocol::EncodeModManifestResponsePayload(response, payload) && NetProtocol::DecodeModManifestResponsePayload(Bytes(payload), decoded) && decoded.Modules.size() == 1 && decoded.Modules[0].Name == "TestMod.rte" && decoded.OverallDigest == response.OverallDigest, "ModManifestResponse round-trip");
			NetProtocol::ModManifestResponseMessage bad = response;
			bad.Modules[0].Name = "../evil.rte";
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects traversal module names");
			bad = response;
			bad.Modules[0].Kind = 5;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects invalid module kind");
			bad = response;
			bad.Modules[0].FileCount = NetProtocol::c_MaxManifestSummaryFilesPerModule + 1;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects summary file count above manifest limit");
			bad = response;
			bad.Modules[0].TotalBytes = NetProtocol::c_MaxManifestSummaryBytesPerModule + 1;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects summary bytes above manifest limit");
			bad = response;
			bad.ManifestVersion = 2;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects unsupported manifest version");
			bad = response;
			bad.Flags = 0x02;
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects unknown flags");
			bad = response;
			NetProtocol::ModManifestModuleSummary duplicateCase = response.Modules[0];
			duplicateCase.Name = "testmod.rte";
			bad.Modules.push_back(duplicateCase);
			Check(!NetProtocol::EncodeModManifestResponsePayload(bad, badPayload), "ModManifestResponse rejects case-insensitive duplicate module names");
			// Stock Data/Base.rte scale (4418 files, 183,550,055 bytes) must encode/decode (manifest caps, not sync caps).
			NetProtocol::ModManifestResponseMessage stockScale;
			stockScale.RequestId = 11;
			stockScale.OverallDigest = DigestOfByte(12);
			NetProtocol::ModManifestModuleSummary baseSummary = module;
			baseSummary.Kind = NetProtocol::c_ModSyncKindOfficial;
			baseSummary.Name = "Base.rte";
			baseSummary.FileCount = 4418;
			baseSummary.TotalBytes = 183550055ULL;
			stockScale.Modules.push_back(baseSummary);
			std::vector<uint8_t> stockPayload;
			NetProtocol::ModManifestResponseMessage stockDecoded;
			Check(NetProtocol::EncodeModManifestResponsePayload(stockScale, stockPayload) && NetProtocol::DecodeModManifestResponsePayload(Bytes(stockPayload), stockDecoded) && stockDecoded.Modules.size() == 1 && stockDecoded.Modules[0].FileCount == 4418 && stockDecoded.Modules[0].TotalBytes == 183550055ULL, "ModManifestResponse encodes stock Data/Base.rte scale summary (4418 files / 183,550,055 bytes)");
			baseSummary.FileCount = static_cast<uint32_t>(ModManifest::c_MaxFilesPerModule);
			baseSummary.TotalBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
			stockScale.Modules[0] = baseSummary;
			Check(NetProtocol::EncodeModManifestResponsePayload(stockScale, stockPayload), "ModManifestResponse encodes maximum documented manifest summary limits");
		}
		{
			NetProtocol::ModSyncOfferMessage offer;
			offer.SessionId = 0x51;
			offer.OfferId = 2;
			offer.HostManifestDigest = DigestOfByte(1);
			offer.ClientManifestDigest = DigestOfByte(2);
			NetProtocol::ModSyncOfferModule module;
			module.Name = "TestMod.rte";
			module.Digest = DigestOfByte(3);
			module.FileCount = 1;
			module.TotalBytes = 16;
			module.OverwriteNeeded = true;
			offer.Modules.push_back(module);
			offer.TotalFiles = 1;
			offer.TotalBytes = 16;
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncOfferMessage decoded;
			Check(NetProtocol::EncodeModSyncOfferPayload(offer, payload) && NetProtocol::DecodeModSyncOfferPayload(Bytes(payload), decoded) && decoded.Modules.size() == 1 && decoded.Modules[0].OverwriteNeeded && decoded.SessionId == 0x51, "ModSyncOffer round-trip");
			NetProtocol::ModSyncOfferMessage bad = offer;
			bad.SessionId = 0;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncOfferPayload(bad, badPayload), "ModSyncOffer rejects zero session id");
			bad = offer;
			bad.Modules[0].Kind = NetProtocol::c_ModSyncKindOfficial;
			Check(!NetProtocol::EncodeModSyncOfferPayload(bad, badPayload), "ModSyncOffer rejects official/unknown module kind");
			bad = offer;
			bad.TotalFiles = 2;
			Check(!NetProtocol::EncodeModSyncOfferPayload(bad, badPayload), "ModSyncOffer rejects inconsistent total file count");
			auto truncated = payload;
			truncated.resize(payload.size() / 2);
			Check(!NetProtocol::DecodeModSyncOfferPayload(Bytes(truncated), decoded), "ModSyncOffer decode rejects truncation");
		}
		{
			NetProtocol::ModSyncModuleFilesMessage files;
			files.SessionId = 0x51;
			files.ModuleName = "TestMod.rte";
			files.StartIndex = 0;
			files.TotalCount = 1;
			NetProtocol::ModSyncFileEntry entry;
			entry.Path = "Data/Hello.txt";
			entry.Size = 11;
			entry.Hash = DigestOfByte(4);
			files.Files.push_back(entry);
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncModuleFilesMessage decoded;
			Check(NetProtocol::EncodeModSyncModuleFilesPayload(files, payload) && NetProtocol::DecodeModSyncModuleFilesPayload(Bytes(payload), decoded) && decoded.Files.size() == 1 && decoded.Files[0].Path == "Data/Hello.txt", "ModSyncModuleFiles round-trip");
			NetProtocol::ModSyncModuleFilesMessage bad = files;
			bad.Files[0].Path = "../evil.txt";
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects traversal paths");
			bad = files;
			bad.TotalCount = 0;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects zero total count");
			bad = files;
			bad.Files.push_back(entry);
			bad.Files[1].Path = "Data/Other.txt";
			bad.TotalCount = 1;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects entry count exceeding total count");
			bad = files;
			bad.StartIndex = 1;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects start index beyond total");
			bad = files;
			bad.Flags = 0x01; // Preview flag requires startIndex 0 (already 0) and <=16 entries.
			Check(NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles accepts pre-consent preview flag");
			bad.StartIndex = 0;
			bad.Flags = 0x02;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects unknown flags");
			bad.Flags = 0x01;
			bad.StartIndex = 1;
			bad.TotalCount = 2;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles rejects preview with non-zero start index");
			// Multi-message protocol: StartIndex=0, TotalCount=2, one entry is valid; a later message continues at 1.
			bad = files;
			bad.TotalCount = 2;
			Check(NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles accepts first chunk of a multi-message file list");
			bad.StartIndex = 1;
			Check(NetProtocol::EncodeModSyncModuleFilesPayload(bad, badPayload), "ModSyncModuleFiles accepts continuation chunk");
			// F4 caps: max 16 entries per message and encoded payload <= 2048 bytes.
			NetProtocol::ModSyncModuleFilesMessage capped;
			capped.SessionId = 0x51;
			capped.ModuleName = "TestMod.rte";
			capped.StartIndex = 0;
			capped.TotalCount = 17;
			for (int index = 0; index < 17; ++index) {
				NetProtocol::ModSyncFileEntry cappedEntry;
				cappedEntry.Path = "Files/F" + std::to_string(index) + ".txt";
				cappedEntry.Size = 1;
				cappedEntry.Hash = DigestOfByte(4);
				capped.Files.push_back(cappedEntry);
			}
			std::vector<uint8_t> cappedPayload;
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(capped, cappedPayload), "ModSyncModuleFiles rejects 17 entries above 16-entry list cap");
			capped.Files.pop_back();
			capped.TotalCount = 16;
			capped.Flags = 0x01;
			Check(NetProtocol::EncodeModSyncModuleFilesPayload(capped, cappedPayload), "ModSyncModuleFiles accepts 16 short preview entries");
			NetProtocol::ModSyncModuleFilesMessage longPaths;
			longPaths.SessionId = 0x51;
			longPaths.ModuleName = "TestMod.rte";
			longPaths.StartIndex = 0;
			longPaths.TotalCount = 16;
			longPaths.Flags = 0x01;
			for (int index = 0; index < 16; ++index) {
				NetProtocol::ModSyncFileEntry longEntry;
				const std::string suffix = std::to_string(index);
				longEntry.Path = "Files/" + suffix + std::string(240 - 6 - suffix.size() - 4, 'a') + ".txt";
				longEntry.Size = 1;
				longEntry.Hash = DigestOfByte(4);
				longPaths.Files.push_back(longEntry);
			}
			Check(!NetProtocol::EncodeModSyncModuleFilesPayload(longPaths, cappedPayload), "ModSyncModuleFiles rejects preview payload above 2048-byte cap");
			Check(NetProtocol::c_MaxSyncOfferModules * NetProtocol::c_MaxSyncModuleFilesPayloadBytes + 8192 < NetProtocol::c_MaxInboundQueuedBytes, "Preview burst (16 modules x 2048 bytes plus offer/manifest headroom) fits bounded inbound control queue");
		}
		{
			NetProtocol::ModSyncAcceptMessage accept;
			accept.SessionId = 0x51;
			accept.AcceptedMask = 0x01;
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncAcceptMessage decoded;
			Check(NetProtocol::EncodeModSyncAcceptPayload(accept, payload) && NetProtocol::DecodeModSyncAcceptPayload(Bytes(payload), decoded) && decoded.AcceptedMask == 1, "ModSyncAccept round-trip");
			accept.AcceptedMask = 0;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncAcceptPayload(accept, badPayload), "ModSyncAccept rejects zero mask");
			accept.AcceptedMask = 1U << 16;
			Check(!NetProtocol::EncodeModSyncAcceptPayload(accept, badPayload), "ModSyncAccept rejects mask above 16 modules");
			accept.AcceptedMask = 0x01;
		}
		{
			NetProtocol::ModSyncDeclineMessage decline;
			decline.SessionId = 0x51;
			decline.Reason = "declined by user";
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncDeclineMessage decoded;
			Check(NetProtocol::EncodeModSyncDeclinePayload(decline, payload) && NetProtocol::DecodeModSyncDeclinePayload(Bytes(payload), decoded) && decoded.Reason == "declined by user", "ModSyncDecline round-trip");
			auto trailing = payload;
			trailing.push_back(0);
			Check(!NetProtocol::DecodeModSyncDeclinePayload(Bytes(trailing), decoded), "ModSyncDecline rejects trailing bytes");
		}
		{
			NetProtocol::ModSyncChunkRequestMessage request;
			request.SessionId = 0x51;
			request.ModuleName = "TestMod.rte";
			request.Path = "Data/Hello.txt";
			request.Offset = 5;
			request.Length = 6;
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncChunkRequestMessage decoded;
			Check(NetProtocol::EncodeModSyncChunkRequestPayload(request, payload) && NetProtocol::DecodeModSyncChunkRequestPayload(Bytes(payload), decoded) && decoded.Offset == 5 && decoded.Length == 6, "ModSyncChunkRequest round-trip");
			request.Path = "C:/x";
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncChunkRequestPayload(request, badPayload), "ModSyncChunkRequest rejects drive-letter path");
			request.Path = "Data/Hello.txt";
			request.Length = NetProtocol::c_MaxSyncChunkBytes + 1;
			Check(!NetProtocol::EncodeModSyncChunkRequestPayload(request, badPayload), "ModSyncChunkRequest rejects oversize chunk length");
			request.Length = 6;
			request.Offset = NetProtocol::c_MaxSyncFileBytes;
			Check(!NetProtocol::EncodeModSyncChunkRequestPayload(request, badPayload), "ModSyncChunkRequest rejects offset beyond max file size");
		}
		{
			NetProtocol::ModSyncChunkMessage chunk;
			chunk.SessionId = 0x51;
			chunk.ModuleName = "TestMod.rte";
			chunk.Path = "Data/Hello.txt";
			chunk.Offset = 0;
			chunk.Bytes = {1, 2, 3, 4};
			chunk.ChunkHash = DigestOfByte(5);
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncChunkMessage decoded;
			Check(NetProtocol::EncodeModSyncChunkPayload(chunk, payload) && NetProtocol::DecodeModSyncChunkPayload(Bytes(payload), decoded) && decoded.Bytes.size() == 4 && decoded.ChunkHash == chunk.ChunkHash, "ModSyncChunk round-trip");
			auto truncated = payload;
			truncated.resize(payload.size() - 4);
			Check(!NetProtocol::DecodeModSyncChunkPayload(Bytes(truncated), decoded), "ModSyncChunk decode rejects truncation");
			NetProtocol::ModSyncChunkMessage bad = chunk;
			bad.Bytes.clear();
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncChunkPayload(bad, badPayload), "ModSyncChunk rejects empty bytes");
			bad = chunk;
			bad.Bytes.assign(NetProtocol::c_MaxSyncChunkBytes + 1, 0x11);
			Check(!NetProtocol::EncodeModSyncChunkPayload(bad, badPayload), "ModSyncChunk rejects oversize chunk bytes");
		}
		{
			NetProtocol::ModSyncFileCompleteMessage complete;
			complete.SessionId = 0x51;
			complete.ModuleName = "TestMod.rte";
			complete.Path = "Data/Hello.txt";
			complete.FileHash = DigestOfByte(6);
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncFileCompleteMessage decoded;
			Check(NetProtocol::EncodeModSyncFileCompletePayload(complete, payload) && NetProtocol::DecodeModSyncFileCompletePayload(Bytes(payload), decoded) && decoded.Path == complete.Path, "ModSyncFileComplete round-trip");
		}
		{
			NetProtocol::ModSyncCompleteMessage complete;
			complete.SessionId = 0x51;
			complete.Result = 0;
			complete.NewManifestDigest = DigestOfByte(7);
			complete.Detail = "mods installed; restart and rejoin";
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncCompleteMessage decoded;
			Check(NetProtocol::EncodeModSyncCompletePayload(complete, payload) && NetProtocol::DecodeModSyncCompletePayload(Bytes(payload), decoded) && decoded.Result == 0 && decoded.NewManifestDigest == complete.NewManifestDigest, "ModSyncComplete round-trip");
			complete.Result = 2;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncCompletePayload(complete, badPayload), "ModSyncComplete rejects invalid result");
		}
		{
			NetProtocol::ModSyncErrorMessage error;
			error.SessionId = 0x51;
			error.Code = NetProtocol::ModSyncErrorCode::DigestMismatch;
			error.Detail = "digest mismatch";
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncErrorMessage decoded;
			Check(NetProtocol::EncodeModSyncErrorPayload(error, payload) && NetProtocol::DecodeModSyncErrorPayload(Bytes(payload), decoded) && decoded.Code == NetProtocol::ModSyncErrorCode::DigestMismatch, "ModSyncError round-trip");
			error.Code = NetProtocol::ModSyncErrorCode::Count;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncErrorPayload(error, badPayload), "ModSyncError rejects unknown codes");
		}
		{
			NetProtocol::ModSyncOverwriteConsentMessage consent;
			consent.SessionId = 0x51;
			consent.ModuleName = "TestMod.rte";
			consent.Allow = 1;
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncOverwriteConsentMessage decoded;
			Check(NetProtocol::EncodeModSyncOverwriteConsentPayload(consent, payload) && NetProtocol::DecodeModSyncOverwriteConsentPayload(Bytes(payload), decoded) && decoded.Allow == 1, "ModSyncOverwriteConsent round-trip");
			consent.Allow = 2;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncOverwriteConsentPayload(consent, badPayload), "ModSyncOverwriteConsent rejects invalid allow value");
		}
		{
			NetProtocol::ModSyncResultMessage result;
			result.SessionId = 0x51;
			result.Result = static_cast<uint8_t>(NetProtocol::ModSyncResultCode::RestartRequired);
			result.HostManifestDigest = DigestOfByte(3);
			result.Detail = "mods installed; restart and rejoin";
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncResultMessage decoded;
			Check(NetProtocol::EncodeModSyncResultPayload(result, payload) && NetProtocol::DecodeModSyncResultPayload(Bytes(payload), decoded) && decoded.Result == result.Result, "ModSyncResult round-trip");
			result.Result = static_cast<uint8_t>(NetProtocol::ModSyncResultCode::Count);
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncResultPayload(result, badPayload), "ModSyncResult rejects unknown result codes");
		}
		{
			NetProtocol::ModSyncProgressMessage progress;
			progress.SessionId = 0x51;
			progress.FilesVerified = 1;
			progress.FilesTotal = 2;
			progress.BytesVerified = 10;
			progress.BytesTotal = 20;
			std::vector<uint8_t> payload;
			NetProtocol::ModSyncProgressMessage decoded;
			Check(NetProtocol::EncodeModSyncProgressPayload(progress, payload) && NetProtocol::DecodeModSyncProgressPayload(Bytes(payload), decoded) && decoded.FilesTotal == 2 && decoded.BytesTotal == 20, "ModSyncProgress round-trip");
			progress.FilesVerified = 3;
			std::vector<uint8_t> badPayload;
			Check(!NetProtocol::EncodeModSyncProgressPayload(progress, badPayload), "ModSyncProgress rejects verified > total");
		}
	}

	void TestPhase8ModSyncFilesystem() {
		namespace fs = std::filesystem;
		ModSync::PathStatus status = ModSync::PathStatus::Ok;
		Check(!ModSync::ValidateRelativePath("../x", status) && status == ModSync::PathStatus::Traversal, "ModSync path rejects traversal");
		Check(!ModSync::ValidateRelativePath("C:/x", status) && status == ModSync::PathStatus::DriveLetter, "ModSync path rejects drive letters");
		Check(!ModSync::ValidateRelativePath("C:\\x", status) && status == ModSync::PathStatus::DriveLetter, "ModSync path rejects backslash drive paths");
		Check(!ModSync::ValidateRelativePath("/abs", status) && status == ModSync::PathStatus::Absolute, "ModSync path rejects absolute paths");
		Check(!ModSync::ValidateRelativePath("//server/share", status) && status == ModSync::PathStatus::Unc, "ModSync path rejects UNC paths");
		Check(!ModSync::ValidateRelativePath("a/../../b", status) && status == ModSync::PathStatus::Traversal, "ModSync path rejects embedded traversal");
		Check(!ModSync::ValidateRelativePath("a//b", status) && status == ModSync::PathStatus::EmptyComponent, "ModSync path rejects empty components");
		Check(!ModSync::ValidateRelativePath("", status) && status == ModSync::PathStatus::Empty, "ModSync path rejects empty paths");
		Check(!ModSync::ValidateRelativePath("a/./b", status) && status == ModSync::PathStatus::DotComponent, "ModSync path rejects dot components");
		Check(!ModSync::ValidateRelativePath("a/b ", status) && status == ModSync::PathStatus::TrailingDotOrSpace, "ModSync path rejects trailing space");
		Check(!ModSync::ValidateRelativePath("CON", status) && status == ModSync::PathStatus::ReservedName, "ModSync path rejects reserved device names");
		Check(!ModSync::ValidateRelativePath("a/b\x01.txt", status) && status == ModSync::PathStatus::ControlChar, "ModSync path rejects control characters");
		Check(!ModSync::ValidateRelativePath("a/\xC2\x80.txt", status) && status == ModSync::PathStatus::ControlChar, "ModSync path rejects C1 control characters");
		Check(!ModSync::ValidateRelativePath(".hidden/x", status) && status == ModSync::PathStatus::HiddenComponent, "ModSync path rejects hidden components");
		Check(!ModSync::ValidateRelativePath("Files/Thumbs.db", status) && status == ModSync::PathStatus::VolatilePath, "ModSync path rejects volatile manifest-excluded files");
		Check(!ModSync::ValidateRelativePath("Files/Log.log", status) && status == ModSync::PathStatus::VolatilePath, "ModSync path rejects volatile .log file");
		Check(!ModSync::ValidateRelativePath("Files/CONIN$/x", status) && status == ModSync::PathStatus::ReservedName, "ModSync path rejects CONIN$ reserved name");
		Check(!ModSync::ValidateRelativePath("Files/COM0", status) && status == ModSync::PathStatus::ReservedName && !ModSync::ValidateRelativePath("Files/LPT0", status) && status == ModSync::PathStatus::ReservedName, "ModSync path rejects COM0/LPT0 reserved names");
		Check(!ModSync::ValidateModuleName(".hidden.rte", status) && !ModSync::ValidateModuleName("COM0.rte", status), "ModSync module name rejects hidden/reserved names");
		Check(!ModSync::ValidateRelativePath("a/b*c.txt", status) && status == ModSync::PathStatus::InvalidChar, "ModSync path rejects Windows-invalid characters");
		Check(!ModSync::ValidateRelativePath("a\\b", status) && status == ModSync::PathStatus::Backslash, "ModSync path rejects backslashes");
		Check(!ModSync::ValidateRelativePath(std::string(245, 'a'), status) && status == ModSync::PathStatus::TooLong, "ModSync path rejects overlong paths");
		{
			std::string deep = "a";
			for (int index = 0; index < 17; ++index) {
				deep += "/a";
			}
			Check(!ModSync::ValidateRelativePath(deep, status) && status == ModSync::PathStatus::TooManyComponents, "ModSync path rejects too many components");
		}
		Check(ModSync::ValidateRelativePath("Files/Hello.txt", status) && status == ModSync::PathStatus::Ok, "ModSync path accepts canonical relative paths");

		Check(ModSync::ValidateModuleName("TestMod.rte", status) && !ModSync::ValidateModuleName("BadName", status) && !ModSync::ValidateModuleName("../Evil.rte", status) && !ModSync::ValidateModuleName("a/b.rte", status) && !ModSync::ValidateModuleName(std::string(80, 'x'), status), "ModSync module name validation");
		Check(ModSync::IsOfficialModuleName("Base.rte") && ModSync::IsOfficialModuleName("base.rte") && !ModSync::IsOfficialModuleName("TestMod.rte"), "ModSync official module guard (case-insensitive, shared with PresetMan)");

		std::string firstPath;
		std::string secondPath;
		Check(ModSync::HasCaseInsensitiveCollision({"Files/A.txt", "Files/a.txt"}, firstPath, secondPath) && !ModSync::HasCaseInsensitiveCollision({"Files/A.txt", "Files/B.txt"}, firstPath, secondPath), "ModSync case-insensitive path collision detection");
		Check(ModSync::ValidateChunkRange(10, 0, 10) && ModSync::ValidateChunkRange(10, 9, 1) && !ModSync::ValidateChunkRange(10, 10, 1) && !ModSync::ValidateChunkRange(10, 5, 6) && !ModSync::ValidateChunkRange(10, 0, 0) && !ModSync::ValidateChunkRange(10, 0, ModSync::c_MaxChunkBytes + 1), "ModSync chunk range validation");
		{
			ModSync::ChunkIdentity chunkA{0x51, "TestMod.rte", "Files/Hello.txt", 16, 14, DigestOfByte(3)};
			ModSync::ChunkIdentity chunkB = chunkA;
			Check(ModSync::MatchesChunkIdentity(chunkA, chunkB), "ModSync chunk duplicate identity matches identical session/module/path/offset/length/hash");
			chunkB.Offset = 30;
			Check(!ModSync::MatchesChunkIdentity(chunkA, chunkB), "ModSync chunk duplicate identity rejects offset mismatch");
			chunkB = chunkA;
			chunkB.ChunkHash[0] ^= 0x01;
			Check(!ModSync::MatchesChunkIdentity(chunkA, chunkB), "ModSync chunk duplicate identity rejects hash mismatch");
			chunkB = chunkA;
			chunkB.SessionId = 0x52;
			Check(!ModSync::MatchesChunkIdentity(chunkA, chunkB), "ModSync chunk duplicate identity rejects session mismatch");
		}

		auto hashOf = [](const std::string& text) {
			return Sha256::HashBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()), text.size()));
		};
		auto moduleDigestOf = [](const std::string& moduleName, const std::string& path, uint64_t size, const Sha256::Digest& hash) {
			ModManifest::ModuleRecord record;
			record.Name = moduleName;
			record.Kind = ModManifest::ModuleKind::User;
			ModManifest::FileRecord file;
			file.Path = path;
			file.Size = size;
			file.Hash = hash;
			record.Files.push_back(file);
			ModManifest::CanonicalizeModule(record);
			return record.Digest;
		};

		const std::string hello1 = "hello world";
		const std::string hello2 = "hello world v2";
		const Sha256::Digest hash1 = hashOf(hello1);
		const Sha256::Digest hash2 = hashOf(hello2);
		const Sha256::Digest moduleDigest1 = moduleDigestOf("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1);
		const Sha256::Digest moduleDigest2 = moduleDigestOf("SelftestMod.rte", "Files/Hello.txt", hello2.size(), hash2);

		const uint64_t unique = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
		const std::string tempRoot = System::GetWorkingDirectory() + System::GetUserdataDirectory() + "modsync_selftest_" + std::to_string(unique);
		const std::string modsRoot = tempRoot + "/Mods/";
		std::error_code ec;
		fs::create_directories(fs::path(modsRoot), ec);
		if (ec) {
			Check(false, "ModSync selftest temp directory creation");
			return;
		}
		const std::string stagingRoot = ModSync::GetStagingRoot(modsRoot);
		std::string rootError;
		const bool prepareRootOk = ModSync::PrepareStagingRoot(modsRoot, rootError);
		Check(prepareRootOk && fs::is_directory(fs::path(stagingRoot)), "ModSync staging root is created under Mods/.staging");
		Check(!ModSync::HasCaseInsensitiveEntry(tempRoot + "/missing_parent", "SelftestMod.rte"), "ModSync case-insensitive entry check treats missing parent as no child");
		Check(!ModSync::HasCaseInsensitiveEntry(modsRoot, "OtherMod.rte"), "ModSync case-insensitive entry check returns false when no colliding child exists");
		{
			// F9: enumeration cap fail-closed check (4097 entries > 4096 cap, no case collision).
			const std::string capParent = tempRoot + "/cap_parent";
			std::error_code capEc;
			fs::create_directories(fs::path(capParent), capEc);
			bool capFixtureCreated = !capEc;
			for (size_t index = 0; index < 4097 && capFixtureCreated; ++index) {
				std::ofstream capFile(fs::path(capParent) / ("entry_" + std::to_string(index) + ".txt"), std::ios::binary | std::ios::trunc);
				if (!capFile) {
					capFixtureCreated = false;
				}
			}
			Check(capFixtureCreated, "ModSync case-insensitive scan-cap fixture created");
			Check(ModSync::HasCaseInsensitiveEntry(capParent, "Missing.rte"), "ModSync case-insensitive entry check fails closed when the 4096-entry scan cap is reached");
		}

		std::string error;
		{
			ModSync::ClientStaging staging;
			Check(staging.Begin(modsRoot, 0x51, error), "ModSync staging session begins");
			Check(!staging.PrepareModule("Base.rte", error) && !staging.PrepareModule("../Evil.rte", error), "ModSync refuses official and traversal module targets");
			Check(staging.PrepareModule("SelftestMod.rte", error), "ModSync prepares user module staging directory");
			Check(!staging.PrepareFile("SelftestMod.rte", "../evil.txt", 1, hash1, error) && !staging.PrepareFile("SelftestMod.rte", "C:/evil.txt", 1, hash1, error) && !staging.PrepareFile("SelftestMod.rte", "/abs.txt", 1, hash1, error), "ModSync rejects traversal/absolute file paths before writing");
			Check(!staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", ModSync::c_MaxFileBytes + 1, hash1, error), "ModSync rejects oversized file declarations");
			Check(staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1, error), "ModSync prepares expected file in staging");
			Check(!staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1, error) && !staging.PrepareFile("SelftestMod.rte", "files/hello.txt", hello1.size(), hash1, error), "ModSync rejects duplicate and case-colliding staged paths");
			Sha256::Digest wrongHash = hash1;
			wrongHash[0] ^= 0xFF;
			Check(!staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), wrongHash, error), "ModSync rejects wrong chunk hash");
			Check(!staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 1, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, error), "ModSync rejects non-sequential chunk offset");
			Check(staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), 5, hashOf("hello"), error) && staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 5, reinterpret_cast<const uint8_t*>(hello1.data() + 5), hello1.size() - 5, hashOf(" world"), error), "ModSync accepts verified sequential chunks");
			Check(staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error), "ModSync verifies complete file SHA-256");
			ModSync::InstallResult installResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("SelftestMod.rte", moduleDigest1, false, installResult, error) && installResult == ModSync::InstallResult::OkInstalled, "ModSync installs verified module atomically into Mods/<module>");
			staging.Cleanup();
			Check(!fs::exists(fs::path(ModSync::GetSessionStagingDir(modsRoot, 0x51))), "ModSync cleans staging session directory after install");
			const std::string installedPath = modsRoot + "SelftestMod.rte/Files/Hello.txt";
			Check(fs::exists(fs::path(installedPath)) && fs::is_regular_file(fs::path(installedPath)), "ModSync installed file exists only under target module");
		}
		{
			ModSync::ClientStaging staging;
			std::string error2;
			Check(staging.Begin(modsRoot, 0x52, error2) && staging.PrepareModule("SelftestMod.rte", error2) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1, error2) && staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, error2) && staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error2), "ModSync stages identical existing module content");
			ModSync::InstallResult sameResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("SelftestMod.rte", moduleDigest1, false, sameResult, error2) && sameResult == ModSync::InstallResult::OkSameContent, "ModSync detects identical existing target without overwrite consent");
			staging.Cleanup();
		}
		{
			ModSync::ClientStaging staging;
			std::string error3;
			Check(staging.Begin(modsRoot, 0x53, error3) && staging.PrepareModule("SelftestMod.rte", error3) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello2.size(), hash2, error3) && staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello2.data()), hello2.size(), hash2, error3) && staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error3), "ModSync stages differing module content");
			ModSync::InstallResult consentResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("SelftestMod.rte", moduleDigest2, false, consentResult, error3) && consentResult == ModSync::InstallResult::RequiresOverwriteConsent, "ModSync requires explicit consent before overwriting differing target");
			staging.Cleanup();
			Check(!fs::exists(fs::path(ModSync::GetSessionStagingDir(modsRoot, 0x53))), "ModSync cleans staging after consent refusal");
			std::ifstream existingFile(modsRoot + "SelftestMod.rte/Files/Hello.txt", std::ios::binary);
			std::string existingContent{std::istreambuf_iterator<char>(existingFile), std::istreambuf_iterator<char>()};
			Check(existingContent == hello1, "ModSync leaves prior target content untouched without consent");
		}
		{
			ModSync::ClientStaging staging;
			std::string error4;
			Check(staging.Begin(modsRoot, 0x54, error4) && staging.PrepareModule("SelftestMod.rte", error4) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello2.size(), hash2, error4) && staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello2.data()), hello2.size(), hash2, error4) && staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error4), "ModSync restages differing module with consent");
			ModSync::InstallResult overwriteResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("SelftestMod.rte", moduleDigest2, true, overwriteResult, error4) && overwriteResult == ModSync::InstallResult::OkInstalled, "ModSync atomically overwrites differing target with explicit consent");
			staging.Cleanup();
			std::ifstream updatedFile(modsRoot + "SelftestMod.rte/Files/Hello.txt", std::ios::binary);
			std::string updatedContent{std::istreambuf_iterator<char>(updatedFile), std::istreambuf_iterator<char>()};
			Check(updatedContent == hello2, "ModSync overwritten target contains verified content");
			Check(!fs::exists(fs::path(ModSync::GetBackupRoot(modsRoot))) || fs::is_empty(fs::path(ModSync::GetBackupRoot(modsRoot))), "ModSync overwrite backup lives outside staging and is removed on success");
		}
		{
			// B1: zero-byte files are created/verified as empty staged files and included in the module digest.
			const Sha256::Digest emptyHash = Sha256::HashBytes(std::span<const uint8_t>());
			ModManifest::ModuleRecord zeroRecord;
			zeroRecord.Name = "ZeroMod.rte";
			zeroRecord.Kind = ModManifest::ModuleKind::User;
			ModManifest::FileRecord emptyFileRecord;
			emptyFileRecord.Path = "Empty.txt";
			emptyFileRecord.Size = 0;
			emptyFileRecord.Hash = emptyHash;
			ModManifest::FileRecord helloFileRecord;
			helloFileRecord.Path = "Files/Hello.txt";
			helloFileRecord.Size = hello1.size();
			helloFileRecord.Hash = hash1;
			zeroRecord.Files.push_back(emptyFileRecord);
			zeroRecord.Files.push_back(helloFileRecord);
			ModManifest::CanonicalizeModule(zeroRecord);
			ModSync::ClientStaging staging;
			std::string zeroError;
			Check(staging.Begin(modsRoot, 0x58, zeroError) && staging.PrepareModule("ZeroMod.rte", zeroError) && staging.PrepareFile("ZeroMod.rte", "Empty.txt", 0, emptyHash, zeroError) && staging.PrepareFile("ZeroMod.rte", "Files/Hello.txt", hello1.size(), hash1, zeroError), "ModSync stages zero-byte file declaration");
			Check(staging.FinishFile("ZeroMod.rte", "Empty.txt", zeroError), "ModSync verifies zero-byte staged file with empty SHA-256");
			Check(staging.ApplyChunk("ZeroMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, zeroError) && staging.FinishFile("ZeroMod.rte", "Files/Hello.txt", zeroError), "ModSync stages companion file for zero-byte module");
			ModSync::InstallResult zeroResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("ZeroMod.rte", zeroRecord.Digest, false, zeroResult, zeroError) && zeroResult == ModSync::InstallResult::OkInstalled, "ModSync installs module containing a zero-byte file");
			staging.Cleanup();
			std::error_code zeroEc;
			Check(fs::exists(fs::path(modsRoot + "ZeroMod.rte/Empty.txt")) && fs::is_regular_file(fs::path(modsRoot + "ZeroMod.rte/Empty.txt")) && fs::file_size(fs::path(modsRoot + "ZeroMod.rte/Empty.txt"), zeroEc) == 0, "ModSync installed zero-byte file exists and is empty");
			ModManifest::ModuleRecord installedZero;
			std::string scanZeroError;
			Check(ModManifest::ScanModuleDirectory(modsRoot + "ZeroMod.rte", "ZeroMod.rte", ModManifest::ModuleKind::User, "Mods/ZeroMod.rte", installedZero, scanZeroError) && Sha256::Equal(installedZero.Digest, zeroRecord.Digest), "ModManifest ScanModuleDirectory digest matches zero-byte module digest");
		}
		{
			// B3: pre-existing backup path is never silently overwritten/deleted; install fails closed and retains it.
			ModSync::ClientStaging staging;
			std::string backupError;
			Check(staging.Begin(modsRoot, 0x5B, backupError) && staging.PrepareModule("SelftestMod.rte", backupError) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1, backupError) && staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, backupError) && staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", backupError), "ModSync stages overwrite vector with pre-existing backup");
			const std::string backupDir = ModSync::GetSessionBackupDir(modsRoot, 0x5B);
			std::error_code backupEc;
			fs::create_directories(fs::path(backupDir), backupEc);
			const std::string backupFile = backupDir + "/SelftestMod.rte.backup";
			{
				std::ofstream existingBackup(backupFile, std::ios::binary | std::ios::trunc);
				existingBackup << "prior-backup";
			}
			ModSync::InstallResult backupResult = ModSync::InstallResult::Failed;
			Check(!staging.FinalizeModule("SelftestMod.rte", moduleDigest1, true, backupResult, backupError), "ModSync refuses to overwrite a pre-existing backup path");
			std::ifstream backupContentFile(backupFile, std::ios::binary);
			std::string backupContent{std::istreambuf_iterator<char>(backupContentFile), std::istreambuf_iterator<char>()};
			Check(backupContent == "prior-backup", "ModSync retains pre-existing backup content on failure");
			std::ifstream targetAfterFailure(modsRoot + "SelftestMod.rte/Files/Hello.txt", std::ios::binary);
			std::string targetText{std::istreambuf_iterator<char>(targetAfterFailure), std::istreambuf_iterator<char>()};
			Check(targetText == hello2, "ModSync leaves target untouched when backup path conflicts");
			staging.Cleanup();
		}
		{
			// B4: stale non-empty session staging dir is cleared safely and starts empty.
			const std::string staleDir = ModSync::GetSessionStagingDir(modsRoot, 0x59);
			std::error_code staleEc;
			fs::create_directories(fs::path(staleDir) / "OldMod.rte", staleEc);
			{
				std::ofstream staleFile(staleDir + "/OldMod.rte/Stale.txt", std::ios::binary | std::ios::trunc);
				staleFile << "stale";
			}
			ModSync::ClientStaging staging;
			std::string staleError;
			Check(staging.Begin(modsRoot, 0x59, staleError), "ModSync Begin clears stale staging session safely");
			Check(!fs::exists(fs::path(staleDir) / "OldMod.rte"), "ModSync stale staging file removed before new session");
			Check(fs::is_empty(fs::path(staleDir)), "ModSync new staging session directory starts empty");
			staging.Cleanup();
		}
		{
			// B4: FinalizeModule rejects extra files in the staged module directory.
			ModSync::ClientStaging staging;
			std::string extraError;
			Check(staging.Begin(modsRoot, 0x5A, extraError) && staging.PrepareModule("ExtraMod.rte", extraError) && staging.PrepareFile("ExtraMod.rte", "Files/Hello.txt", hello1.size(), hash1, extraError) && staging.ApplyChunk("ExtraMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, extraError) && staging.FinishFile("ExtraMod.rte", "Files/Hello.txt", extraError), "ModSync stages module before extra-file rejection test");
			const Sha256::Digest extraModuleDigest = moduleDigestOf("ExtraMod.rte", "Files/Hello.txt", hello1.size(), hash1);
			const std::string extraStaged = ModSync::GetSessionStagingDir(modsRoot, 0x5A) + "/ExtraMod.rte/Extra.txt";
			{
				std::ofstream extraFile(extraStaged, std::ios::binary | std::ios::trunc);
				extraFile << "unexpected";
			}
			ModSync::InstallResult extraResult = ModSync::InstallResult::Failed;
			Check(!staging.FinalizeModule("ExtraMod.rte", extraModuleDigest, false, extraResult, extraError), "ModSync FinalizeModule rejects extra staged file");
			Check(!fs::exists(fs::path(modsRoot + "ExtraMod.rte")), "ModSync extra-file rejection does not install module");
			staging.Cleanup();
		}
		{
			// F7: FinalizeModule rejects unexpected empty/extra directories in the staged module tree.
			ModSync::ClientStaging staging;
			std::string extraDirError;
			Check(staging.Begin(modsRoot, 0x5D, extraDirError) && staging.PrepareModule("ExtraDirMod.rte", extraDirError) && staging.PrepareFile("ExtraDirMod.rte", "Files/Hello.txt", hello1.size(), hash1, extraDirError) && staging.ApplyChunk("ExtraDirMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, extraDirError) && staging.FinishFile("ExtraDirMod.rte", "Files/Hello.txt", extraDirError), "ModSync stages module before extra-directory rejection test");
			const Sha256::Digest extraDirDigest = moduleDigestOf("ExtraDirMod.rte", "Files/Hello.txt", hello1.size(), hash1);
			std::error_code extraDirEc;
			fs::create_directory(fs::path(ModSync::GetSessionStagingDir(modsRoot, 0x5D) + "/ExtraDirMod.rte/UnexpectedEmptyDir"), extraDirEc);
			Check(!extraDirEc, "ModSync extra-directory fixture created");
			ModSync::InstallResult extraDirResult = ModSync::InstallResult::Failed;
			Check(!staging.FinalizeModule("ExtraDirMod.rte", extraDirDigest, false, extraDirResult, extraDirError), "ModSync FinalizeModule rejects unexpected empty staged directory");
			Check(!fs::exists(fs::path(modsRoot + "ExtraDirMod.rte")), "ModSync unexpected-directory rejection does not install module");
			staging.Cleanup();
		}
		{
			// F8: overwrite a regular-file target (backup file cleanup uses fs::remove, no residue).
			const std::string fileTarget = modsRoot + "FileTarget.rte";
			{
				std::ofstream oldTarget(fileTarget, std::ios::binary | std::ios::trunc);
				oldTarget << "old-file-target";
			}
			const Sha256::Digest fileTargetDigest = moduleDigestOf("FileTarget.rte", "Files/Hello.txt", hello1.size(), hash1);
			ModSync::ClientStaging staging;
			std::string fileTargetError;
			Check(staging.Begin(modsRoot, 0x5E, fileTargetError) && staging.PrepareModule("FileTarget.rte", fileTargetError) && staging.PrepareFile("FileTarget.rte", "Files/Hello.txt", hello1.size(), hash1, fileTargetError) && staging.ApplyChunk("FileTarget.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, fileTargetError) && staging.FinishFile("FileTarget.rte", "Files/Hello.txt", fileTargetError), "ModSync stages regular-file target overwrite vector");
			ModSync::InstallResult fileTargetResult = ModSync::InstallResult::Failed;
			Check(staging.FinalizeModule("FileTarget.rte", fileTargetDigest, false, fileTargetResult, fileTargetError) && fileTargetResult == ModSync::InstallResult::RequiresOverwriteConsent, "ModSync regular-file target requires overwrite consent");
			Check(fs::is_regular_file(fs::path(fileTarget)), "ModSync regular-file target untouched without consent");
			Check(staging.FinalizeModule("FileTarget.rte", fileTargetDigest, true, fileTargetResult, fileTargetError) && fileTargetResult == ModSync::InstallResult::OkInstalled, "ModSync overwrites regular-file target with verified directory");
			Check(fs::is_directory(fs::path(fileTarget)) && fs::is_regular_file(fs::path(fileTarget + "/Files/Hello.txt")), "ModSync regular-file target replaced by module directory");
			// Scope the residue check to this session's backup dir: B3 deliberately retains its own
			// failed backup under Mods/.backup/0000005b/, so the shared backup root is not empty here.
			const std::string fileTargetBackupDir = ModSync::GetSessionBackupDir(modsRoot, 0x5E);
			Check(!fs::exists(fs::path(fileTargetBackupDir)) || fs::is_empty(fs::path(fileTargetBackupDir)), "ModSync regular-file backup removed without residue");
			staging.Cleanup();
		}
		{
			// F2: SweepStaleStaging preserves recent and active-session directories, sweeps old ones.
			const std::string sweepModsRoot = tempRoot + "/SweepMods/";
			std::error_code sweepEc;
			fs::create_directories(fs::path(sweepModsRoot) / ".staging", sweepEc);
			const std::string oldSweepDir = ModSync::GetStagingRoot(sweepModsRoot) + "/" + "000000aa";
			const std::string recentSweepDir = ModSync::GetStagingRoot(sweepModsRoot) + "/" + "000000ab";
			const std::string activeSweepDir = ModSync::GetStagingRoot(sweepModsRoot) + "/" + "000000ac";
			fs::create_directories(fs::path(oldSweepDir) / "OldMod.rte", sweepEc);
			fs::create_directories(fs::path(recentSweepDir) / "RecentMod.rte", sweepEc);
			fs::create_directories(fs::path(activeSweepDir) / "ActiveMod.rte", sweepEc);
			{
				std::ofstream oldFile(oldSweepDir + "/OldMod.rte/old.txt", std::ios::binary | std::ios::trunc);
				oldFile << "old";
				std::ofstream recentFile(recentSweepDir + "/RecentMod.rte/recent.txt", std::ios::binary | std::ios::trunc);
				recentFile << "recent";
				std::ofstream activeFile(activeSweepDir + "/ActiveMod.rte/active.txt", std::ios::binary | std::ios::trunc);
				activeFile << "active";
			}
			const fs::file_time_type oldTime = fs::file_time_type::clock::now() - std::chrono::seconds(static_cast<std::chrono::seconds::rep>(ModSync::c_StaleStagingAgeSeconds + 120));
			std::error_code oldTimeEc;
			fs::last_write_time(fs::path(oldSweepDir), oldTime, oldTimeEc);
			std::error_code activeTimeEc;
			fs::last_write_time(fs::path(activeSweepDir), oldTime, activeTimeEc);
			Check(!sweepEc && !oldTimeEc && !activeTimeEc, "ModSync stale-sweep fixture timestamps set");
			ModSync::SweepStaleStaging(sweepModsRoot, 32, ModSync::c_StaleStagingAgeSeconds, 0xAC);
			Check(!fs::exists(fs::path(oldSweepDir)), "ModSync SweepStaleStaging removes old stale session directory");
			Check(fs::exists(fs::path(recentSweepDir)), "ModSync SweepStaleStaging preserves recent session directory (possible active process)");
			Check(fs::exists(fs::path(activeSweepDir)), "ModSync SweepStaleStaging never removes active session directory");
		}
		{
			ModSync::ClientStaging staging;
			std::string error5;
			const std::string otherData = "other-data";
			Check(staging.Begin(modsRoot, 0x55, error5) && staging.PrepareModule("SelftestMod.rte", error5) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", otherData.size(), hash1, error5), "ModSync stages wrong-file-hash vector");
			Check(staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(otherData.data()), otherData.size(), hashOf(otherData), error5), "ModSync accepts valid chunk before final hash check");
			Check(!staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error5), "ModSync rejects file whose final SHA-256 differs from manifest");
			staging.Cleanup();
			Check(!fs::exists(fs::path(ModSync::GetSessionStagingDir(modsRoot, 0x55))), "ModSync cleans staging after file hash failure");
		}
		{
			ModSync::ClientStaging staging;
			std::string error6;
			const std::string full = "0123456789";
			Check(staging.Begin(modsRoot, 0x56, error6) && staging.PrepareModule("SelftestMod.rte", error6) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", full.size(), hashOf(full), error6), "ModSync stages truncated-transfer vector");
			Check(staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>("0123"), 4, hashOf("0123"), error6), "ModSync accepts partial chunk");
			Check(!staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error6), "ModSync rejects truncated file at completion");
			staging.Cleanup();
		}
		{
			ModSync::ClientStaging staging;
			std::string error7;
			Check(staging.Begin(modsRoot, 0x57, error7) && staging.PrepareModule("SelftestMod.rte", error7) && staging.PrepareFile("SelftestMod.rte", "Files/Hello.txt", hello1.size(), hash1, error7), "ModSync stages module-digest-mismatch vector");
			Check(staging.ApplyChunk("SelftestMod.rte", "Files/Hello.txt", 0, reinterpret_cast<const uint8_t*>(hello1.data()), hello1.size(), hash1, error7) && staging.FinishFile("SelftestMod.rte", "Files/Hello.txt", error7), "ModSync completes file for module digest vector");
			ModSync::InstallResult digestResult = ModSync::InstallResult::Failed;
			Sha256::Digest wrongModuleDigest = moduleDigest1;
			wrongModuleDigest[0] ^= 0x01;
			Check(!staging.FinalizeModule("SelftestMod.rte", wrongModuleDigest, true, digestResult, error7), "ModSync rejects module whose staged content does not match offered module digest");
			staging.Cleanup();
		}
		{
			std::vector<uint8_t> chunkBytes;
			Sha256::Digest chunkHash{};
			std::string readError;
			Check(ModSync::ReadChunkFromModule(modsRoot, "SelftestMod.rte", "Files/Hello.txt", 0, 5, chunkBytes, chunkHash, readError) && chunkBytes.size() == 5 && std::string(chunkBytes.begin(), chunkBytes.end()) == "hello" && Sha256::Equal(chunkHash, hashOf("hello")), "ModSync host reads bounded chunk with per-chunk SHA-256");
			Check(!ModSync::ReadChunkFromModule(modsRoot, "SelftestMod.rte", "../escape.txt", 0, 1, chunkBytes, chunkHash, readError), "ModSync host rejects traversal reads");
			Check(!ModSync::ReadChunkFromModule(modsRoot, "SelftestMod.rte", "Files/Hello.txt", 1000, 1, chunkBytes, chunkHash, readError), "ModSync host rejects out-of-range chunk reads");
			Check(!ModSync::ReadChunkFromModule(modsRoot, "Base.rte", "Index.ini", 0, 1, chunkBytes, chunkHash, readError), "ModSync host never serves official modules");
		}

		{
			// N11: manifest cache round-trip / corrupt / truncated / tampered/trailing rejection.
			const std::string cachePath = tempRoot + "/modmanifest_selftest.cache";
			std::vector<ModManifest::ModuleRecord> cacheModules = {MakeTestModule("CacheMod.rte", ModManifest::ModuleKind::User, {{"Files/A.txt", 3}, {"Index.ini", 1}})};
			std::string cacheError;
			Check(ModManifest::SaveCache(cachePath, cacheModules, cacheError), "ModManifest cache saves atomically");
			std::vector<ModManifest::ModuleRecord> loadedCache;
			Check(ModManifest::LoadCache(cachePath, loadedCache, cacheError) && loadedCache.size() == 1 && loadedCache[0].Name == "CacheMod.rte" && Sha256::Equal(loadedCache[0].Digest, cacheModules[0].Digest), "ModManifest cache round-trips module digests");
			{
				std::ifstream cacheFile(cachePath, std::ios::binary);
				std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(cacheFile)), std::istreambuf_iterator<char>());
				if (bytes.size() > 8) {
					bytes[4] ^= 0xFF; // Tamper version header.
				}
				const std::string tamperedPath = tempRoot + "/modmanifest_tampered.cache";
				std::ofstream tampered(tamperedPath, std::ios::binary | std::ios::trunc);
				tampered.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				tampered.close();
				Check(!ModManifest::LoadCache(tamperedPath, loadedCache, cacheError), "ModManifest cache rejects tampered header");
			}
			{
				std::ifstream cacheFile(cachePath, std::ios::binary);
				std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(cacheFile)), std::istreambuf_iterator<char>());
				const std::string truncatedPath = tempRoot + "/modmanifest_truncated.cache";
				std::ofstream truncatedFile(truncatedPath, std::ios::binary | std::ios::trunc);
				const size_t keep = bytes.size() > 4 ? bytes.size() / 2 : bytes.size();
				truncatedFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(keep));
				truncatedFile.close();
				Check(!ModManifest::LoadCache(truncatedPath, loadedCache, cacheError), "ModManifest cache rejects truncated file");
			}
			{
				std::ifstream cacheFile(cachePath, std::ios::binary);
				std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(cacheFile)), std::istreambuf_iterator<char>());
				bytes.push_back(0x7F); // Trailing byte after valid records.
				const std::string trailingPath = tempRoot + "/modmanifest_trailing.cache";
				std::ofstream trailingFile(trailingPath, std::ios::binary | std::ios::trunc);
				trailingFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
				trailingFile.close();
				Check(!ModManifest::LoadCache(trailingPath, loadedCache, cacheError), "ModManifest cache rejects trailing bytes");
			}
		}

		std::error_code cleanupError;
		fs::remove_all(fs::path(tempRoot), cleanupError);
		Check(!fs::exists(fs::path(tempRoot)), "ModSync selftest temp directory cleaned up");
	}

	std::string HexText(const uint8_t* data, size_t size) {
		static constexpr char c_HexDigits[] = "0123456789abcdef";
		std::string text;
		text.reserve(size * 2);
		for (size_t index = 0; index < size; ++index) {
			text.push_back(c_HexDigits[(data[index] >> 4) & 0x0FU]);
			text.push_back(c_HexDigits[data[index] & 0x0FU]);
		}
		return text;
	}

	bool HexBytes(const std::string& hex, uint8_t* out, size_t outSize) {
		if (hex.size() != outSize * 2) {
			return false;
		}
		auto nibble = [](char character) -> int {
			if (character >= '0' && character <= '9') {
				return character - '0';
			}
			if (character >= 'a' && character <= 'f') {
				return character - 'a' + 10;
			}
			if (character >= 'A' && character <= 'F') {
				return character - 'A' + 10;
			}
			return -1;
		};
		for (size_t index = 0; index < outSize; ++index) {
			const int high = nibble(hex[index * 2]);
			const int low = nibble(hex[index * 2 + 1]);
			if (high < 0 || low < 0) {
				return false;
			}
			out[index] = static_cast<uint8_t>((high << 4) | low);
		}
		return true;
	}

	bool EstablishSecurePair(std::unique_ptr<NetConnection>& outClient, std::unique_ptr<NetConnection>& outHost, const NetProtocol::AdmissionPolicy& policy, const std::string& clientPassword, const std::string& hostPassword, bool sendCapabilities, uint8_t assignedSlot = 2, uint32_t sessionToken = 0xA1B2C3D4U, uint64_t hostNonce = 0x0102030405060708ULL) {
		(void)hostPassword;
		if (!CreateConnectionPair(outClient, outHost)) {
			return false;
		}
		outHost->ConfigureHostHandshake(policy, assignedSlot, sessionToken, NetProtocol::c_DefaultPort, hostNonce);
		outClient->SetClientPassword(clientPassword);
		if (sendCapabilities && !outClient->SendHandshakeCapabilities()) {
			return false;
		}
		if (!outClient->SendHandshakeRequest(MakeRequest())) {
			return false;
		}
		return WaitFor(
		    [&]() {
			    outHost->Update();
			    outClient->Update();
			    return outClient->IsEstablished() && outHost->IsEstablished();
		    },
		    3000);
	}

	void AppendLe16(std::vector<uint8_t>& out, uint16_t value) {
		out.push_back(static_cast<uint8_t>(value & 0xFFU));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFU));
	}

	void AppendLe32(std::vector<uint8_t>& out, uint32_t value) {
		for (size_t index = 0; index < 4; ++index) {
			out.push_back(static_cast<uint8_t>((value >> (index * 8)) & 0xFFU));
		}
	}

	void AppendLe64(std::vector<uint8_t>& out, uint64_t value) {
		for (size_t index = 0; index < 8; ++index) {
			out.push_back(static_cast<uint8_t>((value >> (index * 8)) & 0xFFU));
		}
	}

	// N4: offer UDP port + HandshakeRequest identity tail shared by both self-test transcript contexts
	// (must match NetConnection::BuildSecurityContext/BuildAuthContext byte-for-byte).
	void AppendSelfTestTranscriptIdentity(std::vector<uint8_t>& context, const NetProtocol::HandshakeRequest& request, uint16_t udpPort) {
		AppendLe16(context, udpPort);
		auto appendString = [&context](const std::string& value) {
			AppendLe16(context, static_cast<uint16_t>(value.size()));
			for (char character: value) {
				context.push_back(static_cast<uint8_t>(character));
			}
		};
		appendString(request.PlayerName);
		appendString(request.ActivityName);
		appendString(request.ScenarioName);
	}

	std::vector<uint8_t> BuildSelfTestSecurityContext(const NetProtocol::HandshakeRequest& request, uint16_t udpPort, uint32_t token, uint8_t slot, uint64_t clientNonce, uint64_t hostNonce, const std::array<uint8_t, 32>& challenge, const NetCrypto::PublicKey& clientPublic, const NetCrypto::PublicKey& hostPublic) {
		std::vector<uint8_t> context;
		context.reserve(256);
		static constexpr uint8_t c_Domain[8] = {'C', 'C', 'N', 'P', '9', 'K', 'E', 'Y'};
		context.insert(context.end(), c_Domain, c_Domain + sizeof(c_Domain));
		AppendLe32(context, NetProtocol::c_ProtocolMagic);
		AppendLe16(context, NetProtocol::c_ProtocolVersion);
		AppendLe16(context, NetProtocol::c_SupportedCryptoSuite);
		AppendLe32(context, token);
		context.push_back(slot);
		context.push_back(0);
		AppendLe64(context, clientNonce);
		AppendLe64(context, hostNonce);
		context.insert(context.end(), challenge.begin(), challenge.end());
		context.insert(context.end(), clientPublic.begin(), clientPublic.end());
		context.insert(context.end(), hostPublic.begin(), hostPublic.end());
		AppendSelfTestTranscriptIdentity(context, request, udpPort);
		return context;
	}

	std::vector<uint8_t> BuildSelfTestAuthContext(const NetProtocol::HandshakeRequest& request, uint16_t udpPort, uint64_t clientNonce, uint64_t hostNonce, uint8_t slot, uint32_t token, const std::array<uint8_t, 32>& challenge, uint16_t offerFlags, uint16_t capabilitiesFlags, const NetCrypto::PublicKey& clientPublic, const NetCrypto::PublicKey& hostPublic) {
		std::vector<uint8_t> context;
		context.reserve(256);
		static constexpr uint8_t c_Domain[8] = {'C', 'C', 'N', 'P', '9', 'A', 'U', 'T'};
		context.insert(context.end(), c_Domain, c_Domain + sizeof(c_Domain));
		AppendLe32(context, NetProtocol::c_ProtocolMagic);
		AppendLe16(context, NetProtocol::c_ProtocolVersion);
		AppendLe16(context, NetProtocol::c_SupportedCryptoSuite);
		AppendLe64(context, clientNonce);
		AppendLe64(context, hostNonce);
		context.push_back(slot);
		AppendLe32(context, token);
		context.insert(context.end(), challenge.begin(), challenge.end());
		AppendLe16(context, offerFlags);
		AppendLe16(context, capabilitiesFlags);
		context.insert(context.end(), clientPublic.begin(), clientPublic.end());
		context.insert(context.end(), hostPublic.begin(), hostPublic.end());
		AppendSelfTestTranscriptIdentity(context, request, udpPort);
		return context;
	}

	bool SendEncodedFrame(NetSocket& rawSocket, uint16_t messageType, const std::vector<uint8_t>& payload) {
		std::vector<uint8_t> frame;
		if (!NetProtocol::EncodeFrame(messageType, payload.empty() ? nullptr : payload.data(), payload.size(), frame)) {
			return false;
		}
		return RawSendAll(rawSocket, frame.data(), frame.size());
	}

	bool TryDecodeBufferedFrame(std::vector<uint8_t>& buffer, uint16_t& outType, std::vector<uint8_t>& outPayload) {
		if (buffer.size() < NetProtocol::c_FrameHeaderBytes) {
			return false;
		}
		uint16_t type = 0;
		uint32_t payloadLength = 0;
		if (!NetProtocol::DecodeFrameHeader(buffer.data(), buffer.size(), type, payloadLength)) {
			return false;
		}
		const size_t frameSize = NetProtocol::c_FrameHeaderBytes + static_cast<size_t>(payloadLength);
		if (buffer.size() < frameSize) {
			return false;
		}
		outType = type;
		outPayload.assign(buffer.begin() + static_cast<std::ptrdiff_t>(NetProtocol::c_FrameHeaderBytes), buffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
		buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(frameSize));
		return true;
	}

	bool PumpAndReceiveFrame(NetConnection& appConnection, NetSocket& rawPeer, std::vector<uint8_t>& rawBuffer, uint16_t& outType, std::vector<uint8_t>& outPayload, int timeoutMs = 2000) {
		const auto startTime = std::chrono::steady_clock::now();
		for (;;) {
			appConnection.Update();
			if (TryDecodeBufferedFrame(rawBuffer, outType, outPayload)) {
				return true;
			}
			uint8_t temp[1024];
			size_t received = 0;
			const NetSocket::IoStatus status = rawPeer.Receive(temp, sizeof(temp), received);
			if (status == NetSocket::IoStatus::Ok) {
				if (received > 0) {
					rawBuffer.insert(rawBuffer.end(), temp, temp + received);
				}
				continue;
			}
			if (status != NetSocket::IoStatus::WouldBlock) {
				return false;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			SleepOneMs();
		}
	}

	bool CreateRawServerPair(std::unique_ptr<NetConnection>& outClient, std::unique_ptr<NetSocket>& outRawServer) {
		NetSocket listener;
		if (!listener.Listen(0, true)) {
			return false;
		}
		const uint16_t port = listener.GetLocalPort();
		if (port == 0) {
			return false;
		}
		auto client = std::make_unique<NetConnection>();
		client->SetHeartbeatIntervalMs(0);
		if (!client->Connect(NetAddress::FromLoopback(port), 1000)) {
			return false;
		}
		std::unique_ptr<NetSocket> accepted;
		WaitFor(
		    [&]() {
			    accepted = listener.Accept();
			    return accepted != nullptr;
		    },
		    1000);
		if (!accepted) {
			return false;
		}
		listener.Close();
		outClient = std::move(client);
		outRawServer = std::move(accepted);
		return true;
	}

	struct RawSecureClientSession {
		NetCrypto::SecretKey Secret{};
		NetCrypto::PublicKey Public{};
		NetCrypto::Key TxKey{};
		NetCrypto::Key RxKey{};
		NetCrypto::Key TxUdpMacKey{};
		NetCrypto::Key RxUdpMacKey{};
		std::vector<uint8_t> SecurityContext;
	};

	bool PerformRawSecureClientHandshake(NetConnection& host, NetSocket& rawClient, const NetProtocol::HandshakeRequest& request, const std::string& password, std::vector<uint8_t>& rawBuffer, RawSecureClientSession& outSession, const NetCrypto::PublicKey* proofPublicOverride = nullptr, bool omitPasswordProof = false, bool returnAfterKeyConfirm = false, const NetProtocol::HandshakeRequest* proofRequestOverride = nullptr, uint16_t proofUdpPortOverride = 0) {
		NetProtocol::HandshakeCapabilities capabilities;
		capabilities.Flags = NetProtocol::c_SecuritySupportedCapabilities;
		capabilities.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
		std::vector<uint8_t> capabilitiesPayload;
		if (!NetProtocol::EncodeHandshakeCapabilitiesPayload(capabilities, capabilitiesPayload) || !SendEncodedFrame(rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeCapabilities), capabilitiesPayload)) {
			return false;
		}
		std::vector<uint8_t> requestPayload;
		if (!NetProtocol::EncodeHandshakeRequestPayload(request, requestPayload) || !SendEncodedFrame(rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), requestPayload)) {
			return false;
		}
		uint16_t frameType = 0;
		std::vector<uint8_t> framePayload;
		if (!PumpAndReceiveFrame(host, rawClient, rawBuffer, frameType, framePayload, 3000) || frameType != static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityOffer)) {
			return false;
		}
		NetProtocol::HandshakeSecurityOffer offer;
		if (!NetProtocol::DecodeHandshakeSecurityOfferPayload(Bytes(framePayload), offer)) {
			return false;
		}
		if (!NetCrypto::GenerateKeyPair(outSession.Public, outSession.Secret)) {
			return false;
		}
		const bool usePassword = !password.empty() && ((offer.Flags & NetProtocol::c_SecurityOfferFlagPasswordRequired) != 0) && !omitPasswordProof;
		NetCrypto::Key passwordKey{};
		if (usePassword) {
			if (!NetCrypto::DerivePasswordKey(password, offer.Challenge.data(), 16, passwordKey)) {
				return false;
			}
		}
		NetProtocol::HandshakeAuth auth;
		auth.Flags = NetProtocol::c_SecurityAuthFlagKeyExchange;
		auth.ClientNonce = request.ClientNonce;
		auth.ClientEphemeralPublicKey = proofPublicOverride ? *proofPublicOverride : outSession.Public;
		auth.AuthProof.fill(0);
		if (usePassword) {
			auth.Flags = static_cast<uint16_t>(auth.Flags | NetProtocol::c_SecurityAuthFlagPasswordProvided);
			const NetProtocol::HandshakeRequest& proofRequest = proofRequestOverride != nullptr ? *proofRequestOverride : request;
			const uint16_t proofUdpPort = proofUdpPortOverride != 0 ? proofUdpPortOverride : offer.UdpPort;
			std::vector<uint8_t> authContext = BuildSelfTestAuthContext(proofRequest, proofUdpPort, request.ClientNonce, offer.HostNonce, offer.AssignedSlot, offer.SessionToken, offer.Challenge, offer.Flags, NetProtocol::c_SecuritySupportedCapabilities, outSession.Public, offer.HostEphemeralPublicKey);
			const bool proofOk = NetCrypto::ComputePasswordProofWithKey(passwordKey, authContext.data(), authContext.size(), offer.Challenge.data(), auth.AuthProof);
			NetCrypto::Wipe(authContext.data(), authContext.size());
			if (!proofOk) {
				NetCrypto::WipeKey(passwordKey);
				return false;
			}
		}
		std::vector<uint8_t> authPayload;
		if (!NetProtocol::EncodeHandshakeAuthPayload(auth, authPayload) || !SendEncodedFrame(rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth), authPayload)) {
			NetCrypto::WipeKey(passwordKey);
			return false;
		}
		NetCrypto::WipeDigest(auth.AuthProof);
		NetCrypto::Wipe(authPayload.data(), authPayload.size());
		NetCrypto::Key sharedKey{};
		if (!NetCrypto::ComputeKeyExchange(outSession.Secret, offer.HostEphemeralPublicKey, sharedKey)) {
			NetCrypto::WipeKey(passwordKey);
			return false;
		}
		NetCrypto::Key boundKey{};
		const NetCrypto::Key* sessionMaterial = &sharedKey;
		if (usePassword) {
			if (!NetCrypto::MixPasswordKey(passwordKey, sharedKey, boundKey)) {
				NetCrypto::WipeKey(passwordKey);
				return false;
			}
			sessionMaterial = &boundKey;
		}
		outSession.SecurityContext = BuildSelfTestSecurityContext(request, offer.UdpPort, offer.SessionToken, offer.AssignedSlot, request.ClientNonce, offer.HostNonce, offer.Challenge, outSession.Public, offer.HostEphemeralPublicKey);
		NetCrypto::Key clientToHost{};
		NetCrypto::Key hostToClient{};
		NetCrypto::Key clientToHostUdp{};
		NetCrypto::Key hostToClientUdp{};
		const bool derived = NetCrypto::DeriveSessionKeys(*sessionMaterial, outSession.SecurityContext.data(), outSession.SecurityContext.size(), clientToHost, hostToClient, clientToHostUdp, hostToClientUdp);
		NetCrypto::WipeKey(passwordKey);
		NetCrypto::WipeKey(boundKey);
		NetCrypto::WipeKey(sharedKey);
		NetCrypto::WipeSecret(outSession.Secret);
		if (!derived) {
			return false;
		}
		outSession.TxKey = clientToHost;
		outSession.RxKey = hostToClient;
		outSession.TxUdpMacKey = clientToHostUdp;
		outSession.RxUdpMacKey = hostToClientUdp;
		NetCrypto::WipeKey(clientToHost);
		NetCrypto::WipeKey(hostToClient);
		NetCrypto::WipeKey(clientToHostUdp);
		NetCrypto::WipeKey(hostToClientUdp);
		std::vector<uint8_t> confirmMessage;
		confirmMessage.reserve(8 + outSession.SecurityContext.size());
		static constexpr uint8_t c_ClientConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'C', 'C', 'F'};
		confirmMessage.insert(confirmMessage.end(), c_ClientConfirmDomain, c_ClientConfirmDomain + sizeof(c_ClientConfirmDomain));
		confirmMessage.insert(confirmMessage.end(), outSession.SecurityContext.begin(), outSession.SecurityContext.end());
		NetCrypto::Digest clientConfirm{};
		const bool confirmComputed = NetCrypto::HashKeyed(clientConfirm.data(), clientConfirm.size(), outSession.TxKey.data(), outSession.TxKey.size(), confirmMessage.data(), confirmMessage.size());
		NetCrypto::Wipe(confirmMessage.data(), confirmMessage.size());
		if (!confirmComputed) {
			return false;
		}
		NetProtocol::HandshakeKeyConfirm confirm;
		confirm.ClientConfirm = clientConfirm;
		NetCrypto::WipeDigest(clientConfirm);
		std::vector<uint8_t> confirmPayload;
		if (!NetProtocol::EncodeHandshakeKeyConfirmPayload(confirm, confirmPayload) || !SendEncodedFrame(rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeKeyConfirm), confirmPayload)) {
			return false;
		}
		if (returnAfterKeyConfirm) {
			return true;
		}
		if (!PumpAndReceiveFrame(host, rawClient, rawBuffer, frameType, framePayload, 3000) || frameType != static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityAccept)) {
			return false;
		}
		NetProtocol::HandshakeSecurityAccept accept;
		if (!NetProtocol::DecodeHandshakeSecurityAcceptPayload(Bytes(framePayload), accept)) {
			return false;
		}
		std::vector<uint8_t> hostMessage;
		hostMessage.reserve(8 + outSession.SecurityContext.size());
		static constexpr uint8_t c_HostConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'H', 'C', 'F'};
		hostMessage.insert(hostMessage.end(), c_HostConfirmDomain, c_HostConfirmDomain + sizeof(c_HostConfirmDomain));
		hostMessage.insert(hostMessage.end(), outSession.SecurityContext.begin(), outSession.SecurityContext.end());
		NetCrypto::Digest expectedHost{};
		const bool expectedComputed = NetCrypto::HashKeyed(expectedHost.data(), expectedHost.size(), outSession.RxKey.data(), outSession.RxKey.size(), hostMessage.data(), hostMessage.size());
		NetCrypto::Wipe(hostMessage.data(), hostMessage.size());
		const bool hostConfirmOk = expectedComputed && NetCrypto::Verify32(expectedHost.data(), accept.HostConfirm.data());
		NetCrypto::WipeDigest(expectedHost);
		return hostConfirmOk;
	}

	bool SendEncryptedControlFrame(NetSocket& rawClient, const RawSecureClientSession& session, uint16_t innerType, const std::vector<uint8_t>& innerPayload, uint64_t sequence, bool tamperCipher, bool tamperMac) {
		std::vector<uint8_t> inner;
		AppendLe16(inner, innerType);
		inner.insert(inner.end(), innerPayload.begin(), innerPayload.end());
		NetCrypto::Nonce nonce{};
		NetCrypto::MakeNonce(sequence, nonce);
		std::vector<uint8_t> cipher;
		NetCrypto::Mac mac{};
		if (!NetCrypto::AeadEncrypt(session.TxKey, nonce, session.SecurityContext.data(), session.SecurityContext.size(), inner.data(), inner.size(), cipher, mac)) {
			return false;
		}
		if (tamperCipher && !cipher.empty()) {
			cipher[0] ^= 0x80;
		}
		if (tamperMac) {
			mac[0] ^= 0x01;
		}
		std::vector<uint8_t> framePayload;
		AppendLe64(framePayload, sequence);
		framePayload.insert(framePayload.end(), cipher.begin(), cipher.end());
		framePayload.insert(framePayload.end(), mac.begin(), mac.end());
		return SendEncodedFrame(rawClient, static_cast<uint16_t>(NetProtocol::MessageType::EncryptedFrame), framePayload);
	}

	bool PurgeHostFrames(NetConnection& host, NetSocket& rawClient, std::vector<uint8_t>& rawBuffer) {
		// Deadline/condition-based pump (was a fixed 10x1 ms loop that could return before the host
		// processed the frame on a loaded CI machine): stop once the host closes, 50 ms pass without
		// any state/byte activity, or the 500 ms cap is reached.
		const auto startTime = std::chrono::steady_clock::now();
		auto lastActivity = startTime;
		for (;;) {
			bool progressed = false;
			const NetConnection::State stateBefore = host.GetState();
			host.Update();
			if (host.GetState() != stateBefore) {
				progressed = true;
			}
			uint8_t temp[1024];
			size_t received = 0;
			while (rawClient.Receive(temp, sizeof(temp), received) == NetSocket::IoStatus::Ok && received > 0) {
				rawBuffer.insert(rawBuffer.end(), temp, temp + received);
				progressed = true;
			}
			const auto now = std::chrono::steady_clock::now();
			if (progressed) {
				lastActivity = now;
			}
			if (host.IsClosed()) {
				return true;
			}
			if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastActivity).count() >= 50) {
				return true;
			}
			if (std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime).count() >= 500) {
				return true;
			}
			SleepOneMs();
		}
	}

	void TestPhase9Security() {
		// NetCrypto known vectors (RFC 7748 X25519, BLAKE2b-512 empty, XChaCha20-Poly1305 RFC vector).
		NetCrypto::SecretKey aliceSecret{};
		NetCrypto::PublicKey aliceExpectedPublic{};
		NetCrypto::SecretKey bobSecret{};
		NetCrypto::PublicKey bobExpectedPublic{};
		NetCrypto::Digest rawShared{};
		const bool vectorHexOk = HexBytes("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", aliceSecret.data(), aliceSecret.size()) && HexBytes("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", aliceExpectedPublic.data(), aliceExpectedPublic.size()) && HexBytes("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bobSecret.data(), bobSecret.size()) && HexBytes("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bobExpectedPublic.data(), bobExpectedPublic.size()) && HexBytes("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", rawShared.data(), rawShared.size());
		NetCrypto::PublicKey alicePublic{};
		NetCrypto::PublicKey bobPublic{};
		const bool publicOk = vectorHexOk && NetCrypto::DerivePublicKey(aliceSecret, alicePublic) && NetCrypto::DerivePublicKey(bobSecret, bobPublic) && alicePublic == aliceExpectedPublic && bobPublic == bobExpectedPublic;
		Check(publicOk, "NetCrypto X25519 public keys match RFC 7748 vector");
		NetCrypto::Key derivedSharedA{};
		NetCrypto::Key derivedSharedB{};
		NetCrypto::Digest expectedShared{};
		NetCrypto::Hash(expectedShared.data(), expectedShared.size(), rawShared.data(), rawShared.size());
		const bool sharedOk = NetCrypto::ComputeKeyExchange(aliceSecret, bobExpectedPublic, derivedSharedA) && NetCrypto::ComputeKeyExchange(bobSecret, aliceExpectedPublic, derivedSharedB) && derivedSharedA == derivedSharedB && derivedSharedA.data()[0] == expectedShared.data()[0] && std::memcmp(derivedSharedA.data(), expectedShared.data(), derivedSharedA.size()) == 0;
		Check(sharedOk, "NetCrypto X25519 key exchange derives the same hashed shared key on both sides (RFC 7748 shared secret)");
		{
			NetCrypto::PublicKey allZeroPublic{};
			NetCrypto::Key allZeroShared{};
			const bool zeroRejected = !NetCrypto::ComputeKeyExchange(aliceSecret, allZeroPublic, allZeroShared) && NetCrypto::IsAllZero(allZeroShared.data(), allZeroShared.size());
			Check(zeroRejected, "NetCrypto rejects all-zero X25519 shared secrets (low-order peer public key)");
			NetCrypto::Key macKey{};
			for (size_t index = 0; index < macKey.size(); ++index) {
				macKey[index] = static_cast<uint8_t>(index * 5U + 1U);
			}
			const uint8_t macPayload[4] = {9, 8, 7, 6};
			NetCrypto::Digest macDirection{};
			NetCrypto::Digest macSlot{};
			NetCrypto::Digest macTick{};
			NetCrypto::Digest macRepeat{};
			const bool macBuilt = NetCrypto::ComputeUdpMac(macKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, 0x12345678U, NetProtocol::c_UdpDirectionClientToHost, 2, 5, macPayload, sizeof(macPayload), macDirection) && NetCrypto::ComputeUdpMac(macKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, 0x12345678U, NetProtocol::c_UdpDirectionHostToClient, 2, 5, macPayload, sizeof(macPayload), macSlot) && NetCrypto::ComputeUdpMac(macKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, 0x12345678U, NetProtocol::c_UdpDirectionClientToHost, 3, 5, macPayload, sizeof(macPayload), macTick) && NetCrypto::ComputeUdpMac(macKey, NetProtocol::c_ProtocolMagic, NetProtocol::c_ProtocolVersion, NetProtocol::c_SupportedCryptoSuite, 0x12345678U, NetProtocol::c_UdpDirectionClientToHost, 2, 5, macPayload, sizeof(macPayload), macRepeat);
			const bool macBindingOk = macBuilt && NetCrypto::Verify32(macDirection.data(), macRepeat.data()) && !NetCrypto::Verify32(macDirection.data(), macSlot.data()) && !NetCrypto::Verify32(macDirection.data(), macTick.data());
			uint8_t badDirectionPayload[26] = {};
			std::vector<uint8_t> securePayload;
			const bool codecRejects = !NetProtocol::EncodeSecureInputPayload(2, 0, 1, macDirection.data(), macPayload, sizeof(macPayload), securePayload) && !NetProtocol::EncodeSecureInputPayload(0, NetProtocol::c_MaxPlayers, 1, macDirection.data(), macPayload, sizeof(macPayload), securePayload) && NetProtocol::EncodeSecureInputPayload(0, 2, 1, macDirection.data(), macPayload, sizeof(macPayload), securePayload);
			(void)badDirectionPayload;
			Check(macBindingOk && codecRejects, "UDP token MAC binds direction/slot/tick (different MACs); secure payload rejects out-of-range direction/slot");
		}

		uint8_t blakeEmpty[64] = {};
		const uint8_t emptyMessage = 0;
		const bool blakeOk = NetCrypto::Hash(blakeEmpty, sizeof(blakeEmpty), &emptyMessage, 0) && HexText(blakeEmpty, sizeof(blakeEmpty)) == "786a02f742015903c6c6fd852552d272912f4740e15847618a86e217f71f5419d25e1031afee585313896444934eb04b903a685b1448b755d56f701afe9be2ce";
		Check(blakeOk, "NetCrypto BLAKE2b-512 empty string matches known vector");

		// XChaCha20-Poly1305 draft-irtf-cfrg-xchacha Section A.3.1 vector (key/nonce 24 bytes/AAD/plaintext).
		const std::string aeadKeyHex = "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f";
		const std::string aeadNonceHex = "404142434445464748494a4b4c4d4e4f5051525354555657";
		const std::string aeadAdHex = "50515253c0c1c2c3c4c5c6c7";
		const std::string aeadCipherHex = "bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b4522f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff921f9664c97637da9768812f615c68b13b52e";
		const std::string aeadTagHex = "c0875924c1c7987947deafd8780acf49";
		const std::string aeadPlain = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
		NetCrypto::Key aeadKey{};
		NetCrypto::Nonce aeadNonce{};
		NetCrypto::Mac aeadTag{};
		uint8_t aeadAd[12] = {};
		const bool aeadHexOk = HexBytes(aeadKeyHex, aeadKey.data(), aeadKey.size()) && HexBytes(aeadNonceHex, aeadNonce.data(), aeadNonce.size()) && HexBytes(aeadAdHex, aeadAd, sizeof(aeadAd)) && HexBytes(aeadTagHex, aeadTag.data(), aeadTag.size());
		std::vector<uint8_t> aeadCipher;
		NetCrypto::Mac aeadComputedTag{};
		const bool aeadEncOk = aeadHexOk && NetCrypto::AeadEncrypt(aeadKey, aeadNonce, aeadAd, sizeof(aeadAd), reinterpret_cast<const uint8_t*>(aeadPlain.data()), aeadPlain.size(), aeadCipher, aeadComputedTag);
		const bool aeadVectorOk = aeadEncOk && HexText(aeadCipher.data(), aeadCipher.size()) == aeadCipherHex && HexText(aeadComputedTag.data(), aeadComputedTag.size()) == aeadTagHex;
		std::vector<uint8_t> aeadRecovered;
		const bool aeadDecOk = aeadEncOk && NetCrypto::AeadDecrypt(aeadKey, aeadNonce, aeadAd, sizeof(aeadAd), aeadCipher.data(), aeadCipher.size(), aeadComputedTag, aeadRecovered) && std::string(aeadRecovered.begin(), aeadRecovered.end()) == aeadPlain;
		Check(aeadVectorOk && aeadDecOk, "NetCrypto XChaCha20-Poly1305 matches draft-irtf-cfrg-xchacha A.3.1 ciphertext/tag vector and decrypts it");

		// Negative AEAD checks are independent of the published-vector boolean so malformed-ciphertext rejection
		// always runs even if a future vector mismatch occurs.
		NetCrypto::Mac badTag = aeadComputedTag;
		badTag[0] ^= 0x01;
		std::vector<uint8_t> unusedPlaintext;
		const bool tamperRejected = aeadEncOk && !NetCrypto::AeadDecrypt(aeadKey, aeadNonce, aeadAd, sizeof(aeadAd), aeadCipher.data(), aeadCipher.size(), badTag, unusedPlaintext);
		std::vector<uint8_t> tamperedCipher = aeadCipher;
		if (!tamperedCipher.empty()) {
			tamperedCipher[0] ^= 0x80;
		}
		const bool cipherTamperRejected = aeadEncOk && !NetCrypto::AeadDecrypt(aeadKey, aeadNonce, aeadAd, sizeof(aeadAd), tamperedCipher.data(), tamperedCipher.size(), aeadComputedTag, unusedPlaintext);
		uint8_t wrongAd[12] = {};
		wrongAd[0] = 1;
		const bool adRejected = aeadEncOk && !NetCrypto::AeadDecrypt(aeadKey, aeadNonce, wrongAd, sizeof(wrongAd), aeadCipher.data(), aeadCipher.size(), aeadComputedTag, unusedPlaintext);
		NetCrypto::Nonce replayNonce{};
		NetCrypto::MakeNonce(2, replayNonce);
		const bool wrongNonceRejected = aeadEncOk && !NetCrypto::AeadDecrypt(aeadKey, replayNonce, aeadAd, sizeof(aeadAd), aeadCipher.data(), aeadCipher.size(), aeadComputedTag, unusedPlaintext);
		Check(tamperRejected && cipherTamperRejected && adRejected && wrongNonceRejected, "NetCrypto AEAD rejects tampered tag/ciphertext, wrong AD and wrong (replayed) nonce");
		// Wrong-key negative: ciphertext authenticated under key A must never decrypt under key B.
		NetCrypto::Key wrongAeadKey = aeadKey;
		wrongAeadKey[0] = static_cast<uint8_t>(wrongAeadKey[0] ^ 0x01U);
		const bool wrongKeyRejected = aeadEncOk && !NetCrypto::AeadDecrypt(wrongAeadKey, aeadNonce, aeadAd, sizeof(aeadAd), aeadCipher.data(), aeadCipher.size(), aeadComputedTag, unusedPlaintext);
		Check(wrongKeyRejected, "NetCrypto AEAD rejects decryption under a different key (wrong-key negative)");

		// Password challenge-response proof (Argon2id + keyed BLAKE2b), wrong password rejected.
		uint8_t passwordChallenge[32] = {};
		for (size_t index = 0; index < sizeof(passwordChallenge); ++index) {
			passwordChallenge[index] = static_cast<uint8_t>(index * 7U + 3U);
		}
		static constexpr char c_AuthContext[] = "NetSelfTestAuthContext";
		NetCrypto::Digest proof{};
		const bool proofOk = NetCrypto::ComputePasswordProof("correct horse", reinterpret_cast<const uint8_t*>(c_AuthContext), sizeof(c_AuthContext) - 1, passwordChallenge, proof) && NetCrypto::VerifyPasswordProof("correct horse", reinterpret_cast<const uint8_t*>(c_AuthContext), sizeof(c_AuthContext) - 1, passwordChallenge, proof);
		const bool wrongRejected = !NetCrypto::VerifyPasswordProof("wrong horse", reinterpret_cast<const uint8_t*>(c_AuthContext), sizeof(c_AuthContext) - 1, passwordChallenge, proof);
		NetCrypto::Digest otherChallengeProof{};
		uint8_t otherChallenge[32] = {};
		otherChallenge[0] = 1;
		const bool otherChallengeOk = NetCrypto::ComputePasswordProof("correct horse", reinterpret_cast<const uint8_t*>(c_AuthContext), sizeof(c_AuthContext) - 1, otherChallenge, otherChallengeProof) && !NetCrypto::VerifyPasswordProof("correct horse", reinterpret_cast<const uint8_t*>(c_AuthContext), sizeof(c_AuthContext) - 1, passwordChallenge, otherChallengeProof);
		Check(proofOk && wrongRejected && otherChallengeOk, "NetCrypto challenge-response proof verifies correct password and rejects wrong password/challenge");

		// HandshakeSecurityAccept decoder validates magic/version/suite like the other handshake decoders.
		{
			NetProtocol::HandshakeSecurityAccept accept;
			accept.HostConfirm.fill(0x5A);
			std::vector<uint8_t> acceptPayload;
			NetProtocol::HandshakeSecurityAccept decoded;
			const bool roundTripOk = NetProtocol::EncodeHandshakeSecurityAcceptPayload(accept, acceptPayload) && NetProtocol::DecodeHandshakeSecurityAcceptPayload(Bytes(acceptPayload), decoded) && decoded.CryptoSuite == NetProtocol::c_SupportedCryptoSuite && decoded.HostConfirm == accept.HostConfirm;
			std::vector<uint8_t> badMagic = acceptPayload;
			if (badMagic.size() >= 4) {
				badMagic[0] = static_cast<uint8_t>(badMagic[0] ^ 0xFFU);
			}
			std::vector<uint8_t> badSuite = acceptPayload;
			if (badSuite.size() >= 8) {
				badSuite[6] = static_cast<uint8_t>(badSuite[6] ^ 0x01U);
			}
			std::vector<uint8_t> truncated = acceptPayload;
			if (!truncated.empty()) {
				truncated.pop_back();
			}
			const bool rejects = !NetProtocol::DecodeHandshakeSecurityAcceptPayload(Bytes(badMagic), decoded) && !NetProtocol::DecodeHandshakeSecurityAcceptPayload(Bytes(badSuite), decoded) && !NetProtocol::DecodeHandshakeSecurityAcceptPayload(Bytes(truncated), decoded);
			Check(roundTripOk && rejects, "HandshakeSecurityAccept decoder round-trips and rejects mutated magic/suite and truncated payloads");
		}

		// N2: pure pending-handshake quota helper (per-IP pending cap + optional global pending cap).
		{
			std::vector<NetProtocol::PendingHandshakePeer> peers;
			peers.push_back({NetAddress::FromIPv4Bytes(127, 0, 0, 1, 40001).IPv4NetworkOrder, false});
			peers.push_back({NetAddress::FromIPv4Bytes(127, 0, 0, 1, 40002).IPv4NetworkOrder, false});
			peers.push_back({NetAddress::FromIPv4Bytes(127, 0, 0, 1, 40003).IPv4NetworkOrder, false});
			peers.push_back({NetAddress::FromIPv4Bytes(127, 0, 0, 1, 40004).IPv4NetworkOrder, true}); // established: not pending
			const uint32_t addressA = peers[0].AddressNetworkOrder;
			const uint32_t addressB = NetAddress::FromIPv4Bytes(127, 0, 0, 2, 40001).IPv4NetworkOrder;
			const NetProtocol::PendingHandshakeQuota aAtQuota = NetProtocol::EvaluatePendingHandshakeQuota(peers, addressA, 3, 16);
			const NetProtocol::PendingHandshakeQuota aUnderQuota = NetProtocol::EvaluatePendingHandshakeQuota(peers, addressA, NetProtocol::c_MaxPendingHandshakesPerIp, 16);
			const NetProtocol::PendingHandshakeQuota bFresh = NetProtocol::EvaluatePendingHandshakeQuota(peers, addressB, 3, 16);
			const NetProtocol::PendingHandshakeQuota bGlobalFull = NetProtocol::EvaluatePendingHandshakeQuota(peers, addressB, 3, 3);
			Check(aAtQuota.PendingFromAddress == 3 && aAtQuota.PendingTotal == 3 && !aAtQuota.Allowed && aUnderQuota.Allowed && bFresh.Allowed && bFresh.PendingFromAddress == 0 && bFresh.PendingTotal == 3 && !bGlobalFull.Allowed, "N2 pending handshake quota rejects a saturated IP, allows another IP, ignores established peers and enforces the global pending cap");
		}

		// Secure handshake: RequireEncryption rejects plaintext clients with typed EncryptionRequired.
		{
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.RequireEncryption = true;
			auto expectReject = [&](const NetProtocol::AdmissionPolicy& rejectPolicy, bool sendCapabilities, NetProtocol::HandshakeRejectReason expected, const std::string& description) {
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetConnection> host;
				if (!CreateConnectionPair(client, host)) {
					Check(false, description);
					return;
				}
				host->ConfigureHostHandshake(rejectPolicy, 2, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
				if (sendCapabilities && !client->SendHandshakeCapabilities()) {
					Check(false, description);
					return;
				}
				if (!client->SendHandshakeRequest(MakeRequest())) {
					Check(false, description);
					return;
				}
				const bool rejected = WaitFor(
				    [&]() {
					    host->Update();
					    client->Update();
					    return client->GetState() == NetConnection::State::Rejected && host->GetState() == NetConnection::State::Rejected;
				    },
				    3000);
				Check(rejected && client->HasReject() && client->GetRejectReason() == expected && host->HasReject() && host->GetRejectReason() == expected, description);
			};
			expectReject(policy, false, NetProtocol::HandshakeRejectReason::EncryptionRequired, "RequireEncryption host rejects plaintext client with typed EncryptionRequired");
			NetProtocol::AdmissionPolicy passwordPolicy = MakePolicy();
			passwordPolicy.PasswordRequired = true;
			passwordPolicy.Password = "host-secret";
			expectReject(passwordPolicy, false, NetProtocol::HandshakeRejectReason::PasswordRequired, "password host rejects client without security capabilities as PasswordRequired");
		}

		// Wrong/missing password over the challenge-response flow.
		{
			NetProtocol::AdmissionPolicy passwordPolicy = MakePolicy();
			passwordPolicy.PasswordRequired = true;
			passwordPolicy.Password = "host-secret";
			auto expectPasswordFailure = [&](const std::string& clientPassword, NetProtocol::HandshakeRejectReason expected, const std::string& description) {
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetConnection> host;
				if (!CreateConnectionPair(client, host)) {
					Check(false, description);
					return;
				}
				host->ConfigureHostHandshake(passwordPolicy, 2, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
				client->SetClientPassword(clientPassword);
				if (!client->SendHandshakeCapabilities() || !client->SendHandshakeRequest(MakeRequest())) {
					Check(false, description);
					return;
				}
				const bool rejected = WaitFor(
				    [&]() {
					    host->Update();
					    client->Update();
					    return client->GetState() == NetConnection::State::Rejected && host->GetState() == NetConnection::State::Rejected;
				    },
				    4000);
				Check(rejected && client->HasReject() && client->GetRejectReason() == expected && host->HasReject() && host->GetRejectReason() == expected, description);
			};
			expectPasswordFailure("", NetProtocol::HandshakeRejectReason::PasswordRequired, "challenge-response rejects missing password with typed PasswordRequired");
			expectPasswordFailure("wrong-secret", NetProtocol::HandshakeRejectReason::AuthFailed, "challenge-response rejects wrong password with typed AuthFailed");
		}

		// Secure established session: AEAD control (Ping/Pong), UDP MAC/anti-replay, password auth flag.
		{
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.PasswordRequired = true;
			policy.Password = "correct-secret";
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			const bool established = EstablishSecurePair(client, host, policy, "correct-secret", "correct-secret", true);
			Check(established && client->IsSecureControlActive() && host->IsSecureControlActive() && client->IsSecureSession() && host->IsSecureSession() && client->WasPasswordAuthenticated() && host->WasPasswordAuthenticated() && client->GetAssignedSlot() == host->GetAssignedSlot() && client->GetSessionToken() == host->GetSessionToken(), "password challenge-response establishes encrypted secure session with matching slot/token");
			bool pingOk = false;
			bool udpMacOk = false;
			bool udpReplayOk = false;
			bool udpTamperOk = false;
			bool udpWindowOk = false;
			bool udpHostToClientOk = false;
			bool udpWrongKeyOk = false;
			if (established) {
				client->SendPing(7);
				pingOk = WaitFor(
				    [&]() {
					    host->Update();
					    client->Update();
					    return client->HasRttSample() && !client->HasOutstandingPing();
				    },
				    1500);
				const uint8_t udpPayload[8] = {1, 2, 3, 4, 5, 6, 7, 8};
				uint8_t clientMac[NetProtocol::c_SecureUdpMacBytes] = {};
				const bool macBuilt = client->ComputeOutboundUdpMac(5, udpPayload, sizeof(udpPayload), clientMac);
				udpMacOk = macBuilt && host->VerifyInboundUdp(5, udpPayload, sizeof(udpPayload), clientMac) == NetConnection::UdpSecurityStatus::Ok;
				udpReplayOk = macBuilt && host->VerifyInboundUdp(5, udpPayload, sizeof(udpPayload), clientMac) == NetConnection::UdpSecurityStatus::ReplayOrTooOld;
				uint8_t tamperedPayload[8] = {1, 2, 3, 4, 5, 6, 7, 9};
				udpTamperOk = macBuilt && host->VerifyInboundUdp(6, tamperedPayload, sizeof(tamperedPayload), clientMac) == NetConnection::UdpSecurityStatus::BadMac;
				uint8_t futureMac[NetProtocol::c_SecureUdpMacBytes] = {};
				uint8_t inWindowMac[NetProtocol::c_SecureUdpMacBytes] = {};
				uint8_t oldMac[NetProtocol::c_SecureUdpMacBytes] = {};
				const bool windowMacs = client->ComputeOutboundUdpMac(300, udpPayload, sizeof(udpPayload), futureMac) && client->ComputeOutboundUdpMac(299, udpPayload, sizeof(udpPayload), inWindowMac) && client->ComputeOutboundUdpMac(10, udpPayload, sizeof(udpPayload), oldMac);
				udpWindowOk = windowMacs && host->VerifyInboundUdp(300, udpPayload, sizeof(udpPayload), futureMac) == NetConnection::UdpSecurityStatus::Ok && host->VerifyInboundUdp(299, udpPayload, sizeof(udpPayload), inWindowMac) == NetConnection::UdpSecurityStatus::Ok && host->VerifyInboundUdp(299, udpPayload, sizeof(udpPayload), inWindowMac) == NetConnection::UdpSecurityStatus::ReplayOrTooOld && host->VerifyInboundUdp(10, udpPayload, sizeof(udpPayload), oldMac) == NetConnection::UdpSecurityStatus::ReplayOrTooOld;
				uint8_t hostMac[NetProtocol::c_SecureUdpMacBytes] = {};
				udpHostToClientOk = host->ComputeOutboundUdpMac(7, udpPayload, sizeof(udpPayload), hostMac) && client->VerifyInboundUdp(7, udpPayload, sizeof(udpPayload), hostMac) == NetConnection::UdpSecurityStatus::Ok && client->VerifyInboundUdp(7, udpPayload, sizeof(udpPayload), hostMac) == NetConnection::UdpSecurityStatus::ReplayOrTooOld;
				uint8_t clientOutboundMac[NetProtocol::c_SecureUdpMacBytes] = {};
				uint8_t hostOutboundMac[NetProtocol::c_SecureUdpMacBytes] = {};
				uint8_t zeroMac[NetProtocol::c_SecureUdpMacBytes] = {};
				const bool wrongMacsBuilt = client->ComputeOutboundUdpMac(320, udpPayload, sizeof(udpPayload), clientOutboundMac) && host->ComputeOutboundUdpMac(321, udpPayload, sizeof(udpPayload), hostOutboundMac);
				udpWrongKeyOk = wrongMacsBuilt && client->VerifyInboundUdp(320, udpPayload, sizeof(udpPayload), clientOutboundMac) == NetConnection::UdpSecurityStatus::BadMac && host->VerifyInboundUdp(321, udpPayload, sizeof(udpPayload), hostOutboundMac) == NetConnection::UdpSecurityStatus::BadMac && host->VerifyInboundUdp(322, udpPayload, sizeof(udpPayload), zeroMac) == NetConnection::UdpSecurityStatus::BadMac;
			}
			Check(pingOk, "secure session Ping/Pong control round-trip works over AEAD frames");
			Check(udpMacOk && udpReplayOk && udpTamperOk && udpWindowOk && udpHostToClientOk && udpWrongKeyOk, "secure UDP token MAC verifies directions, accepts in-window out-of-order ticks, rejects tampered/duplicated/out-of-window/wrong-direction/unknown MACs");
		}

		// Secure RequireEncryption established without password.
		{
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.RequireEncryption = true;
			std::unique_ptr<NetConnection> client;
			std::unique_ptr<NetConnection> host;
			const bool established = EstablishSecurePair(client, host, policy, "", "", true);
			Check(established && client->IsSecureControlActive() && host->IsSecureControlActive() && !client->WasPasswordAuthenticated() && !host->WasPasswordAuthenticated(), "RequireEncryption without password establishes AEAD session with no password auth");
		}

		// Log redaction: password values never appear verbatim in structured log lines.
		{
			const std::string line = NetLog::FormatLine(0, "security", "password=SuperSecretValue login=challenge", 1234);
			Check(line.find("SuperSecretValue") == std::string::npos && line.find("password=<redacted>") != std::string::npos, "structured NetLog redacts password values and logs only non-secret login state");
			const std::string securityLine = NetLog::FormatLine(0, "security", "encrypted=1 login=challenge host_auth=password suite=1", 1234);
			Check(securityLine.find("host_auth=password") != std::string::npos && securityLine.find("<redacted>") == std::string::npos, "structured NetLog keeps host_auth=password visible for password-authenticated sessions");
		}

		// NetPortMapper pure parsers.
		{
			std::string host;
			uint16_t port = 0;
			std::string path;
			const bool urlOk = NetPortMapper::ParseHttpUrl("http://127.0.0.1:8080/desc.xml", host, port, path) && host == "127.0.0.1" && port == 8080 && path == "/desc.xml" && !NetPortMapper::ParseHttpUrl("https://127.0.0.1/desc.xml", host, port, path) && !NetPortMapper::ParseHttpUrl("http://127.0.0.1:99999/desc.xml", host, port, path);
			const std::string httpResponse = "HTTP/1.1 200 OK\r\nLOCATION: http://127.0.0.1:1234/desc.xml\r\nST: upnp:rootdevice\r\n\r\n";
			std::string location;
			const bool headerOk = NetPortMapper::ExtractHeaderValue(httpResponse, "location", location) && location == "http://127.0.0.1:1234/desc.xml" && !NetPortMapper::ExtractHeaderValue(httpResponse, "missing", location);
			const std::string description = "<root><device><serviceList><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/control</controlURL></service></serviceList></device></root>";
			const std::string badServiceType = "<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/control&quot;</controlURL></service></root>";
			const std::string badServiceUrl = "<root><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/control http://evil</controlURL></service></root>";
			std::string serviceType;
			std::string controlUrl;
			const bool serviceOk = NetPortMapper::ExtractWanServiceControlUrl(description, serviceType, controlUrl) && serviceType == "urn:schemas-upnp-org:service:WANIPConnection:1" && controlUrl == "/control" && !NetPortMapper::ExtractWanServiceControlUrl("<root></root>", serviceType, controlUrl) && !NetPortMapper::ExtractWanServiceControlUrl(badServiceType, serviceType, controlUrl) && !NetPortMapper::ExtractWanServiceControlUrl(badServiceUrl, serviceType, controlUrl) && !NetPortMapper::ParseHttpUrl("http://127.0.0.1:8080/desc.xml\r\nInjected: 1", host, port, path) && !NetPortMapper::ParseHttpUrl("http://127.0.0.1:8080/desc<x>", host, port, path);
			uint8_t natResponse[16] = {0, 0x81, 0, 0, 0, 0, 0, 1, 0x12, 0x34, 0x12, 0x34, 0, 0, 0x0E, 0x10};
			uint16_t resultCode = 99;
			uint16_t responseInternal = 0;
			uint16_t responseExternal = 0;
			uint32_t lifetime = 0;
			NetPortMapper::NatPmpStatus status = NetPortMapper::NatPmpStatus::Malformed;
			const bool natParseOk = NetPortMapper::ParseNatPmpResponse(natResponse, sizeof(natResponse), 1, resultCode, responseInternal, responseExternal, lifetime, status) && status == NetPortMapper::NatPmpStatus::Ok && resultCode == 0 && responseInternal == 0x1234 && responseExternal == 0x1234 && lifetime == 3600;
			uint8_t malformedNat[4] = {0, 0x81, 0, 0};
			const bool natMalformedRejected = !NetPortMapper::ParseNatPmpResponse(malformedNat, sizeof(malformedNat), 1, resultCode, responseInternal, responseExternal, lifetime, status);
			Check(urlOk && headerOk && serviceOk && natParseOk && natMalformedRejected, "NetPortMapper bounded URL/header/tag/NAT-PMP parsers accept valid data and reject malformed input");
		}

		// Mock NAT-PMP loopback server: success + unmap, failure, malformed, timeout.
		{
			auto runNatPmpMock = [&](int mode, bool expectMapped, const std::string& description, bool expectUnmap, int minUnmaps = 2) {
				NetSocket mockSocket;
				if (!mockSocket.BindUdp(0, true, false)) {
					Check(false, description);
					return;
				}
				const uint16_t mockPort = mockSocket.GetLocalPort();
				std::atomic<bool> stop{false};
				std::atomic<int> unmapCount{0};
				std::thread responder([&]() {
					uint8_t buffer[64];
					for (;;) {
						if (stop.load()) {
							break;
						}
						NetAddress source;
						size_t received = 0;
						const NetSocket::IoStatus status = mockSocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
						if (status == NetSocket::IoStatus::Ok && received == 12 && buffer[0] == 0 && (buffer[1] == 1 || buffer[1] == 2)) {
							const uint32_t lifetime = (static_cast<uint32_t>(buffer[8]) << 24) | (static_cast<uint32_t>(buffer[9]) << 16) | (static_cast<uint32_t>(buffer[10]) << 8) | static_cast<uint32_t>(buffer[11]);
							if (lifetime == 0) {
								++unmapCount;
							}
							if (mode == 2) {
								uint8_t malformed[4] = {0, 0x81, 0, 0};
								size_t sent = 0;
								mockSocket.SendTo(malformed, sizeof(malformed), source, sent);
								continue;
							}
							uint8_t response[16] = {};
							response[0] = 0;
							response[1] = static_cast<uint8_t>(0x80U | buffer[1]);
							response[2] = 0;
							const bool protocolFail = mode == 1 || (mode == 3 && buffer[1] == 2);
							response[3] = protocolFail ? 2 : 0;
							response[4] = 0;
							response[5] = 0;
							response[6] = 0;
							response[7] = 1;
							response[8] = buffer[4];
							response[9] = buffer[5];
							response[10] = buffer[6];
							response[11] = buffer[7];
							response[12] = 0;
							response[13] = 0;
							response[14] = 0x0E;
							response[15] = 0x10;
							size_t sent = 0;
							mockSocket.SendTo(response, sizeof(response), source, sent);
						}
						SleepOneMs();
					}
				});
				NetPortMapper mapper;
				NetPortMapper::Config config;
				config.InternalPort = 47600;
				config.TimeoutMs = 600;
				config.EnableUpnp = false;
				config.GatewayIPv4 = "127.0.0.1";
				config.NatPmpPort = mockPort;
				config.AllowLoopbackTestEndpoints = true;
				const NetPortMapper::Result result = mapper.Start(config);
				const bool mappedOk = result.Mapped == expectMapped && result.Attempted && mapper.IsMapped() == expectMapped && result.Method == (expectMapped ? "natpmp" : (result.Method.empty() ? "none" : result.Method));
				mapper.Stop();
				stop.store(true);
				responder.join();
				const bool unmapOk = !expectUnmap || unmapCount.load() >= minUnmaps;
				Check(mappedOk && unmapOk, description);
			};
			runNatPmpMock(0, true, "mock NAT-PMP maps TCP+UDP over loopback UDP 5351 mock and unmaps on Stop", true);
			runNatPmpMock(1, false, "mock NAT-PMP result error fails best-effort without crashing", false);
			runNatPmpMock(2, false, "mock NAT-PMP malformed response fails closed", false);
			runNatPmpMock(3, false, "partial NAT-PMP mapping is not reported mapped and its successful protocol is unmapped on Stop", true, 1);
			NetSocket closedSocket;
			closedSocket.BindUdp(0, true, false);
			const uint16_t deadPort = closedSocket.GetLocalPort();
			closedSocket.Close();
			NetPortMapper timeoutMapper;
			NetPortMapper::Config timeoutConfig;
			timeoutConfig.InternalPort = 47600;
			timeoutConfig.TimeoutMs = 120;
			timeoutConfig.EnableUpnp = false;
			timeoutConfig.GatewayIPv4 = "127.0.0.1";
			timeoutConfig.NatPmpPort = deadPort;
			timeoutConfig.AllowLoopbackTestEndpoints = true;
			const NetPortMapper::Result timeoutResult = timeoutMapper.Start(timeoutConfig);
			Check(!timeoutResult.Mapped && timeoutResult.NatPmpAttempted, "NAT-PMP timeout is bounded and fails best-effort");
			NetPortMapper disabledMapper;
			NetPortMapper::Config disabledConfig;
			disabledConfig.EnableNatPmp = false;
			disabledConfig.EnableUpnp = false;
			const NetPortMapper::Result disabledResult = disabledMapper.Start(disabledConfig);
			Check(!disabledResult.Attempted && !disabledResult.Mapped && disabledResult.Method == "disabled", "disabled UPnP/NAT-PMP setting performs no mapping activity");
		}

		// Mock UPnP loopback SSDP + HTTP description + SOAP Add/Delete server.
		{
			auto runUpnpMock = [&](bool validDescription, bool expectMapped, const std::string& description, bool failUdp = false, bool expectPartialDelete = false, bool mismatchLocationHost = false) {
				NetSocket listener;
				if (!listener.Listen(0, true)) {
					Check(false, description);
					return;
				}
				const uint16_t httpPort = listener.GetLocalPort();
				NetSocket ssdpSocket;
				if (!ssdpSocket.BindUdp(0, true, false)) {
					listener.Close();
					Check(false, description);
					return;
				}
				const uint16_t ssdpPort = ssdpSocket.GetLocalPort();
				std::atomic<bool> stop{false};
				std::atomic<int> addCount{0};
				std::atomic<int> deleteCount{0};
				std::thread httpThread([&]() {
					for (;;) {
						if (stop.load()) {
							break;
						}
						std::unique_ptr<NetSocket> connection = listener.Accept();
						if (!connection) {
							SleepOneMs();
							continue;
						}
						std::string request;
						const uint64_t deadline = NetProtocol::GetMonotonicTimeMicroseconds() / 1000ULL + 1000ULL;
						while (request.size() < 16384 && NetProtocol::GetMonotonicTimeMicroseconds() / 1000ULL < deadline) {
							uint8_t temp[1024];
							size_t received = 0;
							const NetSocket::IoStatus status = connection->Receive(temp, sizeof(temp), received);
							if (status == NetSocket::IoStatus::Ok && received > 0) {
								request.append(reinterpret_cast<const char*>(temp), received);
								if (request.find("\r\n\r\n") != std::string::npos) {
									const size_t headerEnd = request.find("\r\n\r\n");
									const std::string headers = request.substr(0, headerEnd);
									size_t contentLength = 0;
									const size_t clPos = headers.find("CONTENT-LENGTH:");
									if (clPos != std::string::npos) {
										contentLength = std::strtoul(headers.c_str() + clPos + 15, nullptr, 10);
									}
									if (request.size() >= headerEnd + 4 + contentLength) {
										break;
									}
								}
							} else if (status == NetSocket::IoStatus::WouldBlock) {
								SleepOneMs();
							} else {
								break;
							}
						}
						if (request.compare(0, 4, "GET ") == 0) {
							const std::string body = validDescription ? "<root><device><serviceList><service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType><controlURL>/control</controlURL></service></serviceList></device></root>" : "<root>not-a-gateway</root>";
							const std::string response = "HTTP/1.1 200 OK\r\nCONTENT-TYPE: text/xml\r\nCONTENT-LENGTH: " + std::to_string(body.size()) + "\r\nCONNECTION: close\r\n\r\n" + body;
							size_t sent = 0;
							connection->Send(reinterpret_cast<const uint8_t*>(response.data()), response.size(), sent);
						} else if (request.compare(0, 5, "POST ") == 0) {
							const bool addRequest = request.find("AddPortMapping") != std::string::npos;
							const bool failThis = failUdp && addRequest && request.find("<NewProtocol>UDP") != std::string::npos;
							if (addRequest && !failThis) {
								++addCount;
							}
							if (request.find("DeletePortMapping") != std::string::npos) {
								++deleteCount;
							}
							const std::string body = failThis
							                             ? std::string("<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><detail><UPnPError><errorCode>718</errorCode></UPnPError></detail></s:Fault></s:Body></s:Envelope>")
							                             : std::string("<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><u:AddPortMappingResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\"/></s:Body></s:Envelope>");
							const std::string response = "HTTP/1.1 200 OK\r\nCONTENT-TYPE: text/xml\r\nCONTENT-LENGTH: " + std::to_string(body.size()) + "\r\nCONNECTION: close\r\n\r\n" + body;
							size_t sent = 0;
							connection->Send(reinterpret_cast<const uint8_t*>(response.data()), response.size(), sent);
						}
						connection->Close();
					}
				});
				std::thread ssdpThread([&]() {
					for (;;) {
						if (stop.load()) {
							break;
						}
						uint8_t buffer[1024];
						NetAddress source;
						size_t received = 0;
						const NetSocket::IoStatus status = ssdpSocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
						if (status == NetSocket::IoStatus::Ok) {
							const std::string request(reinterpret_cast<const char*>(buffer), received);
							if (request.find("M-SEARCH") != std::string::npos) {
								const std::string locationHost = mismatchLocationHost ? "10.0.0.1" : "127.0.0.1";
								const std::string response = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nLOCATION: http://" + locationHost + ":" + std::to_string(httpPort) + "/desc.xml\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
								size_t sent = 0;
								ssdpSocket.SendTo(reinterpret_cast<const uint8_t*>(response.data()), response.size(), source, sent);
							}
						} else {
							SleepOneMs();
						}
					}
				});
				NetPortMapper mapper;
				NetPortMapper::Config config;
				config.InternalPort = 47600;
				config.TimeoutMs = 800;
				config.EnableNatPmp = false;
				config.EnableUpnp = true;
				config.SsdpAddress = "127.0.0.1";
				config.SsdpPort = ssdpPort;
				config.LocalIPv4 = "127.0.0.1";
				config.AllowLoopbackTestEndpoints = true;
				const NetPortMapper::Result result = mapper.Start(config);
				const bool mappedOk = result.Mapped == expectMapped && result.Attempted && result.UpnpAttempted && mapper.IsMapped() == expectMapped;
				if (expectMapped || expectPartialDelete) {
					mapper.Stop();
				}
				stop.store(true);
				httpThread.join();
				ssdpThread.join();
				listener.Close();
				ssdpSocket.Close();
				bool countsOk = true;
				if (expectMapped) {
					countsOk = addCount.load() >= 2 && deleteCount.load() >= 2;
				} else if (expectPartialDelete) {
					countsOk = addCount.load() >= 1 && deleteCount.load() >= 1;
				} else if (mismatchLocationHost) {
					countsOk = addCount.load() == 0 && deleteCount.load() == 0;
				}
				Check(mappedOk && countsOk, description);
			};
			runUpnpMock(true, true, "mock UPnP SSDP + description + SOAP maps TCP+UDP over loopback and deletes on Stop");
			runUpnpMock(false, false, "mock UPnP malformed description fails best-effort");
			runUpnpMock(true, false, "partial UPnP mapping is not reported mapped and its successful TCP mapping is deleted on Stop", true, true);
			runUpnpMock(true, false, "UPnP LOCATION host differing from the SSDP responder IP is rejected (no SSRF)", false, false, true);
			// SSDP timeout: no responder.
			NetSocket deadSsdpSocket;
			deadSsdpSocket.BindUdp(0, true, false);
			const uint16_t deadSsdpPort = deadSsdpSocket.GetLocalPort();
			deadSsdpSocket.Close();
			NetPortMapper timeoutMapper;
			NetPortMapper::Config timeoutConfig;
			timeoutConfig.EnableNatPmp = false;
			timeoutConfig.EnableUpnp = true;
			timeoutConfig.SsdpAddress = "127.0.0.1";
			timeoutConfig.SsdpPort = deadSsdpPort;
			timeoutConfig.TimeoutMs = 120;
			timeoutConfig.AllowLoopbackTestEndpoints = true;
			const NetPortMapper::Result timeoutResult = timeoutMapper.Start(timeoutConfig);
			Check(!timeoutResult.Mapped && timeoutResult.UpnpAttempted, "mock UPnP SSDP timeout is bounded and fails best-effort");
		}

		// Phase 9 security review regression coverage (H1/H2/H3/M1/M2/M4).
		{
			NetConnection::ResetAuthAttemptRateLimiter();
			const std::string testPassword = "selftest-only-password";
			NetProtocol::AdmissionPolicy securePasswordPolicy = MakePolicy();
			securePasswordPolicy.RequireEncryption = true;
			securePasswordPolicy.PasswordRequired = true;
			securePasswordPolicy.Password = testPassword;
			NetProtocol::PingMessage probePing;
			probePing.Sequence = 1;
			probePing.SentTimestampUs = 123;
			std::vector<uint8_t> pingPayload;
			NetProtocol::EncodePingPayload(probePing, pingPayload);

			auto sendCapsAndRequest = [](NetSocket& rawSocket) -> bool {
				NetProtocol::HandshakeCapabilities capabilities;
				capabilities.Flags = NetProtocol::c_SecuritySupportedCapabilities;
				capabilities.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
				std::vector<uint8_t> capsPayload;
				if (!NetProtocol::EncodeHandshakeCapabilitiesPayload(capabilities, capsPayload) || !SendEncodedFrame(rawSocket, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeCapabilities), capsPayload)) {
					return false;
				}
				std::vector<uint8_t> requestPayload;
				if (!NetProtocol::EncodeHandshakeRequestPayload(MakeRequest(), requestPayload)) {
					return false;
				}
				return SendEncodedFrame(rawSocket, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), requestPayload);
			};

			// H1/H3 positive raw client handshake + encrypted frame replay rejection.
			{
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				bool positive = false;
				std::vector<uint8_t> rawBuffer;
				if (CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x22334455U, NetProtocol::c_DefaultPort, 0x0102030405060708ULL)) {
					positive = PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session);
				}
				Check(positive && host && host->IsEstablished() && host->IsSecureControlActive() && host->WasPasswordAuthenticated(), "raw client password+encryption handshake succeeds against host (proof binds keys; host confirm verified)");
				if (positive && rawClient && host) {
					const bool sent = SendEncryptedControlFrame(*rawClient, session, static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingPayload, 1, false, false);
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					const bool accepted = sent && host->IsEstablished() && host->IsSecureControlActive();
					SendEncryptedControlFrame(*rawClient, session, static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingPayload, 1, false, false);
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(accepted && host->GetState() == NetConnection::State::ProtocolError, "AEAD control frame accepted at expected sequence; replayed sequence rejected as ProtocolError");
				} else {
					Check(false, "AEAD control frame accepted at expected sequence; replayed sequence rejected as ProtocolError");
				}
			}

			// M4: tampered encrypted frame rejected.
			{
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				std::vector<uint8_t> rawBuffer;
				const bool positive = CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x22334455U, NetProtocol::c_DefaultPort, 0x0102030405060708ULL) && PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session);
				if (positive) {
					SendEncryptedControlFrame(*rawClient, session, static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingPayload, 1, true, false);
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(host->GetState() == NetConnection::State::ProtocolError && host->GetRejectDetail().find("authentication failed") != std::string::npos, "tampered AEAD control ciphertext fails authentication and closes with ProtocolError");
				} else {
					Check(false, "tampered AEAD control ciphertext fails authentication and closes with ProtocolError");
				}
			}

			// M4: plaintext control frame after key exchange rejected.
			{
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				std::vector<uint8_t> rawBuffer;
				const bool positive = CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x22334455U, NetProtocol::c_DefaultPort, 0x0102030405060708ULL) && PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session);
				if (positive) {
					const bool sentPlaintext = SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::Ping), pingPayload);
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(sentPlaintext && host->GetState() == NetConnection::State::ProtocolError && host->GetRejectDetail().find("plaintext control frame rejected") != std::string::npos, "plaintext control frame after key exchange is rejected as ProtocolError");
				} else {
					Check(false, "plaintext control frame after key exchange is rejected as ProtocolError");
				}
			}

			// H1: proof bound to ephemeral keys - substitute the client ephemeral public key while forwarding proof.
			{
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				std::vector<uint8_t> rawBuffer;
				NetCrypto::PublicKey substitutedPublic{};
				NetCrypto::SecretKey substitutedSecret{};
				NetCrypto::GenerateKeyPair(substitutedPublic, substitutedSecret);
				const bool ran = CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x22334455U, NetProtocol::c_DefaultPort, 0x0102030405060708ULL) && PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session, &substitutedPublic, false, true);
				if (ran) {
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(host->GetState() == NetConnection::State::Rejected && host->HasReject() && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::AuthFailed, "H1 ClientEphemeralPublicKey substitution invalidates the password proof (AuthFailed)");
				} else {
					Check(false, "H1 ClientEphemeralPublicKey substitution invalidates the password proof (AuthFailed)");
				}
			}

			// N4: transcript binding includes the offer UDP port and the HandshakeRequest identity
			// (player/activity/scenario). A proof computed with a tampered port or name is rejected.
			{
				const uint16_t tamperedPort = static_cast<uint16_t>(NetProtocol::c_DefaultPort + 1);
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				std::vector<uint8_t> rawBuffer;
				const bool ran = CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x66778899U, NetProtocol::c_DefaultPort, 0x0102030405060708ULL) && PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session, nullptr, false, true, nullptr, tamperedPort);
				if (ran) {
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(host->GetState() == NetConnection::State::Rejected && host->HasReject() && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::AuthFailed, "N4 tampered HandshakeSecurityOffer udpPort invalidates the password proof (AuthFailed)");
				} else {
					Check(false, "N4 tampered HandshakeSecurityOffer udpPort invalidates the password proof (AuthFailed)");
				}
			}
			{
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				RawSecureClientSession session;
				std::vector<uint8_t> rawBuffer;
				NetProtocol::HandshakeRequest tamperedRequest = MakeRequest();
				tamperedRequest.PlayerName = "Tampered";
				const bool ran = CreateRawHostPair(rawClient, host, securePasswordPolicy, 2, 0x6677889AU, NetProtocol::c_DefaultPort, 0x0102030405060708ULL) && PerformRawSecureClientHandshake(*host, *rawClient, MakeRequest(), testPassword, rawBuffer, session, nullptr, false, true, &tamperedRequest, 0);
				if (ran) {
					PurgeHostFrames(*host, *rawClient, rawBuffer);
					Check(host->GetState() == NetConnection::State::Rejected && host->HasReject() && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::AuthFailed, "N4 tampered HandshakeRequest PlayerName invalidates the password proof (AuthFailed)");
				} else {
					Check(false, "N4 tampered HandshakeRequest PlayerName invalidates the password proof (AuthFailed)");
				}
			}

			// N4 residual: request identity fields are normalized (control characters stripped, wire byte
			// caps enforced) before encoding and storing, so local control-character input matches the
			// host's decoded copy and both transcripts stay byte-identical (previously AuthFailed).
			{
				NetProtocol::HandshakeRequest controlRequest = MakeRequest();
				controlRequest.ActivityName = "Net\x01"
				                              "Test";
				controlRequest.ScenarioName = "Net\x7f"
				                              "TestArena";
				controlRequest.PlayerName = "Loop\x01"
				                            "back";
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetConnection> host;
				if (CreateConnectionPair(client, host)) {
					host->ConfigureHostHandshake(securePasswordPolicy, 2, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
					client->SetClientPassword(testPassword);
					bool established = client->SendHandshakeCapabilities() && client->SendHandshakeRequest(controlRequest);
					const uint64_t deadline = NetProtocol::GetMonotonicTimeMicroseconds() + 4000000ULL;
					while (established && !(client->IsEstablished() && host->IsEstablished()) && !client->IsClosed() && !host->IsClosed() && NetProtocol::GetMonotonicTimeMicroseconds() < deadline) {
						host->Update();
						client->Update();
						SleepOneMs();
					}
					established = established && client->IsEstablished() && host->IsEstablished();
					Check(established && client->IsSecureControlActive() && host->IsSecureControlActive() && client->WasPasswordAuthenticated() && host->WasPasswordAuthenticated() && host->GetRemotePlayerName() == "Loopback", "N4 control-character request identity is normalized before encode/store: secure password handshake succeeds (previously AuthFailed)");
				} else {
					Check(false, "N4 control-character request identity is normalized before encode/store: secure password handshake succeeds (previously AuthFailed)");
				}
			}

			// H3: client rejects fake host (no password) / corrupted host proof.
			auto runHostProofRejection = [&](bool fakeHostWithoutPassword, bool corruptHostConfirm, const std::string& description) {
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetSocket> rawServer;
				if (!CreateRawServerPair(client, rawServer)) {
					Check(false, description);
					return;
				}
				client->SetClientPassword(testPassword);
				NetProtocol::HandshakeRequest request = MakeRequest();
				if (!client->SendHandshakeCapabilities() || !client->SendHandshakeRequest(request)) {
					Check(false, description);
					return;
				}
				NetProtocol::HandshakeSecurityOffer offer;
				offer.Flags = static_cast<uint16_t>(NetProtocol::c_SecurityOfferFlagEncryptionRequired | NetProtocol::c_SecurityOfferFlagPasswordRequired);
				offer.AssignedSlot = 2;
				offer.SessionToken = 0x22334455U;
				offer.UdpPort = NetProtocol::c_DefaultPort;
				offer.HostNonce = 0x1111222233334444ULL;
				for (size_t index = 0; index < offer.Challenge.size(); ++index) {
					offer.Challenge[index] = static_cast<uint8_t>(index * 3U + 1U);
				}
				NetCrypto::SecretKey hostSecret{};
				NetCrypto::GenerateKeyPair(offer.HostEphemeralPublicKey, hostSecret);
				std::vector<uint8_t> offerPayload;
				if (!NetProtocol::EncodeHandshakeSecurityOfferPayload(offer, offerPayload) || !SendEncodedFrame(*rawServer, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityOffer), offerPayload)) {
					Check(false, description);
					return;
				}
				std::vector<uint8_t> rawBuffer;
				uint16_t frameType = 0;
				std::vector<uint8_t> framePayload;
				NetProtocol::HandshakeAuth auth;
				bool gotAuth = false;
				for (int frameIndex = 0; frameIndex < 6 && !gotAuth; ++frameIndex) {
					if (!PumpAndReceiveFrame(*client, *rawServer, rawBuffer, frameType, framePayload, 2000)) {
						break;
					}
					if (frameType == static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth)) {
						gotAuth = NetProtocol::DecodeHandshakeAuthPayload(Bytes(framePayload), auth);
					}
				}
				if (!gotAuth) {
					Check(false, description);
					return;
				}
				NetCrypto::Key sharedKey{};
				if (!NetCrypto::ComputeKeyExchange(hostSecret, auth.ClientEphemeralPublicKey, sharedKey)) {
					Check(false, description);
					return;
				}
				NetCrypto::Key materialKey = sharedKey;
				NetCrypto::Key passwordKey{};
				if (!fakeHostWithoutPassword) {
					NetCrypto::DerivePasswordKey(testPassword, offer.Challenge.data(), 16, passwordKey);
					NetCrypto::Key boundKey{};
					NetCrypto::MixPasswordKey(passwordKey, sharedKey, boundKey);
					materialKey = boundKey;
				}
				const std::vector<uint8_t> keyContext = BuildSelfTestSecurityContext(MakeRequest(), offer.UdpPort, offer.SessionToken, offer.AssignedSlot, auth.ClientNonce, offer.HostNonce, offer.Challenge, auth.ClientEphemeralPublicKey, offer.HostEphemeralPublicKey);
				NetCrypto::Key c2h{};
				NetCrypto::Key h2c{};
				NetCrypto::Key c2hUdp{};
				NetCrypto::Key h2cUdp{};
				if (!NetCrypto::DeriveSessionKeys(materialKey, keyContext.data(), keyContext.size(), c2h, h2c, c2hUdp, h2cUdp)) {
					Check(false, description);
					return;
				}
				std::vector<uint8_t> hostMessage;
				static constexpr uint8_t c_HostConfirmDomain[8] = {'C', 'C', 'N', 'P', '9', 'H', 'C', 'F'};
				hostMessage.insert(hostMessage.end(), c_HostConfirmDomain, c_HostConfirmDomain + sizeof(c_HostConfirmDomain));
				hostMessage.insert(hostMessage.end(), keyContext.begin(), keyContext.end());
				NetCrypto::Digest hostConfirm{};
				NetCrypto::HashKeyed(hostConfirm.data(), hostConfirm.size(), h2c.data(), h2c.size(), hostMessage.data(), hostMessage.size());
				if (corruptHostConfirm) {
					hostConfirm[0] ^= 0x01;
				}
				NetProtocol::HandshakeSecurityAccept accept;
				accept.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
				accept.HostConfirm = hostConfirm;
				std::vector<uint8_t> acceptPayload;
				if (!NetProtocol::EncodeHandshakeSecurityAcceptPayload(accept, acceptPayload) || !SendEncodedFrame(*rawServer, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityAccept), acceptPayload)) {
					Check(false, description);
					return;
				}
				const bool rejected = WaitFor(
				    [&]() {
					    client->Update();
					    return client->GetState() == NetConnection::State::Rejected || client->GetState() == NetConnection::State::ProtocolError;
				    },
				    2000);
				Check(rejected && client->HasReject() && client->GetRejectReason() == NetProtocol::HandshakeRejectReason::AuthFailed && !client->IsEstablished() && !client->IsSecureControlActive() && !client->WasPasswordAuthenticated(), description);
			};
			runHostProofRejection(true, false, "H3 fake host without the password cannot produce a valid HostConfirm; client rejects AuthFailed");
			runHostProofRejection(false, true, "H3 corrupted host proof (bit flip) is rejected AuthFailed");

			// M1: post-offer plaintext HandshakeResponse downgrade rejected.
			{
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetSocket> rawServer;
				if (CreateRawServerPair(client, rawServer) && client->SendHandshakeCapabilities() && client->SendHandshakeRequest(MakeRequest())) {
					NetProtocol::HandshakeSecurityOffer offer;
					offer.Flags = NetProtocol::c_SecurityOfferFlagEncryptionRequired;
					offer.AssignedSlot = 2;
					offer.SessionToken = 0x22334455U;
					offer.UdpPort = NetProtocol::c_DefaultPort;
					offer.HostNonce = 0x1111222233334444ULL;
					NetCrypto::SecretKey hostSecret{};
					NetCrypto::GenerateKeyPair(offer.HostEphemeralPublicKey, hostSecret);
					std::vector<uint8_t> offerPayload;
					std::vector<uint8_t> responsePayload;
					NetProtocol::HandshakeResponse response;
					response.AssignedSlot = 2;
					response.SessionToken = 0x22334455U;
					response.UdpPort = NetProtocol::c_DefaultPort;
					response.HostNonce = 0x1111222233334444ULL;
					const bool sent = NetProtocol::EncodeHandshakeSecurityOfferPayload(offer, offerPayload) && SendEncodedFrame(*rawServer, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeSecurityOffer), offerPayload) && NetProtocol::EncodeHandshakeResponsePayload(response, responsePayload) && SendEncodedFrame(*rawServer, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeResponse), responsePayload);
					const bool rejected = sent && WaitFor(
					                                  [&]() {
						                                  client->Update();
						                                  return client->GetState() == NetConnection::State::Rejected || client->GetState() == NetConnection::State::ProtocolError;
					                                  },
					                                  2000);
					Check(rejected && client->HasReject() && (client->GetRejectReason() == NetProtocol::HandshakeRejectReason::EncryptionRequired || client->GetRejectReason() == NetProtocol::HandshakeRejectReason::ProtocolError) && !client->IsEstablished() && !client->IsSecureControlActive(), "M1 plaintext HandshakeResponse after SecurityOffer is rejected (no downgrade, not Established)");
				} else {
					Check(false, "M1 plaintext HandshakeResponse after SecurityOffer is rejected (no downgrade, not Established)");
				}
			}

			// H2: secure host does not enter plaintext mod-sync pending on ModMismatch.
			{
				NetProtocol::AdmissionPolicy modSyncPolicy = MakePolicy();
				modSyncPolicy.RequireEncryption = true;
				modSyncPolicy.AllowModSync = true;
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				if (CreateRawHostPair(rawClient, host, modSyncPolicy, 2, 0x33445566U, NetProtocol::c_DefaultPort, 0xAAAABBBBCCCCDDDDULL)) {
					NetProtocol::HandshakeCapabilities capabilities;
					capabilities.Flags = NetProtocol::c_SecuritySupportedCapabilities;
					capabilities.CryptoSuite = NetProtocol::c_SupportedCryptoSuite;
					std::vector<uint8_t> capsPayload;
					NetProtocol::HandshakeRequest mismatchRequest = MakeRequest();
					mismatchRequest.ModManifestDigest[0] = 1;
					std::vector<uint8_t> requestPayload;
					const bool sent = NetProtocol::EncodeHandshakeCapabilitiesPayload(capabilities, capsPayload) && SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeCapabilities), capsPayload) && NetProtocol::EncodeHandshakeRequestPayload(mismatchRequest, requestPayload) && SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeRequest), requestPayload);
					WaitFor(
					    [&]() {
						    host->Update();
						    return host->IsClosed();
					    },
					    1000);
					uint16_t rejectType = 0;
					std::vector<uint8_t> rejectPayload;
					std::vector<uint8_t> rawBuffer;
					const bool gotReject = RawReceiveFrame(*rawClient, rawBuffer, rejectType, rejectPayload, 500);
					Check(sent && gotReject && rejectType == static_cast<uint16_t>(NetProtocol::MessageType::HandshakeReject) && host->GetState() == NetConnection::State::Rejected && host->HasReject() && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::ModMismatch && !host->IsModSyncPending(), "H2 secure host with AllowModSync rejects ModMismatch with HandshakeReject only (no manifest/sync data, no pending reservation)");
				} else {
					Check(false, "H2 secure host with AllowModSync rejects ModMismatch without holding a plaintext pending mod-sync reservation");
				}
			}

			// H2: secure host rejects plaintext mod-sync frames during handshake.
			{
				NetProtocol::AdmissionPolicy securePolicy = MakePolicy();
				securePolicy.RequireEncryption = true;
				std::unique_ptr<NetSocket> rawClient;
				std::unique_ptr<NetConnection> host;
				if (CreateRawHostPair(rawClient, host, securePolicy, 2, 0x33445566U, NetProtocol::c_DefaultPort, 0xAAAABBBBCCCCDDDDULL)) {
					NetProtocol::ModManifestRequestMessage manifestRequest;
					manifestRequest.RequestId = 1;
					std::vector<uint8_t> payload;
					const bool sent = NetProtocol::EncodeModManifestRequestPayload(manifestRequest, payload) && SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::ModManifestRequest), payload);
					WaitFor(
					    [&]() {
						    host->Update();
						    return host->IsClosed();
					    },
					    1000);
					Check(sent && host->GetState() == NetConnection::State::ProtocolError && !host->IsModSyncPending(), "H2 secure host rejects plaintext mod-sync frames during handshaking");
				} else {
					Check(false, "H2 secure host rejects plaintext mod-sync frames during handshaking");
				}
			}

			// H2 client side: client configured with a password rejects plaintext mod-sync frames before security.
			{
				std::unique_ptr<NetConnection> client;
				std::unique_ptr<NetSocket> rawServer;
				if (CreateRawServerPair(client, rawServer) && client->SendHandshakeCapabilities() && client->SendHandshakeRequest(MakeRequest())) {
					client->SetClientPassword(testPassword);
					NetProtocol::ModManifestRequestMessage manifestRequest;
					manifestRequest.RequestId = 1;
					std::vector<uint8_t> payload;
					const bool sent = NetProtocol::EncodeModManifestRequestPayload(manifestRequest, payload) && SendEncodedFrame(*rawServer, static_cast<uint16_t>(NetProtocol::MessageType::ModManifestRequest), payload);
					const bool rejected = sent && WaitFor(
					                                  [&]() {
						                                  client->Update();
						                                  return client->IsClosed();
					                                  },
					                                  2000);
					Check(rejected && client->GetState() == NetConnection::State::ProtocolError, "H2 client expecting password security rejects plaintext mod-sync frames before the security handshake");
				} else {
					Check(false, "H2 client expecting password security rejects plaintext mod-sync frames before the security handshake");
				}
			}

			// M2: password/handshake authentication attempts are rate limited per IP / globally.
			{
				NetConnection::ResetAuthAttemptRateLimiter();
				NetProtocol::AdmissionPolicy ratePolicy = MakePolicy();
				ratePolicy.RequireEncryption = true;
				bool sawRateLimited = false;
				const std::vector<uint8_t> malformedAuth = {1, 2, 3};
				for (int attempt = 0; attempt < 32 && !sawRateLimited; ++attempt) {
					std::unique_ptr<NetSocket> rawClient;
					std::unique_ptr<NetConnection> host;
					if (!CreateRawHostPair(rawClient, host, ratePolicy, 2, 0x44556677U + static_cast<uint32_t>(attempt), NetProtocol::c_DefaultPort, 0xBBBBCCCCDDDDEEEEULL)) {
						break;
					}
					sendCapsAndRequest(*rawClient);
					SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth), malformedAuth);
					WaitFor(
					    [&]() {
						    host->Update();
						    return host->IsClosed();
					    },
					    500);
					if (host->GetState() == NetConnection::State::RateLimited) {
						sawRateLimited = host->HasReject() && host->GetRejectReason() == NetProtocol::HandshakeRejectReason::AuthFailed;
					}
				}
				Check(sawRateLimited, "M2 HandshakeAuth attempts hit the per-IP/global token bucket and are rejected as rate limited");
				NetConnection::ResetAuthAttemptRateLimiter();
			}

			// N1: per-IP bucket is evaluated before the global bucket: a single flooding IP must not
			// spend the shared global tokens, so another IP can still authenticate during the flood.
			{
				NetConnection::ResetAuthAttemptRateLimiter();
				NetProtocol::AdmissionPolicy ratePolicy = MakePolicy();
				ratePolicy.RequireEncryption = true;
				const NetAddress addressA = NetAddress::FromIPv4Bytes(127, 0, 0, 1, 40001);
				const NetAddress addressB = NetAddress::FromIPv4Bytes(127, 0, 0, 2, 40002);
				const std::vector<uint8_t> malformedAuth = {1, 2, 3};
				int rateLimitedAttempts = 0;
				// Flood well past the 64-token global burst: with the old global-first order every
				// attempt (including per-IP-rejected ones, once per-IP burst is spent) charged the global
				// bucket, so a fast flood drained it and IP B was rejected as rate limited. With per-IP
				// evaluated first only the first 16 (burst) attempts charge global, leaving IP B budget.
				for (int attempt = 0; attempt < 80; ++attempt) {
					std::unique_ptr<NetSocket> rawClient;
					std::unique_ptr<NetConnection> host;
					if (!CreateRawHostPair(rawClient, host, ratePolicy, 2, 0x60000000U + static_cast<uint32_t>(attempt), NetProtocol::c_DefaultPort, 0xCCCCDDDDEEEEFFFFULL, addressA)) {
						break;
					}
					sendCapsAndRequest(*rawClient);
					SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth), malformedAuth);
					WaitFor(
					    [&]() {
						    host->Update();
						    return host->IsClosed();
					    },
					    500);
					if (host->GetState() == NetConnection::State::RateLimited) {
						++rateLimitedAttempts;
					}
				}
				bool otherIpAllowed = false;
				{
					std::unique_ptr<NetSocket> rawClient;
					std::unique_ptr<NetConnection> host;
					if (CreateRawHostPair(rawClient, host, ratePolicy, 2, 0x0B0B0B0BU, NetProtocol::c_DefaultPort, 0xDDDDEEEEFFFF0000ULL, addressB)) {
						sendCapsAndRequest(*rawClient);
						NetCrypto::PublicKey clientPublic{};
						NetCrypto::SecretKey clientSecret{};
						if (NetCrypto::GenerateKeyPair(clientPublic, clientSecret)) {
							NetProtocol::HandshakeAuth auth;
							auth.Magic = NetProtocol::c_ProtocolMagic;
							auth.ProtocolVersion = NetProtocol::c_ProtocolVersion;
							auth.Flags = NetProtocol::c_SecurityAuthFlagKeyExchange;
							auth.ClientNonce = MakeRequest().ClientNonce;
							auth.ClientEphemeralPublicKey = clientPublic;
							auth.AuthProof.fill(0);
							std::vector<uint8_t> authPayload;
							if (NetProtocol::EncodeHandshakeAuthPayload(auth, authPayload) && SendEncodedFrame(*rawClient, static_cast<uint16_t>(NetProtocol::MessageType::HandshakeAuth), authPayload)) {
								for (int poll = 0; poll < 100 && host->GetState() == NetConnection::State::Handshaking; ++poll) {
									host->Update();
									SleepOneMs();
								}
								otherIpAllowed = host->GetState() == NetConnection::State::Handshaking && !host->HasReject();
							}
							NetCrypto::WipeSecret(clientSecret);
						}
					}
				}
				Check(rateLimitedAttempts >= 20 && otherIpAllowed, "N1 auth rate limit: one IP's flood exhausts only its per-IP bucket; another IP still authenticates and per-IP failures do not drain the global bucket");
				NetConnection::ResetAuthAttemptRateLimiter();
			}
		}
	}

	bool RejectWithPolicyDetail(const NetProtocol::AdmissionPolicy& policy, NetProtocol::HandshakeRejectReason expectedReason, std::string& outClientDetail, std::string& outHostDetail) {
		std::unique_ptr<NetConnection> client;
		std::unique_ptr<NetConnection> host;
		if (!CreateConnectionPair(client, host)) {
			return false;
		}
		host->ConfigureHostHandshake(policy, 0, 0x12345678U, NetProtocol::c_DefaultPort, 0x9999000011112222ULL);
		if (!client->SendHandshakeRequest(MakeRequest())) {
			return false;
		}
		const bool rejected = WaitFor(
		    [&]() {
			    host->Update();
			    client->Update();
			    return client->GetState() == NetConnection::State::Rejected && host->GetState() == NetConnection::State::Rejected;
		    },
		    1000);
		if (!rejected || !client->HasReject() || !host->HasReject() || client->GetRejectReason() != expectedReason || host->GetRejectReason() != expectedReason) {
			return false;
		}
		outClientDetail = client->GetRejectDetail();
		outHostDetail = host->GetRejectDetail();
		return true;
	}

	// Phase 10 risk-gate fallback (restart-only rejoin): contract checks for the disabled rejoin/spectator
	// policy, bounded reject detail, unchanged wire version/message set, 10 s deterministic AI takeover grace
	// and the bounded whole-match input log. Live drop->AI->reject->restart flow is covered by
	// Tools/net_rejoin_test.py --fallback.
	void TestPhase10ResyncFallback() {
		Check(NetProtocol::c_ProtocolVersion == 2, "Phase 10 fallback keeps protocol version 2 (no wire bump)");
		Check(!NetProtocol::IsKnownMessageType(0x0601) && !NetProtocol::IsKnownMessageType(0x0801) && !NetProtocol::IsKnownMessageType(0x0901), "Phase 10 adds no snapshot/resync/spectator message types (unassigned 0x0601/0x0801/0x0901 remain unknown)");

		const std::string rejoinText = MultiplayerMan::RejoinPolicyReasonText();
		const std::string spectatorText = MultiplayerMan::SpectatorPolicyReasonText();
		Check(!rejoinText.empty() && rejoinText.find("rejoin disabled") != std::string::npos && rejoinText.find("restart-only") != std::string::npos && rejoinText.size() <= NetProtocol::c_MaxRejectDetailBytes, "RejoinPolicyReasonText is visible, names the restart-only fallback and fits the reject detail cap");
		Check(!spectatorText.empty() && spectatorText.find("spectators are disabled") != std::string::npos && spectatorText.find("restart-only") != std::string::npos && spectatorText.size() <= NetProtocol::c_MaxRejectDetailBytes, "SpectatorPolicyReasonText is visible, names the restart-only fallback and fits the reject detail cap");
		const std::string shuttingDownText = MultiplayerMan::LobbyFailureReasonText(LobbyFailureReason::ShuttingDown);
		Check(!shuttingDownText.empty() && shuttingDownText.find("rejoin disabled") != std::string::npos && shuttingDownText.find("restart-only") != std::string::npos, "LobbyFailureReasonText(ShuttingDown) maps to visible rejoin-disabled restart-only text");

		{
			// Late/mid-match join reject path: ForcedReject ShuttingDown + ForcedRejectDetail reaches the client verbatim.
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
			policy.ForcedRejectDetail = rejoinText;
			std::string clientDetail;
			std::string hostDetail;
			const bool ok = RejectWithPolicyDetail(policy, NetProtocol::HandshakeRejectReason::ShuttingDown, clientDetail, hostDetail) && clientDetail == rejoinText && hostDetail == rejoinText;
			Check(ok, "ForcedReject ShuttingDown + ForcedRejectDetail delivers the visible rejoin-disabled detail to client and host");
		}
		{
			// Regression: without an override the pre-Phase-10 generated detail is unchanged.
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.CurrentPlayerCount = policy.MaxPlayers;
			std::string clientDetail;
			std::string hostDetail;
			const bool ok = RejectWithPolicyDetail(policy, NetProtocol::HandshakeRejectReason::Full, clientDetail, hostDetail) && clientDetail == "handshake rejected: Full" && hostDetail == "handshake rejected: Full";
			Check(ok, "default handshake reject detail remains 'handshake rejected: <Reason>' when no override is set");
		}
		{
			// Oversized override is truncated to the existing 128-byte reject-detail cap on both ends.
			NetProtocol::AdmissionPolicy policy = MakePolicy();
			policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
			policy.ForcedRejectDetail = std::string(400, 'R');
			std::string clientDetail;
			std::string hostDetail;
			const bool ok = RejectWithPolicyDetail(policy, NetProtocol::HandshakeRejectReason::ShuttingDown, clientDetail, hostDetail) && !clientDetail.empty() && clientDetail.size() <= NetProtocol::c_MaxRejectDetailBytes && clientDetail == hostDetail && clientDetail.find_first_not_of('R') == std::string::npos;
			Check(ok, "oversized ForcedRejectDetail is truncated to the 128-byte reject detail cap on both ends");
		}
		{
			NetProtocol::HandshakeReject oversizedReject;
			oversizedReject.Reason = NetProtocol::HandshakeRejectReason::ShuttingDown;
			oversizedReject.Detail = std::string(NetProtocol::c_MaxRejectDetailBytes + 1, 'X');
			std::vector<uint8_t> unusedPayload;
			Check(!NetProtocol::EncodeHandshakeRejectPayload(oversizedReject, unusedPayload), "HandshakeReject encode rejects details over the 128-byte cap (bounded reject detail)");
		}
		{
			// Spectator refusal from the lobby path travels as the existing LobbyError payload with the visible detail.
			NetProtocol::LobbyErrorMessage message;
			message.Reason = NetProtocol::LobbyErrorReason::InvalidRequest;
			message.Detail = spectatorText;
			std::vector<uint8_t> payload;
			NetProtocol::LobbyErrorMessage decoded;
			const bool roundTrip = NetProtocol::EncodeLobbyErrorPayload(message, payload) && NetProtocol::DecodeLobbyErrorPayload(Bytes(payload), decoded) && decoded.Reason == message.Reason && decoded.Detail == spectatorText;
			Check(roundTrip, "LobbyError carries the visible spectator-disabled fallback detail unchanged");
		}
		Check(NetProtocol::c_GraceTimeoutMs == 10000, "dropped-slot deterministic AI takeover grace stays 10 s (c_GraceTimeoutMs)");
		Check(NetProtocol::c_InputLogMaxFileBytes == 64ULL * 1024ULL * 1024ULL && NetProtocol::c_MaxInputLogRecords == 2000000U && NetProtocol::c_InputLogMaxChunkUncompressedBytes == 4096 && NetProtocol::c_InputLogMaxStoredChunkBytes == 8192 && NetProtocol::c_MaxInputLogRecordBytes == 2048, "input log bounds unchanged: 64 MiB file, 2,000,000 records, 4096 B chunks, 8192 B stored, 2048 B records");
		Check(NetProtocol::c_InputLogVersion == 1, "input log stays whole-match version 1 (tick-0-only recording; no tick-range/segment resync API)");
	}

} // namespace

bool NetSelfTest::Run(bool includeFuzz, bool includeManifest, bool includeModSync, bool includeSecurity, bool includeResync) {
	s_AllPassed = true;
	s_CheckCount = 0;
	s_CheckFailedCount = 0;
	std::cout << "[netselftest] Starting Phase 4/5/6/7/8 network self-test\n";
	if (!NetSocket::InitializeSockets()) {
		Check(false, "socket runtime initializes");
		std::cerr << "[netselftest] FAILED\n";
		return false;
	}
	Check(true, "socket runtime initializes");
	TestProtocolPrimitives();
	TestSockets();
	TestHandshakeAccept();
	TestHandshakeRejectReasons();
	TestDuplicateHandshake();
	TestRawFraming();
	TestRateLimitAndBackpressure();
	TestTimeoutAndRtt();
	TestPingPongHardening();
	TestConnectionReuseAfterReject();
	TestUdpBinding();
	TestFuzzVectors();
	TestLockstepProtocol();
	TestPhase6LobbyProtocol();
	TestPhase7Hardening();
	TestNetLogAndAutoPing();
	if (includeManifest) {
		TestPhase8Sha256AndManifest();
	}
	if (includeModSync) {
		TestPhase8ModSyncFilesystem();
	}
	if (includeSecurity) {
		TestPhase9Security();
	}
	if (includeResync) {
		TestPhase10ResyncFallback();
	}
	if (includeFuzz) {
		TestPhase7FuzzVectors();
	}
	NetSocket::ShutdownSockets();
	Check(!NetSocket::AreSocketsInitialized(), "socket runtime shuts down cleanly");
	std::cout << "[netselftest] checks=" << s_CheckCount << " passed=" << (s_CheckCount - s_CheckFailedCount) << " failed=" << s_CheckFailedCount << "\n";
	std::cout << "[netselftest] " << (s_AllPassed ? "ALL CHECKS PASSED" : "FAILED") << "\n";
	return s_AllPassed;
}
