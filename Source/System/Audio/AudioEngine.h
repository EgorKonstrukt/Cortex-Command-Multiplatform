#pragma once

#include "AudioTypes.h"
#include "AudioVoiceManager.h"

#include <memory>
#include <vector>

namespace RTE {

	class AudioChannel;
	class AudioClip;
	class AudioDsp;

	/// The core miniaudio-based audio engine. Owns the miniaudio engine, the SFX/UI/Music bus
	/// groups, the master volume/mute state, the DSP parameter objects, listener state and the
	/// channel/voice pool. No GUI or gameplay headers are used here.
	class AudioEngine {

	public:
		static constexpr int c_MaxListeners = 4;

		/// Constructor. Creates an uninitialized engine.
		AudioEngine();
		/// Destructor. Shuts down if still initialized.
		~AudioEngine();

		AudioEngine(const AudioEngine& reference) = delete;
		AudioEngine& operator=(const AudioEngine& rhs) = delete;

		/// Initializes the miniaudio engine, bus groups, DSP objects, listeners, and channel pool.
		/// @param useNullDevice When true, uses miniaudio's noDevice/offline mode (no audio hardware).
		/// @param renderOffline When true (default), noDevice mode renders PCM blocks offline on Update;
		/// when false, Update advances channels with deterministic software timing, renders no PCM,
		/// and does not create native miniaudio sound/buffer nodes for channels (headless AudioMan).
		/// @return Whether initialization succeeded.
		bool Initialize(bool useNullDevice = false, bool renderOffline = true);

		/// Stops and uninitializes everything.
		void Shutdown();

		/// Gets whether the engine is initialized.
		bool IsInitialized() const;
		/// Gets whether the engine was initialized in offline/noDevice mode.
		bool IsUsingNullDevice() const;
		/// Gets whether offline PCM rendering is enabled in noDevice mode.
		bool IsOfflineRenderingEnabled() const;
		/// Gets the engine sample rate in Hz.
		int GetSampleRate() const;
		/// Gets the engine mixing channel count.
		int GetChannels() const;

		/// Advances offline rendering (noDevice mode), deterministic software-timed channel
		/// advancement (noDevice mode with offline rendering disabled), and loop counting/end
		/// detection.
		/// @return Indices of channels that newly reached their natural end.
		std::vector<int> Update();

		/// Gets the peak absolute sample value from the last offline (noDevice) render block.
		/// @return Peak amplitude in [0, 1+] from the last Update, or 0 if no offline render occurred.
		float GetLastOfflineRenderPeak() const;

		/// Sets the master volume (0.0 - 1.0).
		void SetMasterVolume(float volume);
		/// Gets the master volume.
		float GetMasterVolume() const;
		/// Sets whether all audio is muted.
		void SetMasterMuted(bool muted);
		/// Gets whether all audio is muted.
		bool IsMasterMuted() const;

		/// Sets a bus volume.
		void SetBusVolume(AudioBus bus, float volume);
		/// Gets a bus volume.
		float GetBusVolume(AudioBus bus) const;
		/// Mutes or unmutes a bus.
		void SetBusMuted(AudioBus bus, bool muted);
		/// Gets whether a bus is muted.
		bool IsBusMuted(AudioBus bus) const;
		/// Sets a bus pitch multiplier.
		void SetBusPitch(AudioBus bus, float pitch);
		/// Gets a bus pitch multiplier.
		float GetBusPitch(AudioBus bus) const;
		/// Pauses or unpauses all channels on a bus.
		void SetBusPaused(AudioBus bus, bool paused);
		/// Gets whether a bus is paused.
		bool IsBusPaused(AudioBus bus) const;
		/// Gets whether any real channel on the given bus is currently active.
		bool IsBusPlaying(AudioBus bus) const;

		/// Sets the number of active listeners (clamped to 1..c_MaxListeners).
		void SetNumListeners(int numListeners);
		/// Gets the number of active listeners.
		int GetNumListeners() const;
		/// Sets a listener's world position.
		void SetListenerPosition(int listenerIndex, float x, float y, float z);
		/// Sets a listener's forward direction.
		void SetListenerDirection(int listenerIndex, float x, float y, float z);
		/// Sets a listener's up vector.
		void SetListenerUp(int listenerIndex, float x, float y, float z);

		/// Allocates and initializes a channel for the given clip/bus using the voice manager policy.
		/// @param clip Decoded clip to play (not owned).
		/// @param bus Bus to route through.
		/// @param priority Playback priority.
		/// @param loopCount Loop count: 0 once, <0 forever, >0 repeats.
		/// @param startPaused Whether the channel should begin paused.
		/// @return The allocated channel, or nullptr if no voice/slot is available or init failed.
		AudioChannel* AllocateChannel(AudioClip* clip, AudioBus bus, int priority, int loopCount, bool startPaused = false);

		/// Gets an allocated channel by index, or nullptr if not allocated/invalid.
		AudioChannel* GetChannel(int channelIndex) const;

		/// Releases a channel back to the pool and voice manager.
		void ReleaseChannel(int channelIndex);

		/// Stops and releases all allocated channels.
		void StopAll();

		/// Gets the number of allocated channel slots.
		int GetAllocatedChannelCount() const;

		/// Gets playing channel counts (total = real + virtual, real = real-only).
		/// @param outTotalPlaying Receives total playing channels.
		/// @param outRealPlaying Receives real playing channels.
		/// @return Whether the engine is initialized and counts were filled.
		bool GetPlayingChannelCount(int* outTotalPlaying, int* outRealPlaying) const;

		/// Gets the effective channel-level audibility including channel volume/fade/mute only.
		/// Master and bus volume/mute are intentionally excluded so containers such as MusicMan do
		/// not release playback when the master or music bus is muted or at zero volume.
		/// @param channelIndex Channel index.
		/// @param outAudibility Receives the audibility.
		/// @return Whether the channel was valid and audibility was filled.
		bool GetChannelAudibility(int channelIndex, float& outAudibility) const;

		/// Gets all currently allocated channels routed to the given bus.
		std::vector<AudioChannel*> GetChannelsForBus(AudioBus bus) const;

		/// Gets all currently allocated channel indices.
		std::vector<int> GetAllocatedChannelIndices() const;

		/// Sets the loop count of every allocated channel on the given bus.
		void SetBusLoopCount(AudioBus bus, int loopCount);

		/// Gets the music muffle lowpass DSP object.
		AudioDsp* GetMusicMuffleDsp() const;
		/// Gets the SFX compressor DSP object.
		AudioDsp* GetSfxCompressorDsp() const;
		/// Gets the master limiter DSP object.
		AudioDsp* GetMasterLimiterDsp() const;
		/// Sets the music muffled state (updates the muffle DSP parameter).
		void SetMusicMuffled(bool muffled);
		/// Gets whether music is muffled.
		bool IsMusicMuffled() const;

	private:
		struct Impl; //!< Native miniaudio/core state (defined in AudioEngine.cpp).
		std::unique_ptr<Impl> m_Impl; //!< Backend implementation.
	};

} // namespace RTE
