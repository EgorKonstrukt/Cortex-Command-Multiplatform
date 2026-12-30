#include "AudioClip.h"

#include "../../../external/sources/miniaudio-0.11.26/miniaudio.h"

using namespace RTE;

AudioClip::AudioClip() = default;

AudioClip::~AudioClip() {
	Unload();
}

bool AudioClip::LoadFromFile(const std::string& filePath, std::string* outErrorMessage) {
	Unload();

	if (filePath.empty()) {
		if (outErrorMessage) {
			*outErrorMessage = "Audio file path is empty.";
		}
		return false;
	}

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

	m_Path = filePath;
	m_PCMData = static_cast<float*>(decodedData);
	m_FrameCount = frameCount;
	m_Channels = decoderConfig.channels > 0 ? static_cast<int>(decoderConfig.channels) : c_FixedChannels;
	m_SampleRate = decoderConfig.sampleRate > 0 ? static_cast<int>(decoderConfig.sampleRate) : c_FixedSampleRate;
	m_Loaded = true;
	return true;
}

void AudioClip::Unload() {
	if (m_PCMData) {
		ma_free(m_PCMData, nullptr);
		m_PCMData = nullptr;
	}
	m_Path.clear();
	m_FrameCount = 0;
	m_Channels = c_FixedChannels;
	m_SampleRate = c_FixedSampleRate;
	m_Loaded = false;
}

float AudioClip::GetLengthInSeconds() const {
	if (!m_Loaded || m_SampleRate <= 0) {
		return 0.0F;
	}
	return static_cast<float>(m_FrameCount) / static_cast<float>(m_SampleRate);
}

double AudioClip::GetLengthInMilliseconds() const {
	if (!m_Loaded || m_SampleRate <= 0) {
		return 0.0;
	}
	return (static_cast<double>(m_FrameCount) / static_cast<double>(m_SampleRate)) * 1000.0;
}

std::size_t AudioClip::GetMemorySizeInBytes() const {
	return static_cast<std::size_t>(m_FrameCount) * static_cast<std::size_t>(m_Channels) * sizeof(float);
}
