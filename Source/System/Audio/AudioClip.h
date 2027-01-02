#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace RTE {

	/// Represents an audio clip held in memory as interleaved 32-bit float stereo PCM at 48 kHz.
	/// Clips can be loaded metadata-only with LoadMetadataFromFile (duration, channel count and
	/// sample rate probed from the file without decoding PCM) and decoded on demand with
	/// EnsureDecoded, or eagerly/fully decoded with LoadFromFile. Clips are loaded by ContentFile
	/// and shared through its path cache, so a clip can be referenced by multiple SoundData entries
	/// and channels. Clip metadata and decoded PCM state are published atomically; EnsureDecoded is
	/// safe to call from multiple or background threads. Clip memory is owned by the clip.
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
		/// Loading is synchronous and always produces decoded PCM. Used by the eager path
		/// (asyncLoading == false), Lua AddSound, GUI sounds and tests.
		/// @param filePath Path to the audio file on disk.
		/// @param outErrorMessage Optional string that receives a human-readable error on failure.
		/// @return Whether decoding succeeded.
		bool LoadFromFile(const std::string& filePath, std::string* outErrorMessage = nullptr);

		/// Loads only metadata (frame count/duration, channels, sample rate) by probing the audio
		/// file without decoding its PCM. This is the lazy loading path used by preset loading
		/// (asyncLoading == true). Falls back to full LoadFromFile when the format or length cannot
		/// be probed cheaply, preserving the original validation and error behavior in that case.
		/// @param filePath Path to the audio file on disk.
		/// @param outErrorMessage Optional string that receives a human-readable error on failure.
		/// @return Whether metadata was loaded.
		bool LoadMetadataFromFile(const std::string& filePath, std::string* outErrorMessage = nullptr);

		/// Ensures decoded PCM data is available for this clip, decoding synchronously on first call
		/// if the clip was only metadata-loaded. Safe to call repeatedly and from background or
		/// multiple threads; concurrent callers wait on a single decode. Never called by metadata or
		/// length getters.
		/// @param outErrorMessage Optional string that receives a human-readable error on failure.
		/// @return Whether decoded PCM data is available.
		bool EnsureDecoded(std::string* outErrorMessage = nullptr);

		/// Unloads decoded PCM memory and resets this clip.
		void Unload();

		/// Gets whether this clip has valid metadata loaded (metadata-only or decoded).
		bool IsLoaded() const { return m_Loaded.load(std::memory_order_acquire); }

		/// Gets whether decoded PCM data is currently available for this clip.
		bool IsDecoded() const { return m_Decoded.load(std::memory_order_acquire); }

		/// Gets the path this clip was loaded from.
		const std::string& GetPath() const { return m_Path; }

		/// Gets the interleaved float PCM sample data pointer, or nullptr if not decoded yet.
		const float* GetData() const { return m_PCMData.load(std::memory_order_acquire); }

		/// Gets the number of PCM frames in this clip (available from metadata before decode).
		std::uint64_t GetFrameCount() const { return m_FrameCount.load(std::memory_order_acquire); }

		/// Gets the number of channels in the decoded data.
		int GetChannels() const { return m_Channels; }

		/// Gets the sample rate of the decoded data in Hz.
		int GetSampleRate() const { return m_SampleRate; }

		/// Gets the length of this clip in seconds. Works from metadata without decoding.
		float GetLengthInSeconds() const;

		/// Gets the length of this clip in milliseconds. Works from metadata without decoding.
		double GetLengthInMilliseconds() const;

		/// Gets the memory the decoded PCM data uses (or will use) in bytes.
		std::size_t GetMemorySizeInBytes() const;

	private:
		/// Decodes a file to interleaved f32 stereo 48 kHz PCM using miniaudio.
		/// @param filePath Path to the audio file on disk.
		/// @param outPcmData Receives the allocated PCM buffer (caller frees with ma_free).
		/// @param outFrameCount Receives the decoded frame count.
		/// @param outErrorMessage Optional string that receives a human-readable error on failure.
		/// @return Whether decoding succeeded.
		static bool DecodeFileToPcm(const std::string& filePath, float** outPcmData, std::uint64_t* outFrameCount, std::string* outErrorMessage);

		std::string m_Path; //!< Source file path.
		std::atomic<float*> m_PCMData{nullptr}; //!< Decoded interleaved f32 PCM data, allocated by miniaudio.
		std::atomic<std::uint64_t> m_FrameCount{0}; //!< Number of PCM frames.
		int m_Channels = c_FixedChannels; //!< Number of channels in m_PCMData.
		int m_SampleRate = c_FixedSampleRate; //!< Sample rate of m_PCMData in Hz.
		std::atomic<bool> m_Loaded{false}; //!< Whether valid metadata (or decoded data) is present.
		std::atomic<bool> m_Decoded{false}; //!< Whether m_PCMData contains decoded PCM data.
		std::string m_DecodeError; //!< Last decode error message, if any.
		mutable std::mutex m_Mutex; //!< Serializes loading/decoding/unloading; getters are lock-free.
	};

} // namespace RTE
