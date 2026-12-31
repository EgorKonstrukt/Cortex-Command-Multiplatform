#include "NetSocket.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// The project PCH (StandardIncludes.h) may include <windows.h> before this file;
// if it pulled in Winsock 1.1 (no WIN32_LEAN_AND_MEAN), use it instead of Winsock 2
// to avoid a winsock.h/winsock2.h conflict. All APIs used here are Winsock 1.1 compatible.
#include <windows.h>
#ifdef _WINSOCKAPI_
#include <winsock.h>
#ifndef SD_RECEIVE
#define SD_RECEIVE 0x00
#endif
#ifndef SD_SEND
#define SD_SEND 0x01
#endif
#ifndef SD_BOTH
#define SD_BOTH 0x02
#endif
#else
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#ifndef IPPROTO_TCP
#define IPPROTO_TCP 6
#endif
#ifndef IPPROTO_UDP
#define IPPROTO_UDP 17
#endif
#else
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <chrono>
#include <cstring>
#include <limits>

namespace RTE {

	namespace {

#ifdef _WIN32
		using NativeSocketType = SOCKET;
#else
		using NativeSocketType = int;
#endif

		bool s_SocketsInitialized = false;

		int GetLastSocketError() {
#ifdef _WIN32
			return WSAGetLastError();
#else
			return errno;
#endif
		}

		bool IsWouldBlockError(int errorCode) {
#ifdef _WIN32
			return errorCode == WSAEWOULDBLOCK;
#else
			return errorCode == EAGAIN || errorCode == EWOULDBLOCK;
#endif
		}

		bool IsInterruptedError(int errorCode) {
#ifdef _WIN32
			return errorCode == WSAEINTR;
#else
			return errorCode == EINTR;
#endif
		}

		bool IsConnectInProgressError(int errorCode) {
#ifdef _WIN32
			return errorCode == WSAEWOULDBLOCK || errorCode == WSAEINPROGRESS || errorCode == WSAEALREADY;
#else
			return errorCode == EINPROGRESS || errorCode == EALREADY;
#endif
		}

		int SendFlags() {
#ifdef MSG_NOSIGNAL
			return MSG_NOSIGNAL;
#else
			return 0;
#endif
		}

		sockaddr_in ToSockAddr(const NetAddress& address) {
			sockaddr_in result{};
			result.sin_family = AF_INET;
			result.sin_addr.s_addr = address.IPv4NetworkOrder;
			result.sin_port = htons(address.Port);
			return result;
		}

		bool WaitWritable(intptr_t handle, uint32_t timeoutMs) {
			const auto startTime = std::chrono::steady_clock::now();
			for (;;) {
				fd_set writeSet;
				FD_ZERO(&writeSet);
				timeval timeout{};
				uint32_t remainingMs = timeoutMs;
				if (timeoutMs > 0) {
					const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
					if (elapsed >= static_cast<long long>(timeoutMs)) {
						return false;
					}
					remainingMs = timeoutMs - static_cast<uint32_t>(elapsed);
				}
				timeout.tv_sec = static_cast<long>(remainingMs / 1000);
				timeout.tv_usec = static_cast<long>((remainingMs % 1000) * 1000);
#ifdef _WIN32
				SOCKET nativeHandle = static_cast<SOCKET>(handle);
				FD_SET(nativeHandle, &writeSet);
				const int selectResult = ::select(0, nullptr, &writeSet, nullptr, &timeout);
#else
				const int nativeHandle = static_cast<int>(handle);
				FD_SET(nativeHandle, &writeSet);
				const int selectResult = ::select(nativeHandle + 1, nullptr, &writeSet, nullptr, &timeout);
#endif
				if (selectResult > 0) {
					return true;
				}
				if (selectResult == 0) {
					return false;
				}
				const int errorCode = GetLastSocketError();
				if (!IsInterruptedError(errorCode)) {
					return false;
				}
				if (timeoutMs == 0) {
					return false;
				}
			}
		}

		void CloseNativeHandle(intptr_t handle) {
			if (handle < 0) {
				return;
			}
#ifdef _WIN32
			::closesocket(static_cast<SOCKET>(handle));
#else
			::close(static_cast<int>(handle));
#endif
		}

