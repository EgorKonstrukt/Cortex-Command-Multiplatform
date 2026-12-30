#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace RTE {

	/// Represents a fully decoded audio clip held in memory as interleaved 32-bit float stereo PCM
	/// at 48 kHz. Clips are loaded by ContentFile and shared through its path cache, so a clip can
	/// be referenced by multiple SoundData entries and channels. Clip memory is owned by the clip.
	class AudioClip {

	public:
		static constexpr int c_FixedChannels = 2; //!< Decoded channel count (stereo).
		static constexpr int c_FixedSampleRate = 48000; //!< Decoded sample rate in Hz.

		/// Constructor. Creates an empty, unloaded clip.
		AudioClip();
		/// Destructor. Releases decoded PCM memory.
		~AudioClip();

		// Clips are referenced by pointer from shared caches and channels.
		AudioClip(const AudioClip& reference) = delete;
		AudioClip& operator=(const AudioClip& rhs) = delete;

		/// Loads and fully decodes an audio file (WAV, FLAC, OGG/Vorbis, MP3) into memory.
		/// Loading is synchronous in the first-pass backend (the async flag on ContentFile is
		/// accepted but ignored; see the completion report).
		/// @param filePath Path to the audio file on disk.
		/// @param outErrorMessage Optional string that receives a human-readable error on failure.
		/// @return Whether decoding succeeded.
		bool LoadFromFile(const std::string& filePath, std::string* outErrorMessage = nullptr);

		/// Unloads decoded PCM memory and resets this clip.
		void Unload();

		/// Gets whether this clip has decoded audio data.
		bool IsLoaded() const { return m_Loaded; }

		/// Gets the path this clip was loaded from.
		const std::string& GetPath() const { return m_Path; }

		/// Gets the interleaved float PCM sample data pointer.
		const float* GetData() const { return m_PCMData; }

		/// Gets the number of PCM frames in this clip.
		std::uint64_t GetFrameCount() const { return m_FrameCount; }

		/// Gets the number of channels in the decoded data.
		int GetChannels() const { return m_Channels; }

		/// Gets the sample rate of the decoded data in Hz.
		int GetSampleRate() const { return m_SampleRate; }

		/// Gets the length of this clip in seconds.
		float GetLengthInSeconds() const;

		/// Gets the length of this clip in milliseconds.
		double GetLengthInMilliseconds() const;

		/// Gets the memory used by the decoded PCM data in bytes.
		std::size_t GetMemorySizeInBytes() const;

	private:
		std::string m_Path; //!< Source file path.
		float* m_PCMData = nullptr; //!< Decoded interleaved f32 PCM data, allocated by miniaudio.
		std::uint64_t m_FrameCount = 0; //!< Number of PCM frames.
		int m_Channels = c_FixedChannels; //!< Number of channels in m_PCMData.
		int m_SampleRate = c_FixedSampleRate; //!< Sample rate of m_PCMData in Hz.
		bool m_Loaded = false; //!< Whether valid decoded data is present.
	};

} // namespace RTE
