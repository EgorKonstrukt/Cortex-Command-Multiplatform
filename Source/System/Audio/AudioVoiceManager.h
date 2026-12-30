#pragma once

#include <mutex>

namespace RTE {

	/// Tracks the playback voice budget for the audio backend: a fixed pool of real voices plus a
	/// larger pool of virtual voices. Real voices produce audio; virtual voices are allocated when
	/// all real voices are busy and are counted separately (stealing/virtual->real promotion is not
	/// implemented in the first-pass backend; see the completion report).
	class AudioVoiceManager {

	public:
		static constexpr int c_DefaultMaxRealVoices = 128;
		static constexpr int c_DefaultMaxVirtualVoices = 1024;

		/// Constructor. Initializes with the default voice limits.
		AudioVoiceManager();
		/// Destructor.
		~AudioVoiceManager() = default;

		/// Initializes the voice budget and resets current counts.
		/// @param maxRealVoices Maximum number of real voices.
		/// @param maxVirtualVoices Maximum number of virtual voices.
		void Initialize(int maxRealVoices = c_DefaultMaxRealVoices, int maxVirtualVoices = c_DefaultMaxVirtualVoices);

		/// Resets current voice counts to zero, keeping the configured limits.
		void Reset();

		/// Acquires a voice. If a real voice is available it is taken; otherwise, when allowed, a
		/// virtual voice is taken.
		/// @param allowVirtual Whether a virtual voice may be allocated when no real voice is free.
		/// @param outIsReal Set to whether the acquired voice is real.
		/// @return Whether a voice was acquired.
		bool AcquireVoice(bool allowVirtual, bool* outIsReal);

		/// Releases a previously acquired voice.
		/// @param wasReal Whether the released voice was real.
		void ReleaseVoice(bool wasReal);

		/// Gets the configured maximum number of real voices.
		int GetMaxRealVoices() const;
		/// Gets the configured maximum number of virtual voices.
		int GetMaxVirtualVoices() const;
		/// Gets the current number of active real voices.
		int GetRealVoiceCount() const;
		/// Gets the current number of active virtual voices.
		int GetVirtualVoiceCount() const;
		/// Gets the current total number of active voices.
		int GetTotalVoiceCount() const;

		/// Gets whether a real voice is available.
		bool HasFreeRealVoice() const;
		/// Gets whether a virtual voice is available.
		bool HasFreeVirtualVoice() const;

	private:
		mutable std::mutex m_Mutex; //!< Guards the counters for thread-safe allocation/release.
		int m_MaxRealVoices = c_DefaultMaxRealVoices; //!< Configured real voice cap.
		int m_MaxVirtualVoices = c_DefaultMaxVirtualVoices; //!< Configured virtual voice cap.
		int m_RealVoiceCount = 0; //!< Currently allocated real voices.
		int m_VirtualVoiceCount = 0; //!< Currently allocated virtual voices.
	};

} // namespace RTE