		void ConfigureSigPipe(intptr_t handle) {
#if defined(__APPLE__) && defined(SO_NOSIGPIPE)
			int enabled = 1;
			setsockopt(static_cast<NativeSocketType>(handle), SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled));
#else
			(void)handle;
#endif
		}

	} // namespace

	bool NetAddress::IsLoopback() const {
		// Convert from network byte order so the check is correct on both little- and big-endian hosts.
		return ((ntohl(IPv4NetworkOrder) >> 24) & 0xFFU) == 127U;
	}

	NetAddress NetAddress::FromNetworkOrder(uint32_t networkOrderAddress, uint16_t port) {
		NetAddress address;
		address.IPv4NetworkOrder = networkOrderAddress;
		address.Port = port;
		return address;
	}

	NetAddress NetAddress::FromIPv4Bytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port) {
		const uint32_t hostOrder = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(c) << 8) | static_cast<uint32_t>(d);
		return FromNetworkOrder(htonl(hostOrder), port);
	}

	NetAddress NetAddress::FromLoopback(uint16_t port) {
		return FromIPv4Bytes(127, 0, 0, 1, port);
	}

	bool NetAddress::ParseIPv4(const std::string& host, uint16_t port, NetAddress& outAddress) {
		if (port == 0) {
			return false;
		}
		uint8_t octets[4] = {0, 0, 0, 0};
		size_t index = 0;
		size_t position = 0;
		while (position < host.size()) {
			if (index >= 4) {
				return false;
			}
			if (host[position] < '0' || host[position] > '9') {
				return false;
			}
			uint32_t value = 0;
			size_t digits = 0;
			while (position < host.size() && host[position] >= '0' && host[position] <= '9') {
				if (digits >= 3) {
					return false;
				}
				value = value * 10U + static_cast<uint32_t>(host[position] - '0');
				position++;
				digits++;
			}
			if (digits == 0 || value > 255U) {
				return false;
			}
			octets[index] = static_cast<uint8_t>(value);
			index++;
			if (position < host.size()) {
				if (host[position] != '.') {
					return false;
				}
				position++;
				if (position >= host.size()) {
					return false;
				}
			}
		}
		if (index != 4) {
			return false;
		}
		outAddress = FromIPv4Bytes(octets[0], octets[1], octets[2], octets[3], port);
		return true;
	}

	bool NetAddress::ParseHostPort(const std::string& hostPort, uint16_t defaultPort, NetAddress& outAddress) {
		if (hostPort.empty()) {
			return false;
		}
		const size_t colon = hostPort.find(':');
		if (colon == std::string::npos) {
			return ParseIPv4(hostPort, defaultPort, outAddress);
		}
		if (hostPort.find(':', colon + 1) != std::string::npos) {
			return false; // IPv6 or malformed input is unsupported in v1.
		}
		const std::string host = hostPort.substr(0, colon);
		const std::string portString = hostPort.substr(colon + 1);
		if (host.empty() || portString.empty() || portString.size() > 5) {
			return false;
		}
		uint32_t portValue = 0;
		for (const char character: portString) {
			if (character < '0' || character > '9') {
				return false;
			}
			portValue = portValue * 10U + static_cast<uint32_t>(character - '0');
		}
		if (portValue == 0 || portValue > 65535U) {
			return false;
		}
		return ParseIPv4(host, static_cast<uint16_t>(portValue), outAddress);
	}

	NetSocket::NetSocket(intptr_t handle) :
	    m_Handle(handle) {}

	NetSocket::~NetSocket() {
		Close();
	}

	NetSocket::NetSocket(NetSocket&& other) noexcept :
	    m_Handle(other.m_Handle) {
		other.m_Handle = -1;
	}

	NetSocket& NetSocket::operator=(NetSocket&& other) noexcept {
		if (this != &other) {
			Close();
			m_Handle = other.m_Handle;
			other.m_Handle = -1;
		}
		return *this;
	}

	bool NetSocket::InitializeSockets() {
		if (s_SocketsInitialized) {
			return true;
		}
#ifdef _WIN32
		WSADATA wsaData{};
		const int result = WSAStartup(MAKEWORD(2, 2), &wsaData);
		if (result != 0) {
			return false;
		}
#endif
		s_SocketsInitialized = true;
		return true;
	}

	void NetSocket::ShutdownSockets() {
		if (!s_SocketsInitialized) {
			return;
		}
#ifdef _WIN32
		WSACleanup();
#endif
		s_SocketsInitialized = false;
	}

	bool NetSocket::AreSocketsInitialized() {
		return s_SocketsInitialized;
	}

	std::string NetSocket::GetLastErrorString() {
		const int errorCode = GetLastSocketError();
#ifdef _WIN32
		return "winsock error " + std::to_string(errorCode);
#else
		return std::string(std::strerror(errorCode));
#endif
	}

	bool NetSocket::Listen(uint16_t port, bool reuseAddress) {
		Close();
		if (!InitializeSockets()) {
			return false;
		}
#ifdef _WIN32
		const SOCKET nativeSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (nativeSocket == INVALID_SOCKET) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#else
		const int nativeSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (nativeSocket < 0) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#endif
		ConfigureSigPipe(m_Handle);
		if (reuseAddress) {
			int enabled = 1;
			setsockopt(static_cast<NativeSocketType>(m_Handle), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&enabled), sizeof(enabled));
		}
		const sockaddr_in bindAddress = ToSockAddr(NetAddress::FromNetworkOrder(htonl(INADDR_ANY), port));
		if (::bind(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<const sockaddr*>(&bindAddress), sizeof(bindAddress)) != 0) {
			Close();
			return false;
		}
		if (::listen(static_cast<NativeSocketType>(m_Handle), SOMAXCONN) != 0) {
			Close();
			return false;
		}
		if (!SetNonBlocking(true)) {
			Close();
			return false;
		}
		return true;
	}

	bool NetSocket::BindUdp(uint16_t port, bool reuseAddress, bool enableBroadcast) {
		Close();
		if (!InitializeSockets()) {
			return false;
		}
#ifdef _WIN32
		const SOCKET nativeSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (nativeSocket == INVALID_SOCKET) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#else
		const int nativeSocket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (nativeSocket < 0) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#endif
		ConfigureSigPipe(m_Handle);
		if (reuseAddress) {
			int enabled = 1;
			setsockopt(static_cast<NativeSocketType>(m_Handle), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&enabled), sizeof(enabled));
		}
		const sockaddr_in bindAddress = ToSockAddr(NetAddress::FromNetworkOrder(htonl(INADDR_ANY), port));
		if (::bind(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<const sockaddr*>(&bindAddress), sizeof(bindAddress)) != 0) {
			Close();
			return false;
		}
		if (!SetNonBlocking(true)) {
			Close();
			return false;
		}
		if (enableBroadcast && !SetBroadcast(true)) {
			Close();
			return false;
		}
		return true;
	}

	bool NetSocket::Connect(const NetAddress& address, uint32_t timeoutMs) {
		Close();
		if (!address.IsValid() || !InitializeSockets()) {
			return false;
		}
#ifdef _WIN32
		const SOCKET nativeSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (nativeSocket == INVALID_SOCKET) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#else
		const int nativeSocket = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (nativeSocket < 0) {
			return false;
		}
		m_Handle = static_cast<intptr_t>(nativeSocket);
#endif
		ConfigureSigPipe(m_Handle);
		if (!SetNonBlocking(true)) {
			Close();
			return false;
		}
		const sockaddr_in remote = ToSockAddr(address);
		int connectResult = ::connect(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<const sockaddr*>(&remote), sizeof(remote));
		if (connectResult != 0) {
			const int errorCode = GetLastSocketError();
			if (!IsConnectInProgressError(errorCode)) {
				Close();
				return false;
			}
			if (!WaitWritable(m_Handle, timeoutMs)) {
				Close();
				return false;
			}
			int socketError = 0;
#ifdef _WIN32
			int socketErrorLength = sizeof(socketError);
#else
			socklen_t socketErrorLength = sizeof(socketError);
#endif
			if (::getsockopt(static_cast<NativeSocketType>(m_Handle), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&socketError), &socketErrorLength) != 0 || socketError != 0) {
				Close();
				return false;
			}
		}
		SetNoDelay(true);
		return true;
	}

	std::unique_ptr<NetSocket> NetSocket::Accept(NetAddress* outPeerAddress) {
		if (!IsValid()) {
			return nullptr;
		}
#ifdef _WIN32
		sockaddr_in peerAddress{};
		int peerAddressLength = sizeof(peerAddress);
		const SOCKET acceptedSocket = ::accept(static_cast<SOCKET>(m_Handle), reinterpret_cast<sockaddr*>(&peerAddress), &peerAddressLength);
		if (acceptedSocket == INVALID_SOCKET) {
			return nullptr;
		}
		const intptr_t acceptedHandle = static_cast<intptr_t>(acceptedSocket);
#else
		sockaddr_in peerAddress{};
		socklen_t peerAddressLength = sizeof(peerAddress);
		const int acceptedSocket = ::accept(static_cast<int>(m_Handle), reinterpret_cast<sockaddr*>(&peerAddress), &peerAddressLength);
		if (acceptedSocket < 0) {
			return nullptr;
		}
		const intptr_t acceptedHandle = static_cast<intptr_t>(acceptedSocket);
#endif
		std::unique_ptr<NetSocket> accepted(new NetSocket(acceptedHandle));
		ConfigureSigPipe(acceptedHandle);
		if (!accepted->SetNonBlocking(true)) {
			accepted->Close();
			return nullptr;
		}
		accepted->SetNoDelay(true);
		if (outPeerAddress) {
			*outPeerAddress = NetAddress::FromNetworkOrder(peerAddress.sin_addr.s_addr, ntohs(peerAddress.sin_port));
		}
		return accepted;
	}

	NetSocket::IoStatus NetSocket::Send(const uint8_t* data, size_t size, size_t& outBytesSent) {
		outBytesSent = 0;
		if (!IsValid() || (data == nullptr && size > 0)) {
			return IoStatus::Error;
		}
		if (size == 0) {
			return IoStatus::Ok;
		}
		for (;;) {
			const int sendResult = static_cast<int>(::send(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<const char*>(data), static_cast<int>(size), SendFlags()));
			if (sendResult >= 0) {
				outBytesSent = static_cast<size_t>(sendResult);
				return IoStatus::Ok;
			}
			const int errorCode = GetLastSocketError();
			if (IsInterruptedError(errorCode)) {
				continue;
			}
			if (IsWouldBlockError(errorCode)) {
				return IoStatus::WouldBlock;
			}
			return IoStatus::Error;
		}
	}

	NetSocket::IoStatus NetSocket::Receive(uint8_t* buffer, size_t capacity, size_t& outBytesReceived) {
		outBytesReceived = 0;
		if (!IsValid() || (buffer == nullptr && capacity > 0)) {
			return IoStatus::Error;
		}
		if (capacity == 0) {
			return IoStatus::Ok;
		}
		for (;;) {
			const int receiveResult = static_cast<int>(::recv(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<char*>(buffer), static_cast<int>(capacity), 0));
			if (receiveResult > 0) {
				outBytesReceived = static_cast<size_t>(receiveResult);
				return IoStatus::Ok;
			}
			if (receiveResult == 0) {
				return IoStatus::Closed;
			}
			const int errorCode = GetLastSocketError();
			if (IsInterruptedError(errorCode)) {
				continue;
			}
			if (IsWouldBlockError(errorCode)) {
				return IoStatus::WouldBlock;
			}
			return IoStatus::Error;
		}
	}

	NetSocket::IoStatus NetSocket::SendTo(const uint8_t* data, size_t size, const NetAddress& destination, size_t& outBytesSent) {
		outBytesSent = 0;
		if (!IsValid() || !destination.IsValid() || (data == nullptr && size > 0)) {
			return IoStatus::Error;
		}
		const sockaddr_in remote = ToSockAddr(destination);
		for (;;) {
			const int sendResult = static_cast<int>(::sendto(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<const char*>(data), static_cast<int>(size), SendFlags(), reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)));
			if (sendResult >= 0) {
				outBytesSent = static_cast<size_t>(sendResult);
				return IoStatus::Ok;
			}
			const int errorCode = GetLastSocketError();
			if (IsInterruptedError(errorCode)) {
				continue;
			}
			if (IsWouldBlockError(errorCode)) {
				return IoStatus::WouldBlock;
			}
			return IoStatus::Error;
		}
	}

	NetSocket::IoStatus NetSocket::ReceiveFrom(uint8_t* buffer, size_t capacity, NetAddress& outSource, size_t& outBytesReceived) {
		outBytesReceived = 0;
		outSource = NetAddress();
		if (!IsValid() || (buffer == nullptr && capacity > 0)) {
			return IoStatus::Error;
		}
		if (capacity == 0) {
			return IoStatus::Ok;
		}
		for (;;) {
			sockaddr_in source{};
#ifdef _WIN32
			int sourceLength = sizeof(source);
			const int receiveResult = static_cast<int>(::recvfrom(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<char*>(buffer), static_cast<int>(capacity), 0, reinterpret_cast<sockaddr*>(&source), &sourceLength));
#else
			socklen_t sourceLength = sizeof(source);
			const int receiveResult = static_cast<int>(::recvfrom(static_cast<int>(m_Handle), reinterpret_cast<char*>(buffer), static_cast<int>(capacity), 0, reinterpret_cast<sockaddr*>(&source), &sourceLength));
#endif
			if (receiveResult >= 0) {
				outBytesReceived = static_cast<size_t>(receiveResult);
				outSource = NetAddress::FromNetworkOrder(source.sin_addr.s_addr, ntohs(source.sin_port));
				return IoStatus::Ok;
			}
			const int errorCode = GetLastSocketError();
			if (IsInterruptedError(errorCode)) {
				continue;
			}
			if (IsWouldBlockError(errorCode)) {
				return IoStatus::WouldBlock;
			}
#ifdef _WIN32
			if (errorCode == WSAEMSGSIZE) {
				// Windows discards the truncated datagram and reports WSAEMSGSIZE; report a full buffer so
				// bounds-checking callers classify oversize datagrams consistently with POSIX truncation.
				outBytesReceived = capacity;
				outSource = NetAddress::FromNetworkOrder(source.sin_addr.s_addr, ntohs(source.sin_port));
				return IoStatus::Ok;
			}
			if (errorCode == WSAECONNRESET) {
				// Transient ICMP port-unreachable feedback on UDP; treat as no data rather than fatal.
				return IoStatus::WouldBlock;
			}
#endif
			return IoStatus::Error;
		}
	}

	bool NetSocket::SetBroadcast(bool enabled) {
		if (!IsValid()) {
			return false;
		}
		const int value = enabled ? 1 : 0;
		return setsockopt(static_cast<NativeSocketType>(m_Handle), SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&value), sizeof(value)) == 0;
	}

	bool NetSocket::SetNonBlocking(bool enabled) {
		if (!IsValid()) {
			return false;
		}
#ifdef _WIN32
		u_long mode = enabled ? 1UL : 0UL;
		return ioctlsocket(static_cast<SOCKET>(m_Handle), FIONBIO, &mode) == 0;
#else
		const int flags = fcntl(static_cast<int>(m_Handle), F_GETFL, 0);
		if (flags < 0) {
			return false;
		}
		const int updatedFlags = enabled ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
		return fcntl(static_cast<int>(m_Handle), F_SETFL, updatedFlags) == 0;
#endif
	}

	bool NetSocket::SetNoDelay(bool enabled) {
		if (!IsValid()) {
			return false;
		}
#ifdef TCP_NODELAY
		const int value = enabled ? 1 : 0;
		return setsockopt(static_cast<NativeSocketType>(m_Handle), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&value), sizeof(value)) == 0;
