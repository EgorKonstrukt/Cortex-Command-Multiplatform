#include "NetPortMapper.h"

#include "NetProtocol.h"
#include "NetSocket.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef _WINSOCKAPI_
#include <winsock.h>
#else
#include <winsock2.h>
#endif
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace RTE {

	namespace {

		constexpr size_t c_MaxHttpResponseBytes = 65536;
		constexpr size_t c_MaxSsdpResponseBytes = 2048;
		constexpr size_t c_MaxHeaderValueBytes = 512;
		constexpr size_t c_MaxTagValueBytes = 512;
		constexpr size_t c_MaxSoapResponseBytes = 8192;

		uint64_t NowMs() {
			return NetProtocol::GetMonotonicTimeMicroseconds() / 1000ULL;
		}

		void SleepMs(uint32_t ms) {
			if (ms > 0) {
				std::this_thread::sleep_for(std::chrono::milliseconds(ms));
			}
		}

		std::string TrimAscii(std::string_view input) {
			size_t begin = 0;
			size_t end = input.size();
			while (begin < end && (input[begin] == ' ' || input[begin] == '\t' || input[begin] == '\r' || input[begin] == '\n')) {
				++begin;
			}
			while (end > begin && (input[end - 1] == ' ' || input[end - 1] == '\t' || input[end - 1] == '\r' || input[end - 1] == '\n')) {
				--end;
			}
			return std::string(input.substr(begin, end - begin));
		}

		std::string ToLowerAscii(std::string_view input) {
			std::string lower;
			lower.reserve(input.size());
			for (char character: input) {
				lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(character))));
			}
			return lower;
		}

		bool ContainsIgnoreCase(std::string_view haystack, std::string_view needle) {
			return ToLowerAscii(haystack).find(ToLowerAscii(needle)) != std::string::npos;
		}

		std::string FormatIPv4NetworkOrder(uint32_t networkOrderAddress) {
			uint8_t octets[4] = {0, 0, 0, 0};
			std::memcpy(octets, &networkOrderAddress, sizeof(octets));
			return std::to_string(octets[0]) + "." + std::to_string(octets[1]) + "." + std::to_string(octets[2]) + "." + std::to_string(octets[3]);
		}

		uint16_t ReadBe16(const uint8_t* data) {
			return static_cast<uint16_t>((static_cast<uint16_t>(data[0]) << 8) | static_cast<uint16_t>(data[1]));
		}

		uint32_t ReadBe32(const uint8_t* data) {
			return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) | (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
		}

		void WriteBe16(uint8_t* data, uint16_t value) {
			data[0] = static_cast<uint8_t>((value >> 8) & 0xFFU);
			data[1] = static_cast<uint8_t>(value & 0xFFU);
		}

		void WriteBe32(uint8_t* data, uint32_t value) {
			data[0] = static_cast<uint8_t>((value >> 24) & 0xFFU);
			data[1] = static_cast<uint8_t>((value >> 16) & 0xFFU);
			data[2] = static_cast<uint8_t>((value >> 8) & 0xFFU);
			data[3] = static_cast<uint8_t>(value & 0xFFU);
		}

		bool DetectLocalIPv4(std::string& outAddress) {
			outAddress.clear();
			if (!NetSocket::InitializeSockets()) {
				return false;
			}
			char hostName[256] = {};
			if (gethostname(hostName, static_cast<int>(sizeof(hostName) - 1)) != 0 || hostName[0] == '\0') {
				return false;
			}
			struct hostent* entry = gethostbyname(hostName);
			if (!entry) {
				return false;
			}
			for (char** addressList = entry->h_addr_list; addressList && *addressList; ++addressList) {
				const unsigned char* octets = reinterpret_cast<const unsigned char*>(*addressList);
				if (octets[0] == 127 || octets[0] == 0) {
					continue;
				}
				outAddress = std::to_string(octets[0]) + "." + std::to_string(octets[1]) + "." + std::to_string(octets[2]) + "." + std::to_string(octets[3]);
				return true;
			}
			return false;
		}

		std::string DiscoverDefaultGatewayIPv4() {
#if !defined(_WIN32)
			std::ifstream routeFile("/proc/net/route");
			if (!routeFile.is_open()) {
				return std::string();
			}
			std::string line;
			std::getline(routeFile, line); // header
			while (std::getline(routeFile, line)) {
				std::string fields[8];
				size_t fieldCount = 0;
				size_t index = 0;
				while (index < line.size() && fieldCount < 8) {
					while (index < line.size() && (line[index] == ' ' || line[index] == '\t')) {
						++index;
					}
					const size_t start = index;
					while (index < line.size() && line[index] != ' ' && line[index] != '\t') {
						++index;
					}
					if (index > start) {
						fields[fieldCount++] = line.substr(start, index - start);
					}
				}
				if (fieldCount < 4 || fields[1] != "00000000") {
					continue;
				}
				const unsigned long gateway = std::strtoul(fields[2].c_str(), nullptr, 16);
				const unsigned long flags = std::strtoul(fields[3].c_str(), nullptr, 16);
				if (gateway == 0 || (flags & 0x2UL) == 0) {
					continue;
				}
				const unsigned int b0 = static_cast<unsigned int>(gateway & 0xFFUL);
				const unsigned int b1 = static_cast<unsigned int>((gateway >> 8) & 0xFFUL);
				const unsigned int b2 = static_cast<unsigned int>((gateway >> 16) & 0xFFUL);
				const unsigned int b3 = static_cast<unsigned int>((gateway >> 24) & 0xFFUL);
				return std::to_string(b3) + "." + std::to_string(b2) + "." + std::to_string(b1) + "." + std::to_string(b0);
			}
			return std::string();
#else
			// Windows default-gateway auto-discovery is not implemented in this minimal mapper;
			// UPnP IGD discovery works without it. Tests/injected configs may set GatewayIPv4.
			return std::string();
#endif
		}

		bool IsLoopbackIPv4(uint32_t networkOrderAddress) {
			uint8_t octets[4] = {0, 0, 0, 0};
			std::memcpy(octets, &networkOrderAddress, sizeof(octets));
			return octets[0] == 127;
		}

		bool IsPrivateLanIPv4(uint32_t networkOrderAddress) {
			uint8_t octets[4] = {0, 0, 0, 0};
			std::memcpy(octets, &networkOrderAddress, sizeof(octets));
			if (octets[0] == 10) {
				return true;
			}
			if (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) {
				return true;
			}
			return octets[0] == 192 && octets[1] == 168;
		}

		// M3: only LAN-private endpoints are contacted. Loopback is permitted only through the explicit
		// test-only override used by selftests/mocks; public/link-local/multicast/0.x are always rejected.
		bool IsAllowedEndpoint(uint32_t networkOrderAddress, bool allowLoopbackTestEndpoints) {
			if (IsPrivateLanIPv4(networkOrderAddress)) {
				return true;
			}
			return allowLoopbackTestEndpoints && IsLoopbackIPv4(networkOrderAddress);
		}

		bool IsAllowedSsdpTarget(uint32_t networkOrderAddress, bool allowLoopbackTestEndpoints) {
			uint8_t octets[4] = {0, 0, 0, 0};
			std::memcpy(octets, &networkOrderAddress, sizeof(octets));
			if (octets[0] == 239 && octets[1] == 255 && octets[2] == 255 && octets[3] == 250) {
				return true; // Standard SSDP IPv4 multicast target.
			}
			return IsAllowedEndpoint(networkOrderAddress, allowLoopbackTestEndpoints);
		}

		bool IsStrictHttp200(const std::string& response) {
			const size_t lineEnd = response.find("\r\n");
			if (lineEnd == std::string::npos) {
				return false;
			}
			const std::string statusLine = response.substr(0, lineEnd);
			size_t offset = 0;
			if (statusLine.compare(0, 7, "HTTP/1.") == 0) {
				if (statusLine.size() < 8 || statusLine[7] < '0' || statusLine[7] > '9') {
					return false;
				}
				offset = 9;
			} else {
				return false;
			}
			if (statusLine.size() < offset + 3) {
				return false;
			}
			if (statusLine[offset] != '2' || statusLine[offset + 1] != '0' || statusLine[offset + 2] != '0') {
				return false;
			}
			if (statusLine.size() > offset + 3 && statusLine[offset + 3] != ' ') {
				return false;
			}
			return true;
		}

		bool HasUnsafeTextChars(const std::string& value) {
			for (char character: value) {
				const unsigned char byte = static_cast<unsigned char>(character);
				if (byte < 0x20U || byte == 0x7FU || character == '<' || character == '>' || character == '"' || character == '\'' || character == '&' || character == '\\' || character == ' ' || character == '\t') {
					return true;
				}
			}
			return false;
		}

		bool PathAllowedForMapping(const std::string& path) {
			return !path.empty() && path.size() <= 256 && !HasUnsafeTextChars(path);
		}

		bool IsSafeUpnpServiceToken(const std::string& service) {
			if (service.empty() || service.size() > 128) {
				return false;
			}
			if (service.rfind("urn:schemas-upnp-org:service:WAN", 0) != 0) {
				return false;
			}
			for (char character: service) {
				const bool allowed = (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || character == ':' || character == '.' || character == '_' || character == '-';
				if (!allowed) {
					return false;
				}
			}
			return true;
		}

		std::string EscapeXml(const std::string& value) {
			std::string escaped;
			escaped.reserve(value.size());
			for (char character: value) {
				switch (character) {
					case '&':
						escaped += "&amp;";
						break;
					case '<':
						escaped += "&lt;";
						break;
					case '>':
						escaped += "&gt;";
						break;
					case '"':
						escaped += "&quot;";
						break;
					case '\'':
						escaped += "&apos;";
						break;
					default:
						escaped.push_back(character);
						break;
				}
			}
			return escaped;
		}

		bool HttpResponseComplete(const std::string& response) {
			const size_t headerEnd = response.find("\r\n\r\n");
			if (headerEnd == std::string::npos || headerEnd > 16384) {
				return false;
			}
			const std::string headers = response.substr(0, headerEnd);
			const std::string lower = ToLowerAscii(headers);
			const size_t contentLengthPos = lower.find("content-length:");
			if (contentLengthPos == std::string::npos) {
				return false;
			}
			size_t valuePos = contentLengthPos + std::strlen("content-length:");
			while (valuePos < headers.size() && (headers[valuePos] == ' ' || headers[valuePos] == '\t')) {
				++valuePos;
			}
			size_t valueEnd = valuePos;
			while (valueEnd < headers.size() && headers[valueEnd] >= '0' && headers[valueEnd] <= '9') {
				++valueEnd;
			}
			if (valueEnd == valuePos || valueEnd - valuePos > 9) {
				return false;
			}
			const unsigned long contentLength = std::strtoul(headers.substr(valuePos, valueEnd - valuePos).c_str(), nullptr, 10);
			return response.size() - (headerEnd + 4) >= contentLength;
		}

		bool HttpRequest(const NetAddress& address, const std::string& hostHeader, const std::string& requestText, std::string& outResponse, size_t maxResponseBytes, uint32_t timeoutMs) {
			outResponse.clear();
			NetSocket socket;
			// Whole call (connect + send + receive) stays inside timeoutMs: the deadline starts before the
			// blocking connect, and the low clamp is 5 ms so a short remaining Start() budget is not
			// overshot by the previous 50 ms floor.
			const uint32_t clampedTimeout = std::clamp<uint32_t>(timeoutMs, 5U, 10000U);
			const uint64_t deadline = NowMs() + clampedTimeout;
			if (!socket.Connect(address, std::min<uint32_t>(clampedTimeout, 2000U))) {
				return false;
			}
			const uint8_t* requestBytes = reinterpret_cast<const uint8_t*>(requestText.data());
			size_t sentTotal = 0;
			while (sentTotal < requestText.size() && NowMs() < deadline) {
				size_t sentNow = 0;
				const NetSocket::IoStatus status = socket.Send(requestBytes + sentTotal, requestText.size() - sentTotal, sentNow);
				if (status == NetSocket::IoStatus::Ok) {
					sentTotal += sentNow;
					if (sentNow == 0) {
						SleepMs(2);
					}
				} else if (status == NetSocket::IoStatus::WouldBlock) {
					SleepMs(2);
				} else {
					socket.Close();
					return false;
				}
			}
			if (sentTotal < requestText.size()) {
				socket.Close();
				return false;
			}
			uint8_t buffer[2048];
			while (NowMs() < deadline && outResponse.size() < maxResponseBytes) {
				const size_t capacity = std::min(sizeof(buffer), maxResponseBytes - outResponse.size());
				size_t received = 0;
				const NetSocket::IoStatus status = socket.Receive(buffer, capacity, received);
				if (status == NetSocket::IoStatus::Ok) {
					if (received == 0) {
						SleepMs(2);
						continue;
					}
					outResponse.append(reinterpret_cast<const char*>(buffer), received);
					if (HttpResponseComplete(outResponse)) {
						break;
					}
				} else if (status == NetSocket::IoStatus::WouldBlock) {
					SleepMs(2);
				} else if (status == NetSocket::IoStatus::Closed) {
					break;
				} else {
					break;
				}
			}
			socket.Close();
			return !outResponse.empty();
		}

		bool ParseEndpointUrl(const std::string& url, uint16_t portOverride, NetAddress& outAddress, std::string& outHost, uint16_t& outPort, std::string& outPath) {
			std::string host;
			uint16_t port = 0;
			std::string path;
			if (!NetPortMapper::ParseHttpUrl(url, host, port, path)) {
				return false;
			}
			uint16_t effectivePort = portOverride != 0 ? portOverride : port;
			if (effectivePort == 0) {
				effectivePort = 80;
			}
			if (!NetAddress::ParseIPv4(host, effectivePort, outAddress)) {
				return false;
			}
			outHost = host;
			outPort = effectivePort;
			outPath = path.empty() ? "/" : path;
			return true;
		}

		std::string BuildSoapMappingBody(const std::string& action, const std::string& serviceType, const std::string& protocol, uint16_t externalPort, uint16_t internalPort, const std::string& localIp, uint16_t leaseSeconds) {
			const std::string safeService = EscapeXml(serviceType);
			const std::string safeLocalIp = EscapeXml(localIp);
			const std::string safeProtocol = EscapeXml(protocol);
			if (action == "DeletePortMapping") {
				return "<?xml version=\"1.0\"?>\r\n"
				       "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
				       "<s:Body><u:DeletePortMapping xmlns:u=\"" +
				       safeService + "\">"
				                     "<NewRemoteHost></NewRemoteHost><NewExternalPort>" +
				       std::to_string(externalPort) + "</NewExternalPort>"
				                                      "<NewProtocol>" +
				       safeProtocol + "</NewProtocol>"
				                      "</u:DeletePortMapping></s:Body></s:Envelope>";
			}
			return "<?xml version=\"1.0\"?>\r\n"
			       "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
			       "<s:Body><u:AddPortMapping xmlns:u=\"" +
			       safeService + "\">"
			                     "<NewRemoteHost></NewRemoteHost><NewExternalPort>" +
			       std::to_string(externalPort) + "</NewExternalPort>"
			                                      "<NewProtocol>" +
			       safeProtocol + "</NewProtocol><NewInternalPort>" + std::to_string(internalPort) + "</NewInternalPort>"
			                                                                                         "<NewInternalClient>" +
			       safeLocalIp + "</NewInternalClient><NewEnabled>1</NewEnabled>"
			                     "<NewPortMappingDescription>CortexCommandMP</NewPortMappingDescription><NewLeaseDuration>" +
			       std::to_string(leaseSeconds) + "</NewLeaseDuration>"
			                                      "</u:AddPortMapping></s:Body></s:Envelope>";
		}

		bool SoapPortMapping(const NetAddress& address, const std::string& hostHeader, const std::string& path, const std::string& serviceType, const std::string& action, const std::string& protocol, uint16_t externalPort, uint16_t internalPort, const std::string& localIp, uint16_t leaseSeconds, uint32_t timeoutMs, uint16_t& outErrorCode) {
			outErrorCode = 0;
			if (!IsSafeUpnpServiceToken(serviceType) || HasUnsafeTextChars(path) || HasUnsafeTextChars(hostHeader) || HasUnsafeTextChars(localIp)) {
				return false;
			}
			const std::string body = BuildSoapMappingBody(action, serviceType, protocol, externalPort, internalPort, localIp, leaseSeconds);
			const std::string request = "POST " + path + " HTTP/1.1\r\n"
			                                             "HOST: " +
			                            hostHeader + "\r\n"
			                                         "CONTENT-TYPE: text/xml; charset=\"utf-8\"\r\n"
			                                         "SOAPACTION: \"" +
			                            serviceType + "#" + action + "\"\r\n"
			                                                         "CONTENT-LENGTH: " +
			                            std::to_string(body.size()) + "\r\n"
			                                                          "CONNECTION: close\r\n\r\n" +
			                            body;
			std::string response;
			if (!HttpRequest(address, hostHeader, request, response, c_MaxSoapResponseBytes, timeoutMs)) {
				return false;
			}
			if (!IsStrictHttp200(response)) {
				return false;
			}
			std::string errorCodeText;
			if (NetPortMapper::ExtractTagValue(response, "errorCode", errorCodeText) && !errorCodeText.empty()) {
				const unsigned long code = std::strtoul(errorCodeText.c_str(), nullptr, 10);
				outErrorCode = code > 65535UL ? 65535U : static_cast<uint16_t>(code);
				return false;
			}
			return true;
		}

	} // namespace

	struct NetPortMapper::Impl {
		Config SavedConfig;
		Result LastResult;
		Result SavedResult;
		bool Mapped = false;
		bool NatPmpTcpMapped = false;
		bool NatPmpUdpMapped = false;
		bool UpnpTcpMapped = false;
		bool UpnpUdpMapped = false;
		std::string NatPmpGateway;
		uint16_t NatPmpPort = 5351;
		std::string UpnpControlUrl;
		std::string UpnpControlPath;
		std::string UpnpServiceType;
		std::string UpnpHostHeader;
		NetAddress UpnpAddress;
		std::string UpnpLocalIp;
		uint16_t MappedExternalPort = 0;
		bool HasUpnpEndpoint = false;
		uint16_t NatPmpUdpExternalPort = 0; //!< External port the gateway actually mapped for UDP (NAT-PMP response).
		uint16_t NatPmpTcpExternalPort = 0; //!< External port the gateway actually mapped for TCP (NAT-PMP response).

		void ResetMappingState() {
			Mapped = false;
			NatPmpTcpMapped = false;
			NatPmpUdpMapped = false;
			UpnpTcpMapped = false;
			UpnpUdpMapped = false;
			HasUpnpEndpoint = false;
			NatPmpUdpExternalPort = 0;
			NatPmpTcpExternalPort = 0;
			UpnpControlUrl.clear();
			UpnpControlPath.clear();
			UpnpServiceType.clear();
			UpnpHostHeader.clear();
			UpnpAddress = NetAddress();
			UpnpLocalIp.clear();
			NatPmpGateway.clear();
			MappedExternalPort = 0;
		}
	};

	NetPortMapper::NetPortMapper() :
	    m_Impl(std::make_unique<Impl>()) {}

	NetPortMapper::~NetPortMapper() {
		Stop();
	}

	bool NetPortMapper::IsMapped() const {
		return m_Impl && m_Impl->Mapped;
	}

	const NetPortMapper::Result& NetPortMapper::GetLastResult() const {
		return m_Impl->LastResult;
	}

	bool NetPortMapper::ParseNatPmpResponse(const uint8_t* data, size_t size, uint8_t expectedOpcode, uint16_t& outResultCode, uint16_t& outInternalPort, uint16_t& outExternalPort, uint32_t& outLifetimeSeconds, NatPmpStatus& outStatus) {
		outResultCode = 0;
		outInternalPort = 0;
		outExternalPort = 0;
		outLifetimeSeconds = 0;
		outStatus = NatPmpStatus::Malformed;
		if (data == nullptr || size != 16 || data[0] != 0 || data[1] != static_cast<uint8_t>(0x80U | expectedOpcode)) {
			if (data != nullptr && size == 16 && data[0] == 0 && data[1] != static_cast<uint8_t>(0x80U | expectedOpcode)) {
				outStatus = NatPmpStatus::WrongOpcode;
			}
			return false;
		}
		outResultCode = ReadBe16(data + 2);
		// data[4..8] is the u32 epoch (ignored).
		outInternalPort = ReadBe16(data + 8);
		outExternalPort = ReadBe16(data + 10);
		outLifetimeSeconds = ReadBe32(data + 12);
		outStatus = outResultCode == 0 ? NatPmpStatus::Ok : NatPmpStatus::ResultError;
		return true;
	}

	bool NetPortMapper::ExtractHeaderValue(const std::string& response, const std::string& headerName, std::string& outValue) {
		outValue.clear();
		if (response.empty() || response.size() > c_MaxHttpResponseBytes || headerName.empty() || headerName.size() > 64) {
			return false;
		}
		const std::string wanted = ToLowerAscii(headerName) + ":";
		const size_t headerEnd = response.find("\r\n\r\n");
		const std::string headers = response.substr(0, headerEnd == std::string::npos ? std::min<size_t>(response.size(), 8192) : headerEnd);
		size_t pos = 0;
		int lineCount = 0;
		while (pos <= headers.size() && lineCount < 128) {
			const size_t lineEnd = headers.find("\r\n", pos);
			const std::string line = headers.substr(pos, lineEnd == std::string::npos ? std::string::npos : lineEnd - pos);
			const std::string lower = ToLowerAscii(line);
			if (lower.compare(0, wanted.size(), wanted) == 0) {
				const std::string trimmed = TrimAscii(line.substr(wanted.size()));
				if (trimmed.empty() || trimmed.size() > c_MaxHeaderValueBytes) {
					return false;
				}
				for (char character: trimmed) {
					const unsigned char byte = static_cast<unsigned char>(character);
					if (byte < 0x20U || byte == 0x7FU || character == '<' || character == '>' || character == '"' || character == '\'' || character == '&') {
						return false;
					}
				}
				outValue = trimmed;
				return true;
			}
			if (lineEnd == std::string::npos) {
				break;
			}
			pos = lineEnd + 2;
			++lineCount;
		}
		return false;
	}

	bool NetPortMapper::ExtractTagValue(const std::string& xml, const std::string& tag, std::string& outValue) {
		outValue.clear();
		if (xml.empty() || xml.size() > c_MaxHttpResponseBytes || tag.empty() || tag.size() > 64) {
			return false;
		}
		const std::string open = "<" + tag + ">";
		const std::string close = "</" + tag + ">";
		const size_t start = xml.find(open);
		if (start == std::string::npos) {
			return false;
		}
		const size_t valueStart = start + open.size();
		const size_t end = xml.find(close, valueStart);
		if (end == std::string::npos || end == valueStart || end - valueStart > c_MaxTagValueBytes) {
			return false;
		}
		const std::string trimmed = TrimAscii(std::string_view(xml).substr(valueStart, end - valueStart));
		if (trimmed.empty()) {
			return false;
		}
		for (char character: trimmed) {
			const unsigned char byte = static_cast<unsigned char>(character);
			if (byte < 0x20U || byte == 0x7FU || character == '<' || character == '>' || character == '"' || character == '\'' || character == '&') {
				return false;
			}
		}
		outValue = trimmed;
		return true;
	}

	bool NetPortMapper::ExtractWanServiceControlUrl(const std::string& descriptionXml, std::string& outServiceType, std::string& outControlUrl) {
		outServiceType.clear();
		outControlUrl.clear();
		if (descriptionXml.empty() || descriptionXml.size() > c_MaxHttpResponseBytes) {
			return false;
		}
		size_t searchPos = 0;
		for (int serviceIndex = 0; serviceIndex < 32; ++serviceIndex) {
			const size_t serviceOpen = descriptionXml.find("<serviceType>", searchPos);
			if (serviceOpen == std::string::npos) {
				break;
			}
			const size_t serviceClose = descriptionXml.find("</serviceType>", serviceOpen);
			if (serviceClose == std::string::npos || serviceClose - serviceOpen > 256) {
				break;
			}
			const std::string service = TrimAscii(std::string_view(descriptionXml).substr(serviceOpen + 13, serviceClose - (serviceOpen + 13)));
			const size_t serviceEnd = serviceClose + 14;
			if ((ContainsIgnoreCase(service, "WANIPConnection") || ContainsIgnoreCase(service, "WANPPPConnection")) && IsSafeUpnpServiceToken(service)) {
				const size_t windowEnd = std::min(descriptionXml.size(), serviceEnd + 4096);
				const size_t controlPos = descriptionXml.find("<controlURL>", serviceEnd);
				if (controlPos != std::string::npos && controlPos < windowEnd) {
					const std::string window = descriptionXml.substr(serviceEnd, windowEnd - serviceEnd);
					std::string controlUrl;
					if (ExtractTagValue(window, "controlURL", controlUrl) && !HasUnsafeTextChars(controlUrl)) {
						outServiceType = service;
						outControlUrl = controlUrl;
						return true;
					}
				}
			}
			searchPos = serviceEnd;
		}
		return false;
	}

	bool NetPortMapper::ParseHttpUrl(const std::string& url, std::string& outHost, uint16_t& outPort, std::string& outPath) {
		outHost.clear();
		outPort = 0;
		outPath.clear();
		if (url.size() < 8 || url.size() > 512 || url.compare(0, 7, "http://") != 0) {
			return false;
		}
		const size_t pathStart = url.find('/', 7);
		const std::string hostPort = url.substr(7, pathStart == std::string::npos ? std::string::npos : pathStart - 7);
		const std::string path = pathStart == std::string::npos ? "/" : url.substr(pathStart);
		if (hostPort.empty() || hostPort.size() > 128 || path.empty() || path.size() > 256) {
			return false;
		}
		for (char character: path) {
			const unsigned char byte = static_cast<unsigned char>(character);
			if (byte < 0x20U || byte == 0x7FU || character == '<' || character == '>' || character == '"' || character == '\'' || character == '&' || character == '\\' || character == ' ') {
				return false;
			}
		}
		const size_t colon = hostPort.find(':');
		if (colon == std::string::npos) {
			outHost = hostPort;
			outPort = 80;
		} else {
			if (hostPort.find(':', colon + 1) != std::string::npos || colon == 0 || colon + 1 >= hostPort.size()) {
				return false;
			}
			outHost = hostPort.substr(0, colon);
			const std::string portText = hostPort.substr(colon + 1);
			if (portText.size() > 5) {
				return false;
			}
			for (char character: portText) {
				if (character < '0' || character > '9') {
					return false;
				}
			}
			const unsigned long port = std::strtoul(portText.c_str(), nullptr, 10);
			if (port == 0 || port > 65535UL) {
				return false;
			}
			outPort = static_cast<uint16_t>(port);
		}
		for (char character: outHost) {
			if (!((character >= '0' && character <= '9') || character == '.')) {
				return false; // v1 numeric IPv4 only; no DNS resolution for UPnP endpoints.
			}
		}
		outPath = path;
		return true;
	}

	NetPortMapper::Result NetPortMapper::Start(const Config& config) {
		Impl& impl = *m_Impl;
		// Release every previous mapping before reconfiguring, including partial NAT-PMP/UPnP mappings
		// (previously a partial mapping was forgotten by ResetMappingState and never unmapped). Stop()
		// is a no-op reset when nothing is tracked.
		Stop();
		impl.ResetMappingState();
		impl.SavedConfig = config;
		impl.SavedResult = Result();
		impl.LastResult = Result();
		Result result;
		if (!config.EnableNatPmp && !config.EnableUpnp) {
			result.Method = "disabled";
			result.Detail = "disabled";
			impl.LastResult = result;
			impl.SavedResult = result;
			return result;
		}
		if (!NetSocket::InitializeSockets()) {
			result.Method = "none";
			result.Detail = "sockets_unavailable";
			impl.LastResult = result;
			impl.SavedResult = result;
			return result;
		}
		result.Attempted = true;
		const uint16_t internalPort = config.InternalPort == 0 ? NetProtocol::c_DefaultPort : config.InternalPort;
		const uint16_t externalPort = config.ExternalPort == 0 ? internalPort : config.ExternalPort;
		impl.SavedConfig.InternalPort = internalPort;
		impl.SavedConfig.ExternalPort = externalPort;
		impl.MappedExternalPort = externalPort;
		const uint32_t timeoutMs = std::clamp<uint32_t>(config.TimeoutMs, 50U, 10000U);
		// Whole Start() call is bounded by one wall-clock budget (never blocks for seconds).
		const uint64_t overallDeadlineMs = NowMs() + static_cast<uint64_t>(timeoutMs);
		const bool allowLoopbackTests = config.AllowLoopbackTestEndpoints;
		auto remainingMs = [&]() -> uint32_t {
			const uint64_t nowMs = NowMs();
			if (nowMs >= overallDeadlineMs) {
				return 0;
			}
			const uint64_t remaining = overallDeadlineMs - nowMs;
			return remaining > 0xFFFFFFFFULL ? 0xFFFFFFFFU : static_cast<uint32_t>(remaining);
		};

		// NAT-PMP (UDP 5351): map UDP then TCP; both must succeed for "NatPmpMapped".
		if (config.EnableNatPmp) {
			std::string gateway = config.GatewayIPv4.empty() ? DiscoverDefaultGatewayIPv4() : config.GatewayIPv4;
			if (gateway.empty()) {
				result.Detail = "natpmp_gateway_unavailable";
			} else {
				NetAddress gatewayAddress;
				if (!NetAddress::ParseIPv4(gateway, config.NatPmpPort, gatewayAddress) || !IsAllowedEndpoint(gatewayAddress.IPv4NetworkOrder, allowLoopbackTests)) {
					result.Detail = "natpmp_gateway_invalid";
				} else {
					result.NatPmpAttempted = true;
					impl.NatPmpGateway = gateway;
					impl.NatPmpPort = config.NatPmpPort;
					const uint32_t halfTimeout = std::max<uint32_t>(60U, std::min<uint32_t>(timeoutMs / 2U, std::max<uint32_t>(40U, remainingMs() / 2U)));
					auto requestProtocol = [&](uint8_t opcode, uint16_t& outExternalPort) {
						if (remainingMs() == 0) {
							return false;
						}
						NetSocket socket;
						if (!socket.BindUdp(0, true, false)) {
							return false;
						}
						uint8_t request[12] = {};
						request[0] = 0;
						request[1] = opcode;
						WriteBe16(request + 4, internalPort);
						WriteBe16(request + 6, externalPort);
						WriteBe32(request + 8, config.LeaseSeconds);
						const uint64_t deadline = std::min<uint64_t>(NowMs() + halfTimeout, overallDeadlineMs);
						for (int attempt = 0; attempt < 2 && NowMs() < deadline; ++attempt) {
							size_t sent = 0;
							socket.SendTo(request, sizeof(request), gatewayAddress, sent);
							const uint64_t waitUntil = std::min<uint64_t>(deadline, NowMs() + std::max<uint32_t>(40U, halfTimeout / 3U));
							while (NowMs() < waitUntil) {
								uint8_t response[64] = {};
								NetAddress source;
								size_t received = 0;
								const NetSocket::IoStatus status = socket.ReceiveFrom(response, sizeof(response), source, received);
								if (status == NetSocket::IoStatus::Ok) {
									// NAT-PMP responses must come from the gateway IP AND the NAT-PMP port.
									if (source.IPv4NetworkOrder != gatewayAddress.IPv4NetworkOrder || source.Port != gatewayAddress.Port) {
										continue;
									}
									uint16_t resultCode = 0;
									uint16_t responseInternal = 0;
									uint16_t responseExternal = 0;
									uint32_t responseLifetime = 0;
									NatPmpStatus parseStatus = NatPmpStatus::Malformed;
									if (!ParseNatPmpResponse(response, received, opcode, resultCode, responseInternal, responseExternal, responseLifetime, parseStatus)) {
										return false;
									}
									if (resultCode != 0 || responseInternal != internalPort || responseExternal == 0) {
										return false;
									}
									outExternalPort = responseExternal;
									return true;
								}
								if (status == NetSocket::IoStatus::WouldBlock) {
									SleepMs(5);
									continue;
								}
								return false;
							}
						}
						return false;
					};
					uint16_t mappedUdp = 0;
					uint16_t mappedTcp = 0;
					const bool udpMapped = requestProtocol(1, mappedUdp);
					const bool tcpMapped = requestProtocol(2, mappedTcp);
					impl.NatPmpUdpMapped = udpMapped;
					impl.NatPmpTcpMapped = tcpMapped;
					if (udpMapped) {
						impl.NatPmpUdpExternalPort = mappedUdp;
					}
					if (tcpMapped) {
						impl.NatPmpTcpExternalPort = mappedTcp;
					}
					result.NatPmpMapped = udpMapped && tcpMapped;
					result.Mapped = result.NatPmpMapped;
					if (result.NatPmpMapped) {
						result.Method = "natpmp";
						result.Detail = "mapped";
						impl.MappedExternalPort = mappedUdp;
					} else if (udpMapped || tcpMapped) {
						result.Detail = "natpmp_partial";
					} else if (result.Detail.empty()) {
						result.Detail = "natpmp_failed";
					}
				}
			}
		}

		// UPnP IGDv1: SSDP M-SEARCH + bounded HTTP description + SOAP AddPortMapping for TCP and UDP.
		if (!result.Mapped && config.EnableUpnp) {
			result.UpnpAttempted = true;
			std::string controlUrl;
			std::string serviceType = "urn:schemas-upnp-org:service:WANIPConnection:1";
			std::string detail = "upnp_no_device";
			bool endpointOk = false;
			std::string descriptionHost;
			uint16_t descriptionPort = 0;
			bool haveDescriptionEndpoint = false;
			std::string descriptionSourceIp;
			if (!config.UpnpControlUrlOverride.empty()) {
				controlUrl = config.UpnpControlUrlOverride;
				endpointOk = true;
			} else if (remainingMs() == 0) {
				detail = "upnp_budget_expired";
			} else {
				NetAddress ssdpAddress;
				if (!NetAddress::ParseIPv4(config.SsdpAddress, config.SsdpPort, ssdpAddress)) {
					detail = "upnp_ssdp_invalid";
				} else if (!IsAllowedSsdpTarget(ssdpAddress.IPv4NetworkOrder, allowLoopbackTests)) {
					detail = "upnp_ssdp_endpoint_rejected";
				} else {
					NetSocket ssdpSocket;
					if (!ssdpSocket.BindUdp(0, true, true)) {
						detail = "upnp_ssdp_bind_failed";
					} else {
						const std::string hostHeader = config.SsdpAddress + ":" + std::to_string(config.SsdpPort);
						const std::string msearch = "M-SEARCH * HTTP/1.1\r\n"
						                            "HOST: " +
						                            hostHeader + "\r\n"
						                                         "MAN: \"ssdp:discover\"\r\n"
						                                         "MX: 1\r\n"
						                                         "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n"
						                                         "\r\n";
						const uint64_t deadline = std::min<uint64_t>(NowMs() + std::max<uint32_t>(100U, timeoutMs / 2U), overallDeadlineMs);
						std::string location;
						uint32_t locationSourceAddress = 0;
						bool haveLocationSource = false;
						for (int attempt = 0; attempt < 2 && location.empty() && NowMs() < deadline; ++attempt) {
							size_t sent = 0;
							ssdpSocket.SendTo(reinterpret_cast<const uint8_t*>(msearch.data()), msearch.size(), ssdpAddress, sent);
							const uint64_t waitUntil = std::min<uint64_t>(deadline, NowMs() + std::max<uint32_t>(100U, timeoutMs / 4U));
							while (NowMs() < waitUntil && location.empty()) {
								uint8_t responseBuffer[c_MaxSsdpResponseBytes] = {};
								NetAddress source;
								size_t received = 0;
								const NetSocket::IoStatus status = ssdpSocket.ReceiveFrom(responseBuffer, sizeof(responseBuffer), source, received);
								if (status == NetSocket::IoStatus::Ok) {
									if (!IsAllowedEndpoint(source.IPv4NetworkOrder, allowLoopbackTests)) {
										continue; // Ignore non-LAN/link-local/public SSDP responses.
									}
									const std::string response(reinterpret_cast<const char*>(responseBuffer), received);
									if (!IsStrictHttp200(response)) {
										continue;
									}
									std::string parsedLocation;
									if (ExtractHeaderValue(response, "location", parsedLocation)) {
										location = parsedLocation;
										locationSourceAddress = source.IPv4NetworkOrder;
										haveLocationSource = true;
									}
								} else if (status == NetSocket::IoStatus::WouldBlock) {
									SleepMs(5);
								} else {
									break;
								}
							}
						}
						ssdpSocket.Close();
						if (location.empty()) {
							detail = "upnp_ssdp_timeout";
						} else if (!haveLocationSource) {
							detail = "upnp_description_url_rejected";
						} else {
							// M3 SSRF guard: LOCATION host must equal the SSDP responder source IP (and stay
							// within the allowed private/test-loopback endpoint class).
							const std::string expectedDescriptionHost = FormatIPv4NetworkOrder(locationSourceAddress);
							std::string locationUrlHost;
							uint16_t locationUrlPort = 0;
							std::string locationUrlPath;
							NetAddress descriptionAddress;
							std::string descriptionPath;
							if (!NetPortMapper::ParseHttpUrl(location, locationUrlHost, locationUrlPort, locationUrlPath) || locationUrlHost != expectedDescriptionHost || !PathAllowedForMapping(locationUrlPath)) {
								detail = "upnp_description_url_rejected";
							} else if (!ParseEndpointUrl(location, config.UpnpHttpPortOverride, descriptionAddress, descriptionHost, descriptionPort, descriptionPath) || !IsAllowedEndpoint(descriptionAddress.IPv4NetworkOrder, allowLoopbackTests)) {
								detail = "upnp_description_url_rejected";
							} else if (remainingMs() == 0) {
								detail = "upnp_budget_expired";
							} else {
								const std::string hostHeader = descriptionHost + ":" + std::to_string(descriptionPort);
								const std::string request = "GET " + descriptionPath + " HTTP/1.1\r\nHOST: " + hostHeader + "\r\nCONNECTION: close\r\n\r\n";
								std::string description;
								const uint32_t descriptionTimeout = std::min<uint32_t>(timeoutMs, std::max<uint32_t>(5U, remainingMs()));
								if (!HttpRequest(descriptionAddress, hostHeader, request, description, c_MaxHttpResponseBytes, descriptionTimeout)) {
									detail = "upnp_description_timeout";
								} else if (!IsStrictHttp200(description)) {
									detail = "upnp_description_http_error";
								} else if (!ExtractWanServiceControlUrl(description, serviceType, controlUrl)) {
									detail = "upnp_wan_service_missing";
								} else {
									descriptionSourceIp = expectedDescriptionHost;
									haveDescriptionEndpoint = true;
									endpointOk = true;
								}
							}
						}
					}
				}
			}
			if (endpointOk) {
				NetAddress controlAddress;
				std::string controlHost;
				uint16_t controlPort = 0;
				std::string controlPath;
				std::string absoluteControl = controlUrl;
				if (absoluteControl.compare(0, 7, "http://") != 0) {
					if (haveDescriptionEndpoint && !descriptionHost.empty()) {
						absoluteControl = "http://" + descriptionHost + ":" + std::to_string(descriptionPort) + (controlUrl.empty() ? "/" : (controlUrl[0] == '/' ? controlUrl : "/" + controlUrl));
					} else {
						endpointOk = false;
					}
				}
				if (endpointOk) {
					endpointOk = ParseEndpointUrl(absoluteControl, config.UpnpHttpPortOverride, controlAddress, controlHost, controlPort, controlPath);
				}
				if (endpointOk) {
					// M3: controlURL host must match the responder/description host and an allowed endpoint.
					const bool hostMatches = haveDescriptionEndpoint ? (controlHost == descriptionHost && (descriptionSourceIp.empty() || controlHost == descriptionSourceIp)) : IsAllowedEndpoint(controlAddress.IPv4NetworkOrder, allowLoopbackTests);
					endpointOk = hostMatches && IsAllowedEndpoint(controlAddress.IPv4NetworkOrder, allowLoopbackTests) && PathAllowedForMapping(controlPath) && !HasUnsafeTextChars(controlHost);
					if (!endpointOk) {
						detail = "upnp_control_url_host_rejected";
					}
				} else if (detail == "upnp_no_device") {
					detail = "upnp_control_url_invalid";
				}
				if (endpointOk) {
					std::string localIp = config.LocalIPv4;
					if (localIp.empty()) {
						DetectLocalIPv4(localIp);
					}
					NetAddress localAddress;
					if (localIp.empty()) {
						detail = "upnp_local_ip_unavailable";
					} else if (HasUnsafeTextChars(localIp) || !NetAddress::ParseIPv4(localIp, 1, localAddress) || !IsAllowedEndpoint(localAddress.IPv4NetworkOrder, allowLoopbackTests)) {
						detail = "upnp_local_ip_invalid";
					} else if (remainingMs() == 0) {
						detail = "upnp_budget_expired";
					} else {
						const std::string hostHeader = controlHost + ":" + std::to_string(controlPort);
						uint16_t errorCode = 0;
						// Each SOAP call gets half of the still-remaining Start() budget so the UDP call cannot
						// run past the overall deadline after the TCP call spent the budget.
						const uint32_t tcpBudget = remainingMs();
						const uint32_t tcpTimeout = std::min<uint32_t>(timeoutMs, std::max<uint32_t>(5U, tcpBudget / 2U));
						const bool tcpMapped = tcpBudget > 0 && SoapPortMapping(controlAddress, hostHeader, controlPath, serviceType, "AddPortMapping", "TCP", externalPort, internalPort, localIp, config.LeaseSeconds, tcpTimeout, errorCode);
						const uint32_t udpBudget = remainingMs();
						const uint32_t udpTimeout = std::min<uint32_t>(timeoutMs, std::max<uint32_t>(5U, udpBudget / 2U));
						const bool udpMapped = udpBudget > 0 && SoapPortMapping(controlAddress, hostHeader, controlPath, serviceType, "AddPortMapping", "UDP", externalPort, internalPort, localIp, config.LeaseSeconds, udpTimeout, errorCode);
						impl.UpnpTcpMapped = tcpMapped;
						impl.UpnpUdpMapped = udpMapped;
						result.UpnpMapped = tcpMapped && udpMapped;
						result.Mapped = result.UpnpMapped;
						if (tcpMapped || udpMapped) {
							// Track partial mappings too so Stop deletes whichever protocol succeeded.
							impl.UpnpControlUrl = absoluteControl;
							impl.UpnpControlPath = controlPath;
							impl.UpnpServiceType = serviceType;
							impl.UpnpHostHeader = hostHeader;
							impl.UpnpAddress = controlAddress;
							impl.UpnpLocalIp = localIp;
							impl.HasUpnpEndpoint = true;
						}
						if (result.UpnpMapped) {
							result.Method = "upnp";
							result.Detail = "mapped";
						} else if (tcpMapped || udpMapped) {
							detail = "upnp_partial";
						} else if (result.Detail.empty() || detail == "upnp_no_device") {
							detail = errorCode != 0 ? ("upnp_error_" + std::to_string(errorCode)) : "upnp_add_mapping_failed";
						}
					}
				}
			}
			if (!result.Mapped) {
				if (result.Detail.empty() || result.Detail == "natpmp_failed") {
					result.Detail = detail;
				}
			}
		}

		impl.Mapped = result.Mapped;
		if (!result.Mapped && result.Method.empty()) {
			result.Method = "none";
			if (result.Detail.empty()) {
				result.Detail = "failed";
			}
		}
		if (result.Detail.size() > 96) {
			result.Detail.resize(96);
		}
		impl.LastResult = result;
		impl.SavedResult = result;
		return result;
	}

	void NetPortMapper::Stop() {
		if (!m_Impl) {
			return;
		}
		Impl& impl = *m_Impl;
		if (!impl.Mapped && !impl.NatPmpTcpMapped && !impl.NatPmpUdpMapped && !impl.UpnpTcpMapped && !impl.UpnpUdpMapped) {
			impl.ResetMappingState();
			return;
		}
		const uint64_t stopDeadlineMs = NowMs() + 300ULL; // Whole Stop() budget is bounded to <= ~300 ms.
		auto stopRemainingMs = [&]() -> uint32_t {
			const uint64_t nowMs = NowMs();
			if (nowMs >= stopDeadlineMs) {
				return 0;
			}
			const uint64_t remaining = stopDeadlineMs - nowMs;
			return remaining > 0xFFFFFFFFULL ? 0xFFFFFFFFU : static_cast<uint32_t>(remaining);
		};
		const uint16_t internalPort = impl.SavedConfig.InternalPort;
		const uint16_t externalPort = impl.SavedConfig.ExternalPort != 0 ? impl.SavedConfig.ExternalPort : impl.MappedExternalPort;
		if ((impl.NatPmpTcpMapped || impl.NatPmpUdpMapped) && !impl.NatPmpGateway.empty()) {
			NetAddress gatewayAddress;
			if (NetAddress::ParseIPv4(impl.NatPmpGateway, impl.NatPmpPort, gatewayAddress)) {
				NetSocket socket;
				if (socket.BindUdp(0, true, false)) {
					auto unmapProtocol = [&](uint8_t opcode, uint16_t mappedExternalPort) {
						uint8_t request[12] = {};
						request[0] = 0;
						request[1] = opcode;
						WriteBe16(request + 4, internalPort);
						WriteBe16(request + 6, mappedExternalPort);
						WriteBe32(request + 8, 0); // lifetime 0 = delete mapping
						size_t sent = 0;
						socket.SendTo(request, sizeof(request), gatewayAddress, sent);
					};
					// NAT-PMP unmaps the port the gateway actually assigned (response external port), not the
					// suggested/requested port, which may differ.
					const uint16_t fallbackExternalPort = impl.MappedExternalPort != 0 ? impl.MappedExternalPort : externalPort;
					if (impl.NatPmpUdpMapped) {
						unmapProtocol(1, impl.NatPmpUdpExternalPort != 0 ? impl.NatPmpUdpExternalPort : fallbackExternalPort);
					}
					if (impl.NatPmpTcpMapped) {
						unmapProtocol(2, impl.NatPmpTcpExternalPort != 0 ? impl.NatPmpTcpExternalPort : fallbackExternalPort);
					}
					SleepMs(20);
				}
			}
		}
		if ((impl.UpnpTcpMapped || impl.UpnpUdpMapped) && impl.HasUpnpEndpoint) {
			uint16_t errorCode = 0;
			const std::string controlPath = impl.UpnpControlPath.empty() ? std::string("/control") : impl.UpnpControlPath;
			if (impl.UpnpTcpMapped && stopRemainingMs() > 0) {
				SoapPortMapping(impl.UpnpAddress, impl.UpnpHostHeader, controlPath, impl.UpnpServiceType, "DeletePortMapping", "TCP", externalPort, internalPort, impl.UpnpLocalIp, 0, stopRemainingMs(), errorCode);
			}
			if (impl.UpnpUdpMapped && stopRemainingMs() > 0) {
				SoapPortMapping(impl.UpnpAddress, impl.UpnpHostHeader, controlPath, impl.UpnpServiceType, "DeletePortMapping", "UDP", externalPort, internalPort, impl.UpnpLocalIp, 0, stopRemainingMs(), errorCode);
			}
		}
		impl.ResetMappingState();
	}

} // namespace RTE
