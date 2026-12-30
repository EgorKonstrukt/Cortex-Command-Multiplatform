#pragma once

#include "GameActivity.h"

namespace RTE {

	/// Offline 16-slot network test activity. Host/local slot 0 owns the only local screen (screen 0);
	/// slots 1-15 run as AI/scripted players on teams 2-16 until the network layer is added in later phases.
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

		/// Ensures all 16 logical slots are configured: host local human slot 0 with screen 0, slots 1-15 AI/scripted.
		void SetupPlayers() override;

	private:
		static Entity::ClassInfo m_sClass; //!< ClassInfo for this class.

		/// Clears all the member variables of this NetGameActivity, effectively resetting the members of this abstraction level only.
		void Clear();
	};

} // namespace RTE
