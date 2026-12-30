#pragma once

#include "AudioTypes.h"

#include <atomic>
#include <cstdint>
#include <memory>

namespace RTE {

	class AudioClip;

	/// A single playable voice/channel handle backed by miniaudio. One AudioChannel instance is
	/// owned by the AudioEngine channel pool and reused across plays. All miniaudio types are hidden
	/// behind a private Impl so this header stays lightweight and free of native audio headers.
	class AudioChannel {

	public:
		/// Constructor. Creates an unallocated channel.
		AudioChannel();
		/// Destructor. Uninitializes if still allocated.
		~AudioChannel();

		AudioChannel(const AudioChannel& reference) = delete;
		AudioChannel& operator=(const AudioChannel& rhs) = delete;

		/// Initializes this channel for playback of the given clip on the given bus.
		/// @param engine Opaque pointer to the backend ma_engine.
		/// @param group Opaque pointer to the bus ma_sound_group (may be null).
		/// @param clip Decoded clip to play. Not owned.
		/// @param bus Logical bus this channel is routed through.
		/// @param priority Playback priority (lower value = higher priority).
		/// @param loopCount Loop count: 0 plays once, < 0 loops forever, > 0 repeats that many times.
		/// @param index Unique channel index within the engine pool.
		/// @param real Whether this is a real voice kind (false = virtual voice). In software-timed
		/// headless mode this only drives voice-manager accounting; no native sound is created.
		/// @param startPaused Whether playback should start paused.
		/// @param createNativeSound When true (default) and real, creates the native ma_audio_buffer and
		/// ma_sound attached to the bus group. When false, no native node is created and the channel
		/// is driven purely by software timing/state (headless software-timed mode).
		/// @return Whether initialization succeeded.
		bool Initialize(void* engine, void* group, AudioClip* clip, AudioBus bus, int priority, int loopCount, int index, bool real, bool startPaused = false, bool createNativeSound = true);

		/// Stops and releases all native resources for this channel.
		void Uninitialize();

		/// Called from miniaudio's audio thread when the sound reaches its end. Only sets an atomic flag.
		void SignalEndCallback();

		/// Gets whether this channel is currently allocated in the pool.
		bool IsAllocated() const;
		/// Gets whether this channel owns a real voice.
		bool IsReal() const;
		/// Enables or disables software-timed progression for a real channel (headless no-render mode).
		/// @param softwareTimed Whether to advance playback without miniaudio transport control.
		void SetSoftwareTimed(bool softwareTimed);
		/// Gets whether this channel uses software-timed progression.
		bool IsSoftwareTimed() const { return m_SoftwareTimed; }
		/// Gets whether this channel has reached its end and was reported as ended.
		bool IsEnded() const;
		/// Gets whether this channel is conceptually playing (started and not ended).
		bool IsPlaying() const;
		/// Gets whether this channel is effectively paused (channel pause or bus pause).
		bool IsPaused() const { return m_Paused || m_BusPaused; }
		/// Gets whether this channel is paused by its bus.
		bool IsBusPaused() const { return m_BusPaused; }
		/// Gets the unique channel index within the engine pool.
		int GetIndex() const { return m_Index; }
		/// Gets the bus this channel routes through.
		AudioBus GetBus() const { return m_Bus; }
		/// Gets the playback priority.
		int GetPriority() const { return m_Priority; }
		/// Sets the playback priority.
		void SetPriority(int priority) { m_Priority = priority; }
		/// Gets the clip this channel is playing.
		AudioClip* GetClip() const;

		/// Sets opaque owner data (used by AudioMan to associate a SoundContainer).
		void SetUserData(void* userData) { m_UserData = userData; }
		/// Gets opaque owner data.
		void* GetUserData() const { return m_UserData; }

		/// Requests playback to start (honors paused state).
		/// @return Whether the request succeeded.
		bool Start();
		/// Stops playback immediately.
		void Stop();
		/// Pauses or resumes playback (channel-level pause, independent of bus pause).
		/// @param paused Whether to pause or resume.
		void SetPaused(bool paused);
		/// Pauses or resumes playback due to the owning bus pause state.
		/// @param paused Whether the bus is paused.
		void SetBusPaused(bool paused);

		/// Sets the channel base volume.
		void SetVolume(float volume);
		/// Gets the channel base volume.
		float GetVolume() const { return m_Volume; }
		/// Mutes or unmutes this channel.
		void SetMuted(bool muted);
		/// Gets whether this channel is muted.
		bool IsMuted() const { return m_Muted; }
		/// Gets the current effective audibility (volume * fade, 0 if silent/ended).
		float GetAudibility() const;

