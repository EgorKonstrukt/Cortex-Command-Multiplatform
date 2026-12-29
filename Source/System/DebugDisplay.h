#pragma once

namespace RTE {
	namespace DebugDisplay {
		// Runtime debug view toggles (not persisted in Settings.ini).
		inline bool ShowPathfinding = false; //!< RAlt+F1: pathfinder grid, costs, cached stats and actor paths.
		inline bool ShowAI = false; //!< RAlt+F3: per-actor AI state and Lua AI behavior/goal overlays.
		inline bool ShowPerformance = false; //!< RAlt+F6: detailed frame, thread, script and pathfinding performance stats.
	} // namespace DebugDisplay
} // namespace RTE
