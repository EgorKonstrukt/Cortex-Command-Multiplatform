#pragma once

namespace RTE {

	/// The logical audio buses that sounds can be routed through.
	enum class AudioBus : int {
		SFX = 0,
		UI = 1,
		Music = 2
	};

	/// A simple 3D vector used by the audio backend to avoid depending on gameplay types.
	struct AudioVector3 {
		float x = 0.0F;
		float y = 0.0F;
		float z = 0.0F;
	};

	inline int AudioBusToIndex(AudioBus bus) { return static_cast<int>(bus); }

} // namespace RTE
