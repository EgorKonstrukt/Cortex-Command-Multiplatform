#pragma once

namespace RTE {

	/// Headless loopback self-test hook (-netselftest) for the Phase 4 transport/protocol foundation.
	class NetSelfTest {

	public:
		/// Runs all network checks on local loopback/ephemeral ports and prints a per-check report.
		/// @param includeFuzz Whether to additionally run extended Phase 7 bounded deterministic fuzz vectors (`--fuzz`).
		/// @param includeManifest Whether to run Phase 8 SHA-256/manifest/codec checks (`--manifest`; enabled by default).
		/// @param includeModSync Whether to run Phase 8 ModSync filesystem boundary checks (`--modsync`; enabled by default).
		/// @param includeSecurity Whether to run Phase 9 crypto/security/port-mapper checks (`--security`).
		/// @param includeResync Whether to run Phase 10 restart-only rejoin fallback contract checks (`--resync`).
		/// @return Whether every check passed.
		static bool Run(bool includeFuzz = false, bool includeManifest = true, bool includeModSync = true, bool includeSecurity = false, bool includeResync = false);
	};

} // namespace RTE
