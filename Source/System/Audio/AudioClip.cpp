#include "AudioClip.h"

#include "../../../external/sources/miniaudio-0.11.26/miniaudio.h"

using namespace RTE;

AudioClip::AudioClip() = default;

AudioClip::~AudioClip() {
	Unload();
}

bool AudioClip::DecodeFileToPcm(const std::string& filePath, float** outPcmData, std::uint64_t* outFrameCount, std::string* outErrorMessage) {
	ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, c_FixedChannels, c_FixedSampleRate);
	ma_uint64 frameCount = 0;
	void* decodedData = nullptr;
	ma_result result = ma_decode_file(filePath.c_str(), &decoderConfig, &frameCount, &decodedData);
	if (result != MA_SUCCESS) {
		if (outErrorMessage) {
			*outErrorMessage = std::string("Failed to decode audio file '") + filePath + "': " + ma_result_description(result) + ".";
		}
		if (decodedData) {
			ma_free(decodedData, nullptr);
		}
		return false;
	}

	if (!decodedData || frameCount == 0) {
		if (outErrorMessage) {
			*outErrorMessage = std::string("Audio file '") + filePath + "' produced no decoded audio frames.";
		}
		if (decodedData) {
			ma_free(decodedData, nullptr);
		}
		return false;
	}

	*outPcmData = static_cast<float*>(decodedData);
	*outFrameCount = frameCount;
	return true;
}

bool AudioClip::LoadFromFile(const std::string& filePath, std::string* outErrorMessage) {
	Unload();

	if (filePath.empty()) {
		if (outErrorMessage) {
			*outErrorMessage = "Audio file path is empty.";
		}
		return false;
	}

	float* decodedData = nullptr;
	std::uint64_t frameCount = 0;
	std::string decodeError;
	if (!DecodeFileToPcm(filePath, &decodedData, &frameCount, &decodeError)) {
		if (outErrorMessage) {
			*outErrorMessage = decodeError;
		}
		return false;
	}

	std::lock_guard<std::mutex> lock(m_Mutex);
	m_Path = filePath;
	m_PCMData.store(decodedData, std::memory_order_release);
	m_FrameCount.store(frameCount, std::memory_order_release);
	m_Channels = c_FixedChannels;
	m_SampleRate = c_FixedSampleRate;
	m_Loaded.store(true, std::memory_order_release);
	m_Decoded.store(true, std::memory_order_release);
	m_DecodeError.clear();
	return true;
}

bool AudioClip::LoadMetadataFromFile(const std::string& filePath, std::string* outErrorMessage) {
	Unload();

	if (filePath.empty()) {
		if (outErrorMessage) {
			*outErrorMessage = "Audio file path is empty.";
		}
		return false;
	}

	// Probe metadata using the file-based decoder backends, which can report the length without
	// decoding PCM (WAV/FLAC headers, Vorbis last-page granule, MP3 frame count). Fall back to full
	// decoding whenever probing fails or the length is unavailable so validation and error
	// behavior remain identical to the original eager path.
	ma_decoder_config decoderConfig = ma_decoder_config_init(ma_format_f32, c_FixedChannels, c_FixedSampleRate);
	ma_decoder decoder{};
	ma_result result = ma_decoder_init_file(filePath.c_str(), &decoderConfig, &decoder);
	if (result != MA_SUCCESS) {
		return LoadFromFile(filePath, outErrorMessage);
	}

	ma_uint64 frameCount = 0;
	result = ma_decoder_get_length_in_pcm_frames(&decoder, &frameCount);
	ma_decoder_uninit(&decoder);
	if (result != MA_SUCCESS || frameCount == 0) {
		return LoadFromFile(filePath, outErrorMessage);
	}

	std::lock_guard<std::mutex> lock(m_Mutex);
	m_Path = filePath;
	m_FrameCount.store(frameCount, std::memory_order_release);
	m_Channels = c_FixedChannels;
	m_SampleRate = c_FixedSampleRate;
	m_Loaded.store(true, std::memory_order_release);
	m_Decoded.store(false, std::memory_order_release);
	m_DecodeError.clear();
	return true;
}

bool AudioClip::EnsureDecoded(std::string* outErrorMessage) {
	std::lock_guard<std::mutex> lock(m_Mutex);
	if (m_Decoded.load(std::memory_order_acquire)) {
		return true;
	}
	if (!m_Loaded.load(std::memory_order_acquire)) {
		if (outErrorMessage) {
			*outErrorMessage = m_DecodeError.empty() ? "Audio clip has no loaded audio metadata." : m_DecodeError;
		}
		return false;
	}

	const std::string filePath = m_Path;
	float* decodedData = nullptr;
	std::uint64_t frameCount = 0;
	std::string decodeError;
	if (!DecodeFileToPcm(filePath, &decodedData, &frameCount, &decodeError)) {
		m_DecodeError = decodeError;
		if (outErrorMessage) {
			*outErrorMessage = decodeError;
		}
		return false;
	}

	m_PCMData.store(decodedData, std::memory_order_release);
	m_FrameCount.store(frameCount, std::memory_order_release);
	m_Decoded.store(true, std::memory_order_release);
	m_DecodeError.clear();
	return true;
}

void AudioClip::Unload() {
	std::lock_guard<std::mutex> lock(m_Mutex);
	if (float* pcmData = m_PCMData.exchange(nullptr, std::memory_order_acq_rel)) {
		ma_free(pcmData, nullptr);
	}
	m_Path.clear();
	m_FrameCount.store(0, std::memory_order_release);
	m_Channels = c_FixedChannels;
	m_SampleRate = c_FixedSampleRate;
	m_Loaded.store(false, std::memory_order_release);
	m_Decoded.store(false, std::memory_order_release);
	m_DecodeError.clear();
}

float AudioClip::GetLengthInSeconds() const {
	if (!m_Loaded.load(std::memory_order_acquire) || m_SampleRate <= 0) {
		return 0.0F;
	}
	return static_cast<float>(m_FrameCount.load(std::memory_order_acquire)) / static_cast<float>(m_SampleRate);
}

double AudioClip::GetLengthInMilliseconds() const {
	if (!m_Loaded.load(std::memory_order_acquire) || m_SampleRate <= 0) {
		return 0.0;
	}
	return (static_cast<double>(m_FrameCount.load(std::memory_order_acquire)) / static_cast<double>(m_SampleRate)) * 1000.0;
}

std::size_t AudioClip::GetMemorySizeInBytes() const {
	return static_cast<std::size_t>(m_FrameCount.load(std::memory_order_acquire)) * static_cast<std::size_t>(m_Channels) * sizeof(float);
}
