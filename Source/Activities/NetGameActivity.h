#pragma once

#include "GameActivity.h"

#include <array>
#include <string>

namespace RTE {

	/// 16-slot network test activity. In live direct-IP lockstep mode it consumes the host roster from
	/// MultiplayerMan: the local human slot owns the single local screen (screen 0), remote humans keep
	/// human simulation logic without local screens/GUIs, and unused slots run AI. Offline mode keeps the
	/// original host slot 0 plus AI/scripted slots 1-15 behavior.
	class NetGameActivity : public GameActivity {

	public:
		EntityAllocation(NetGameActivity);
		SerializableOverrideMethods;
		ClassInfoGetters;

		/// Constructor method used to instantiate a NetGameActivity object in system memory.
		NetGameActivity();

		/// Destructor method used to clean up a NetGameActivity object before deletion from system memory.
		~NetGameActivity() override;

		/// Makes the NetGameActivity object ready for use.
		/// @return An error return value signaling success or any particular failure. Anything below 0 is an error signal.
		int Create() override;

		/// Creates a NetGameActivity to be identical to another, by deep copy.
		/// @param reference A reference to the NetGameActivity to deep copy.
		/// @return An error return value signaling success or any particular failure. Anything below 0 is an error signal.
		int Create(const NetGameActivity& reference);

		/// Resets the entire NetGameActivity, including its inherited members, to their default settings or values.
		void Reset() override {
			GameActivity::Reset();
			m_NetworkCompatible = true;
		}

		/// Destroys and resets (through Clear()) the NetGameActivity object.
		/// @param notInherited Whether to only destroy the members defined in this derived class, or to destroy all inherited members also.
		void Destroy(bool notInherited = false) override;

		/// Tells if a Scene supports this Activity. NetGameActivity runs on any loaded Scene.
		/// @param scene The Scene to check. Ownership is NOT transferred!
		/// @param teams How many teams we're checking for. Ignored by NetGameActivity.
		/// @return Whether the Scene is valid.
		bool SceneIsCompatible(Scene* scene, int teams = -1) override {
			(void)teams;
			return scene != nullptr;
		}

		/// Ensures all 16 logical slots are configured: in live network mode uses the synchronized host roster
		/// (local human slot owns screen 0; remote humans have no screen; remaining slots run AI); offline mode
		/// keeps host local slot 0 and AI/scripted slots 1-15.
		void SetupPlayers() override;

		/// Advances the activity and keeps the palette-safe network overlay in sync.
		void Update() override;

		/// Refreshes the palette-safe (8bpp-safe) HUD status overlay from MultiplayerMan status.
		/// Overlay-only: never mutates simulation-visible roster/control state and is a no-op for screen text in headless mode.
		/// Safe to call while the simulation is gated (waiting/desync/host loss/paused).
		void RefreshNetworkOverlay();

		/// Sets a short local confirmation prompt (e.g. keyboard Surrender/End confirm) shown in the overlay.
		void SetConfirmPrompt(const std::string& prompt);

		/// Applies deterministic roster slot-control changes at the simulation tick boundary (called from Update,
		/// after MultiplayerMan::BeginSimTick applied pending orders). AI mode switches the controlled actor to
		/// the deterministic AI controller; NoInput mode disables the controller.
		void ApplyNetworkRosterStates();

		/// Ends the live match after a fatal network fault (host loss or desync pause).
		void EndForNetworkFault();

	private:
		static Entity::ClassInfo m_sClass; //!< ClassInfo for this class.

		std::string m_LastOverlayMessage; //!< Last overlay text applied to screen 0.
		std::string m_ConfirmPrompt; //!< Local two-press confirmation prompt text.
		std::array<uint8_t, Players::MaxPlayerCount> m_AppliedControlMode{}; //!< Last applied SlotControlMode per slot (255 = unset).
		bool m_NetworkOverlayShown = false; //!< Whether this activity currently owns screen 0's text overlay.
		bool m_NetworkFaultHandled = false; //!< Whether the live network fault teardown already ran once.

		/// Applies one slot control mode to the slot's currently controlled actor (deterministic on every peer).
		void ApplySlotControlModeToActor(uint8_t slot, uint8_t mode);

		/// Clears all the member variables of this NetGameActivity, effectively resetting the members of this abstraction level only.
		void Clear();
	};

} // namespace RTE