		/// Sets the playback pitch multiplier.
		void SetPitch(float pitch);
		/// Gets the playback pitch multiplier.
		float GetPitch() const { return m_Pitch; }
		/// Sets the stereo pan in [-1, 1].
		void SetPan(float pan);
		/// Gets the stereo pan.
		float GetPan() const { return m_Pan; }
		/// Sets the loop count (0 = once, < 0 = forever, > 0 = repeats).
		void SetLoopCount(int loopCount);
		/// Gets the loop count.
		int GetLoopCount() const { return m_LoopCount; }

		/// Marks this channel as positional/spatialized (AudioMan performs manual 3D handling).
		void SetSpatialized(bool spatialized) { m_Spatialized = spatialized; }
		/// Gets whether this channel is positional/spatialized.
		bool IsSpatialized() const { return m_Spatialized; }
		/// Sets the logical channel position used by AudioMan's manual 3D calculations.
		void SetPosition(float x, float y, float z);
		/// Gets the logical channel position.
		void GetPosition(float& x, float& y, float& z) const;
		/// Sets the minimum/maximum 3D attenuation distances.
		void SetMinMaxDistance(float minDistance, float maxDistance);
		/// Gets the minimum 3D attenuation distance.
		float GetMinDistance() const { return m_MinDistance; }
		/// Gets the maximum 3D attenuation distance.
		float GetMaxDistance() const { return m_MaxDistance; }
		/// Sets the 3D panning level/strength in [0, 1].
		void Set3DLevel(float level);
		/// Gets the 3D panning level/strength.
		float Get3DLevel() const { return m_3DLevel; }
		/// Sets the per-channel distance lowpass frequency (stored for parity/introspection).
		void SetLowpassFrequency(float frequencyHz) { m_LowpassFrequency = frequencyHz; }
		/// Gets the per-channel distance lowpass frequency.
		float GetLowpassFrequency() const { return m_LowpassFrequency; }

		/// Starts a sample-accurate fade-in from 0 to 1 over the given time.
		void FadeIn(int fadeInTimeMs);
		/// Starts a sample-accurate fade-out from the current volume to 0 over the given time.
		void FadeOut(int fadeOutTimeMs);

		/// Advances fade/loop state and detects natural end (including virtual voice and
		/// software-timed real channel timekeeping).
		/// Called by AudioEngine::Update on the main thread. Does not release native resources.
		/// @param deltaFrames Engine frames advanced since the previous update.
		/// @param forceSoftware When true, advances using software timing even for real channels.
		/// @return Whether this channel newly reached its final end.
		bool ProcessUpdate(std::uint64_t deltaFrames = 0, bool forceSoftware = false);

	private:
		/// Applies the combined channel/bus paused state to the native sound (or virtual voice).
		void UpdatePaused();

		struct Impl; //!< Native miniaudio state (defined in AudioChannel.cpp).
		std::unique_ptr<Impl> m_Impl; //!< Native state; null when unallocated.

		std::atomic<bool> m_EndCallbackFired{false}; //!< Set from the audio thread; never touches Impl.

		AudioBus m_Bus = AudioBus::SFX; //!< Routed bus.
		int m_Priority = 128; //!< Playback priority.
		int m_LoopCount = 0; //!< Requested loop count.
		int m_Index = -1; //!< Pool index.
		void* m_UserData = nullptr; //!< Owner data.
		float m_Volume = 1.0F; //!< Base volume.
		float m_Pitch = 1.0F; //!< Pitch multiplier.
		float m_Pan = 0.0F; //!< Stereo pan.
		float m_MinDistance = 0.0F; //!< Minimum attenuation distance.
		float m_MaxDistance = 10000.0F; //!< Maximum attenuation distance.
		float m_3DLevel = 1.0F; //!< 3D panning level.
		float m_LowpassFrequency = 22000.0F; //!< Distance lowpass frequency.
		float m_PositionX = 0.0F; //!< Logical x position.
		float m_PositionY = 0.0F; //!< Logical y position.
		float m_PositionZ = 0.0F; //!< Logical z position.
		bool m_Allocated = false; //!< Whether this channel is in use.
		bool m_Real = false; //!< Whether this channel owns a real (audible) voice.
		bool m_SoftwareTimed = false; //!< Whether this channel advances via software timing instead of miniaudio.
		bool m_Paused = false; //!< Whether playback is paused at channel/sound-container level.
		bool m_BusPaused = false; //!< Whether playback is paused by the owning bus.
		bool m_InitialStartPaused = false; //!< Whether initialized paused.
		bool m_ReachedEnd = false; //!< Whether the natural end was reported.
		bool m_Spatialized = false; //!< Whether positional effects apply.
		bool m_Muted = false; //!< Whether muted.
		bool m_EndReported = false; //!< Internal guard against duplicated end reports.
	};

} // namespace RTE