#else
		(void)enabled;
		return true;
#endif
	}

	uint16_t NetSocket::GetLocalPort() const {
		if (!IsValid()) {
			return 0;
		}
		sockaddr_in localAddress{};
#ifdef _WIN32
		int addressLength = sizeof(localAddress);
#else
		socklen_t addressLength = sizeof(localAddress);
#endif
		if (::getsockname(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<sockaddr*>(&localAddress), &addressLength) != 0) {
			return 0;
		}
		return ntohs(localAddress.sin_port);
	}

	NetAddress NetSocket::GetPeerAddress() const {
		if (!IsValid()) {
			return NetAddress();
		}
		sockaddr_in peerAddress{};
#ifdef _WIN32
		int addressLength = sizeof(peerAddress);
#else
		socklen_t addressLength = sizeof(peerAddress);
#endif
		if (::getpeername(static_cast<NativeSocketType>(m_Handle), reinterpret_cast<sockaddr*>(&peerAddress), &addressLength) != 0) {
			return NetAddress();
		}
		return NetAddress::FromNetworkOrder(peerAddress.sin_addr.s_addr, ntohs(peerAddress.sin_port));
	}

	void NetSocket::Close() {
		if (m_Handle < 0) {
			return;
		}
#ifdef _WIN32
		::shutdown(static_cast<SOCKET>(m_Handle), SD_BOTH);
#else
		::shutdown(static_cast<int>(m_Handle), SHUT_RDWR);
#endif
		CloseNativeHandle(m_Handle);
		m_Handle = -1;
	}

} // namespace RTE
