#pragma once

namespace RTE {

	/// Headless loopback self-test hook (-netselftest) for the Phase 4 transport/protocol foundation.
	class NetSelfTest {

	public:
		/// Runs all network checks on local loopback/ephemeral ports and prints a per-check report.
		/// @return Whether every check passed.
		static bool Run();
	};

} // namespace RTE
