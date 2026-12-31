#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace RTE {

	/// IPv4 endpoint for v1 networking (IPv6 is out of scope).
	struct NetAddress {
		uint32_t IPv4NetworkOrder = 0; //!< IPv4 address in network byte order (as stored in sockaddr_in.sin_addr.s_addr).
		uint16_t Port = 0; //!< Port in host byte order.

		/// Returns whether this address has a non-zero port.
		bool IsValid() const { return Port != 0; }

		/// Returns whether this address is on 127.0.0.0/8 (checks the first network-order byte).
		bool IsLoopback() const;

		bool operator==(const NetAddress& other) const { return IPv4NetworkOrder == other.IPv4NetworkOrder && Port == other.Port; }
		bool operator!=(const NetAddress& other) const { return !(*this == other); }

		/// Builds an address from an IPv4 network-order value and host-order port.
		static NetAddress FromNetworkOrder(uint32_t networkOrderAddress, uint16_t port);

		/// Builds an address from four IPv4 octets and a host-order port.
		static NetAddress FromIPv4Bytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port);

		/// Builds the loopback address 127.0.0.1:port.
		static NetAddress FromLoopback(uint16_t port);

		/// Parses a dotted-quad IPv4 address and decimal port (1..65535).
		static bool ParseIPv4(const std::string& host, uint16_t port, NetAddress& outAddress);

		/// Parses "a.b.c.d:port" (or "a.b.c.d" using defaultPort). IPv6 and hostnames are rejected.
		static bool ParseHostPort(const std::string& hostPort, uint16_t defaultPort, NetAddress& outAddress);
	};

	/// Cross-platform non-blocking IPv4 TCP/UDP socket wrapper (WinSock2 / POSIX).
	/// No GUI/gameplay dependencies; sockets are only used by transport code, never simulation classes.
	class NetSocket {

	public:
		enum class IoStatus : uint8_t {
			Ok = 0,
			WouldBlock,
			Closed,
			Error
		};

		NetSocket() = default;
		~NetSocket();
		NetSocket(const NetSocket&) = delete;
		NetSocket& operator=(const NetSocket&) = delete;
		NetSocket(NetSocket&& other) noexcept;
		NetSocket& operator=(NetSocket&& other) noexcept;

		/// Initializes the socket runtime (WSAStartup on Windows; no-op on POSIX). Idempotent.
		static bool InitializeSockets();

		/// Shuts down the socket runtime (WSACleanup on Windows; no-op on POSIX).
		static void ShutdownSockets();

		/// Returns whether InitializeSockets succeeded and ShutdownSockets has not been called.
		static bool AreSocketsInitialized();

		/// Returns a short description of the current thread's last socket error code.
		static std::string GetLastErrorString();

		/// Creates a non-blocking TCP listener bound to INADDR_ANY:port (port 0 picks an ephemeral port).
		bool Listen(uint16_t port, bool reuseAddress = true);

		/// Creates a non-blocking UDP socket bound to INADDR_ANY:port (port 0 picks an ephemeral port).
		bool BindUdp(uint16_t port, bool reuseAddress = true, bool enableBroadcast = false);

		/// Connects a non-blocking TCP socket to an IPv4 endpoint with a bounded timeout in milliseconds.
		bool Connect(const NetAddress& address, uint32_t timeoutMs = 5000);

		/// Accepts one pending TCP connection (non-blocking). Returns nullptr when none is pending or on failure.
		std::unique_ptr<NetSocket> Accept(NetAddress* outPeerAddress = nullptr);

		/// Sends bytes on a TCP socket without blocking. May send fewer bytes than requested.
		IoStatus Send(const uint8_t* data, size_t size, size_t& outBytesSent);

		/// Receives bytes from a TCP socket without blocking.
		IoStatus Receive(uint8_t* buffer, size_t capacity, size_t& outBytesReceived);

		/// Sends one UDP datagram without blocking.
		IoStatus SendTo(const uint8_t* data, size_t size, const NetAddress& destination, size_t& outBytesSent);

		/// Receives one UDP datagram without blocking.
		/// Datagram truncation contract: when the datagram is larger than capacity, the result is
		/// IoStatus::Ok with outBytesReceived == capacity (POSIX recvfrom truncates silently; Windows
		/// discards the datagram and reports WSAEMSGSIZE, which is mapped to the same result). Callers
		/// must treat outBytesReceived == capacity as truncated/oversize input.
		IoStatus ReceiveFrom(uint8_t* buffer, size_t capacity, NetAddress& outSource, size_t& outBytesReceived);

		/// Enables/disables SO_BROADCAST on this socket.
		bool SetBroadcast(bool enabled);

		/// Enables/disables non-blocking mode.
		bool SetNonBlocking(bool enabled);

		/// Enables/disables TCP_NODELAY on this socket.
		bool SetNoDelay(bool enabled);

		/// Returns the local bound port in host byte order, or 0 on failure.
		uint16_t GetLocalPort() const;

		/// Returns the connected peer address, or an invalid address on failure.
		NetAddress GetPeerAddress() const;

		/// Returns the native socket handle (-1 when invalid).
		intptr_t GetNativeHandle() const { return m_Handle; }

		/// Returns whether this wrapper owns a valid native socket.
		bool IsValid() const { return m_Handle >= 0; }

		/// Shuts down and closes the socket (idempotent).
		void Close();

	private:
		explicit NetSocket(intptr_t handle);

		intptr_t m_Handle = -1;
	};

} // namespace RTE
