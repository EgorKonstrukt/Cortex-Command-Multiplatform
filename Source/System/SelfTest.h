#pragma once

namespace RTE {

	/// Headless self-test hook (-selftest) for the 16-player/16-color/16-team engine slice.
	class SelfTest {

	public:
		/// Runs all self-test checks and prints a clear per-check report.
		/// @return Whether every check passed.
		static bool Run();
	};

} // namespace RTE
