#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace RTE {

	class StateHasher;

	/// A frozen snapshot of every simulation-affecting setting for a match.
	/// Host match config is applied on every peer before Activity::Start() and encoded for handshake.
	class SimConfig {

	public:
		static constexpr uint8_t c_EncodeVersion = 1; //!< Version tag of the encoded config.
		static constexpr size_t c_EncodedSize = 22; //!< Fixed encoded size in bytes.
		static_assert(c_EncodedSize == 22, "SimConfig encoded size must stay at its documented fixed width.");
		static constexpr uint32_t c_FixedSimTickRateHz = 60; //!< Fixed simulation tick rate required for lockstep.
		static constexpr int32_t c_DefaultPathFinderGridNodeSize = 24; //!< Default pathfinder grid node size (SCENEGRIDSIZE).
		static constexpr int32_t c_MinAIUpdateInterval = 1; //!< Lowest valid AI update interval.
		static constexpr int32_t c_MaxAIUpdateInterval = 1024; //!< Highest valid AI update interval.
		static constexpr int32_t c_MinLuaStatesOverride = -1; //!< Lowest valid Lua state count override (use deterministic default).
		static constexpr int32_t c_MaxLuaStatesOverride = 256; //!< Highest valid Lua state count override.
		static constexpr int32_t c_DeterministicLuaStateCount = 4; //!< Lua state count used when freezing a deterministic config.
		static constexpr int32_t c_MinPathFinderGridNodeSize = 1; //!< Lowest valid pathfinder grid node size.
		static constexpr int32_t c_MaxPathFinderGridNodeSize = 4096; //!< Highest valid pathfinder grid node size.

		uint32_t SeedOffset = 0; //!< RNG seed offset frozen for the match.
		int32_t AIUpdateInterval = 2; //!< AI update throttle, in sim updates.
		int32_t NumberOfLuaStatesOverride = -1; //!< Threaded Lua state count override, -1 for default.
		uint8_t ForceImmediatePathingRequestCompletion = 0; //!< Whether pathing requests complete immediately (0/1).
		int32_t PathFinderGridNodeSize = c_DefaultPathFinderGridNodeSize; //!< Pathfinder grid node size in pixels.
		uint32_t SimTickRateHz = c_FixedSimTickRateHz; //!< Simulation tick rate; fixed at 60 Hz.

		/// Captures a snapshot of the current raw simulation-affecting settings (without freezing it for a match).
		/// @return The captured, normalized config.
		static SimConfig CaptureFromCurrentSettings();

		/// Clamps and normalizes fields into valid ranges (including forcing the fixed 60 Hz sim tick rate).
		void Normalize();

		/// Checks that every field is within its accepted range and the sim tick rate is the fixed 60 Hz.
		/// @return Whether this config is valid for freezing, encoding or applying.
		bool Validate() const;

		/// Applies this config's frozen fields to the settings/simulation managers.
		/// Does nothing unless a frozen or launch-prepared deterministic config is active.
		void Apply() const;

		/// Hides the config fields in a deterministic StateHasher.
		/// This is handshake/metadata coverage: the active simulation state hash does not currently call HashState().
		/// @param hasher The hasher to add fields to.
		void HashState(StateHasher& hasher) const;

		/// Encodes this config into fixed-width little-endian bytes for handshake messages.
		/// @return The encoded bytes.
		std::vector<uint8_t> Encode() const;

		/// Bounds-checked decoding of a config from handshake bytes.
		/// Requires exactly c_EncodedSize bytes; trailing bytes are rejected.
		/// @param data Pointer to encoded bytes.
		/// @param size Number of available bytes; must equal c_EncodedSize.
		/// @return Whether decoding succeeded with valid version and ranges.
		bool Decode(const uint8_t* data, size_t size);

		/// Pre-init hook called before LuaMan::Initialize()/manager initialization on deterministic, scripted
		/// or lockstep launches. Freezes a deterministic config (including the Lua state count) and reseeds
		/// the RNG so Lua states consume the frozen seed offset. Normal single-player launches are unaffected.
		/// @param deterministicOrScriptedLaunch Whether this launch is deterministic/scripted/networked.
		static void PrepareForLaunch(bool deterministicOrScriptedLaunch);

		/// Freezes an explicit host-supplied match config and applies it. Rejects invalid configs.
		/// If NumberOfLuaStatesOverride is -1 it is resolved to the deterministic count so peers agree.
		/// @param config The host match config to freeze and apply.
		/// @return Whether the config was valid and frozen.
		static bool FreezeForMatch(const SimConfig& config);

		/// Clears an explicitly frozen match config so the next activity start captures local settings again.
		static void ClearFrozenMatchConfig();

		/// Gets whether an explicit host match config is currently frozen.
		static bool IsFrozenForMatch();

		/// Gets whether any frozen or deterministic launch-prepared config is active.
		static bool IsAnyFrozen();

		/// Gets whether a deterministic/scripted launch config was prepared before Lua initialization.
		static bool IsLaunchPrepared();

		/// Gets the Lua state count required by the active frozen config, or -1 if no frozen config is active.
		static int GetRequiredLuaStateCount();

		/// Gets the active config snapshot (last frozen or captured-at-activity-start config).
		static const SimConfig& GetActive();

		/// Called by ActivityMan::StartActivity before Activity::Start. In normal mode it only snapshots
		/// local raw settings (no settings/manager mutation). In frozen/deterministic mode it applies the
		/// frozen values and verifies Lua state count/seed consistency.
		static void CaptureAndApplyAtActivityStart();

		/// Restores the raw host settings around a Settings.ini write and reapplies frozen values afterwards,
		/// so frozen host/lockstep values can never be persisted by UpdateSettingsFile().
		class PersistenceGuard {
		public:
			PersistenceGuard();
			~PersistenceGuard();
			PersistenceGuard(const PersistenceGuard&) = delete;
			PersistenceGuard& operator=(const PersistenceGuard&) = delete;

		private:
			bool m_Restored = false;
		};

	private:
		static bool s_FrozenForMatch; //!< Whether an explicit host config has been frozen.
		static bool s_PreparedForLaunch; //!< Whether a deterministic/scripted launch config was prepared pre-init.
		static SimConfig s_Active; //!< Active config snapshot.
	};
} // namespace RTE
