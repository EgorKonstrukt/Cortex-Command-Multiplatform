#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace RTE {

	/// Best-effort local-network port mapper for optional NAT convenience (DR-NET Phase 9):
	/// NAT-PMP (UDP 5351, RFC 6886) and UPnP IGDv1 (SSDP M-SEARCH + bounded HTTP/SOAP
	/// AddPortMapping/DeletePortMapping). Never throws, uses bounded timeouts and bounded parsing,
	/// never contacts external services, and failures never block or fail hosting. Injectable
	/// endpoints exist so tests use loopback mock servers only.
	class NetPortMapper {

	public:
		struct Config {
			uint16_t InternalPort = 47600;
			uint16_t ExternalPort = 0; //!< 0 = same as InternalPort.
			uint16_t LeaseSeconds = 3600;
			uint32_t TimeoutMs = 1000; //!< Total wall-clock budget for the whole Start() call (clamped 50..10000).
			bool EnableNatPmp = true;
			bool EnableUpnp = true;
			// Optional test/injection overrides (empty = real discovery).
			std::string GatewayIPv4; //!< NAT-PMP gateway override (dotted quad; e.g. loopback mock).
			uint16_t NatPmpPort = 5351;
			std::string SsdpAddress = "239.255.255.250";
			uint16_t SsdpPort = 1900;
			std::string LocalIPv4; //!< NewInternalClient override for UPnP SOAP (empty = detect LAN IPv4).
			std::string UpnpControlUrlOverride; //!< Absolute http://ip:port/path; skips SSDP+description discovery.
			uint16_t UpnpHttpPortOverride = 0; //!< When non-zero, forces all UPnP HTTP ports (mock/tests).
			bool AllowLoopbackTestEndpoints = false; //!< Test-only: permits loopback gateway/SSDP/HTTP mock endpoints.
		};

		struct Result {
			bool Attempted = false;
			bool Mapped = false;
			bool NatPmpAttempted = false;
			bool NatPmpMapped = false;
			bool UpnpAttempted = false;
			bool UpnpMapped = false;
			std::string Method; //!< "disabled", "natpmp", "upnp", "none".
			std::string Detail; //!< Bounded, log-safe summary (no secrets).
		};

		enum class NatPmpStatus : uint8_t {
			Ok = 0,
			Malformed,
			ResultError,
			WrongOpcode
		};

		NetPortMapper();
		~NetPortMapper();
		NetPortMapper(const NetPortMapper&) = delete;
		NetPortMapper& operator=(const NetPortMapper&) = delete;

		/// Attempts to map TCP + UDP at InternalPort. Best-effort and bounded by the total TimeoutMs
		/// wall-clock budget; returns the bounded outcome (partial protocol mappings are tracked/unmapped).
		Result Start(const Config& config);

		/// Best-effort unmaps what was mapped (bounded short timeout).
		void Stop();

		bool IsMapped() const;
		const Result& GetLastResult() const;

		/// Pure bounded parsers (also used by selftests).
		static bool ParseNatPmpResponse(const uint8_t* data, size_t size, uint8_t expectedOpcode, uint16_t& outResultCode, uint16_t& outInternalPort, uint16_t& outExternalPort, uint32_t& outLifetimeSeconds, NatPmpStatus& outStatus);
		static bool ExtractHeaderValue(const std::string& response, const std::string& headerName, std::string& outValue);
		static bool ExtractTagValue(const std::string& xml, const std::string& tag, std::string& outValue);
		static bool ExtractWanServiceControlUrl(const std::string& descriptionXml, std::string& outServiceType, std::string& outControlUrl);
		static bool ParseHttpUrl(const std::string& url, std::string& outHost, uint16_t& outPort, std::string& outPath);

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};

} // namespace RTE
