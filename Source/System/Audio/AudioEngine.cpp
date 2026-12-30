#include "AudioEngine.h"

#include "AudioChannel.h"
#include "AudioClip.h"
#include "AudioDsp.h"

#include "../../../external/sources/miniaudio-0.11.26/miniaudio.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace RTE;

namespace {

	constexpr int c_OfflineFramesPerUpdate = 800; // 1/60 s at 48 kHz
	constexpr int c_FixedSampleRate = 48000;
	constexpr int c_FixedChannels = 2;

	ma_sound_group* GetGroupForBus(AudioBus bus, ma_sound_group& sfx, ma_sound_group& ui, ma_sound_group& music) {
		switch (bus) {
			case AudioBus::SFX:
				return &sfx;
			case AudioBus::UI:
				return &ui;
			case AudioBus::Music:
				return &music;
		}
		return &sfx;
	}

} // namespace

struct AudioEngine::Impl {
	ma_engine engine{};
	ma_sound_group sfxGroup{};
	ma_sound_group uiGroup{};
	ma_sound_group musicGroup{};
	bool engineInitialized = false;
	bool sfxGroupInitialized = false;
	bool uiGroupInitialized = false;
	bool musicGroupInitialized = false;
	bool initialized = false;
	bool nullDevice = false;
	bool renderOffline = true;
	int sampleRate = c_FixedSampleRate;
	int engineChannels = c_FixedChannels;
	int listenerCount = 1;
	ma_uint64 lastEngineTimeFrames = 0;
	float lastRenderPeak = 0.0F;

	std::vector<std::unique_ptr<AudioChannel>> channels;
	AudioVoiceManager voiceManager;

	float masterVolume = 1.0F;
	bool masterMuted = false;
	float busVolume[3] = {1.0F, 1.0F, 1.0F};
	bool busMuted[3] = {false, false, false};
	float busPitch[3] = {1.0F, 1.0F, 1.0F};
	bool busPaused[3] = {false, false, false};

	bool musicMuffled = false;
	std::unique_ptr<AudioDsp> musicMuffleDsp;
	std::unique_ptr<AudioDsp> sfxCompressorDsp;
	std::unique_ptr<AudioDsp> masterLimiterDsp;

	std::vector<float> offlineScratch;

	ma_sound_group* GetGroup(AudioBus bus) { return GetGroupForBus(bus, sfxGroup, uiGroup, musicGroup); }

	bool IsGroupInitialized(AudioBus bus) const {
		switch (bus) {
			case AudioBus::SFX:
				return sfxGroupInitialized;
			case AudioBus::UI:
				return uiGroupInitialized;
			case AudioBus::Music:
				return musicGroupInitialized;
		}
		return false;
	}

	void ApplyMasterVolume() {
		if (!engineInitialized) {
			return;
		}
		ma_engine_set_volume(&engine, masterMuted ? 0.0F : masterVolume);
	}

	void ApplyBus(AudioBus bus) {
		if (!IsGroupInitialized(bus)) {
			return;
		}
		const int busIndex = AudioBusToIndex(bus);
		ma_sound_group* group = GetGroup(bus);
		ma_sound_group_set_volume(group, busMuted[busIndex] ? 0.0F : busVolume[busIndex]);
		ma_sound_group_set_pitch(group, busPitch[busIndex] > 0.0F ? busPitch[busIndex] : 0.001F);
	}
};

AudioEngine::AudioEngine() = default;

AudioEngine::~AudioEngine() {
	Shutdown();
}

bool AudioEngine::Initialize(bool useNullDevice, bool renderOffline) {
	Shutdown();

	m_Impl = std::make_unique<Impl>();
	m_Impl->nullDevice = useNullDevice;
	m_Impl->renderOffline = renderOffline;
	m_Impl->sampleRate = c_FixedSampleRate;

	m_Impl->voiceManager.Initialize(AudioVoiceManager::c_DefaultMaxRealVoices, AudioVoiceManager::c_DefaultMaxVirtualVoices);
	const int totalSlots = AudioVoiceManager::c_DefaultMaxRealVoices + AudioVoiceManager::c_DefaultMaxVirtualVoices;
	m_Impl->channels.reserve(static_cast<std::size_t>(totalSlots));
	for (int i = 0; i < totalSlots; ++i) {
		m_Impl->channels.push_back(std::make_unique<AudioChannel>());
	}

	ma_engine_config engineConfig = ma_engine_config_init();
	engineConfig.noDevice = useNullDevice ? MA_TRUE : MA_FALSE;
	// Always mix at stereo 48 kHz (both device and noDevice modes) so clips decoded at 48 kHz
	// stereo never need per-sound resampling; miniaudio's device layer resamples if needed.
	engineConfig.channels = c_FixedChannels;
	engineConfig.sampleRate = c_FixedSampleRate;
	engineConfig.listenerCount = c_MaxListeners;

	ma_result result = ma_engine_init(&engineConfig, &m_Impl->engine);
	if (result != MA_SUCCESS) {
		m_Impl.reset();
		return false;
	}
	m_Impl->engineInitialized = true;
	m_Impl->sampleRate = static_cast<int>(ma_engine_get_sample_rate(&m_Impl->engine));
	m_Impl->engineChannels = static_cast<int>(ma_engine_get_channels(&m_Impl->engine));
	m_Impl->lastEngineTimeFrames = ma_engine_get_time_in_pcm_frames(&m_Impl->engine);

	// Buses must never be spatialized: listener movement must not attenuate or pan a bus.
	result = ma_sound_group_init(&m_Impl->engine, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &m_Impl->sfxGroup);
	if (result != MA_SUCCESS) {
		Shutdown();
		return false;
	}
	m_Impl->sfxGroupInitialized = true;
	ma_sound_group_set_spatialization_enabled(&m_Impl->sfxGroup, MA_FALSE);

	result = ma_sound_group_init(&m_Impl->engine, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &m_Impl->uiGroup);
	if (result != MA_SUCCESS) {
		Shutdown();
		return false;
	}
	m_Impl->uiGroupInitialized = true;
	ma_sound_group_set_spatialization_enabled(&m_Impl->uiGroup, MA_FALSE);

	result = ma_sound_group_init(&m_Impl->engine, MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, &m_Impl->musicGroup);
	if (result != MA_SUCCESS) {
		Shutdown();
		return false;
	}
	m_Impl->musicGroupInitialized = true;
	ma_sound_group_set_spatialization_enabled(&m_Impl->musicGroup, MA_FALSE);

	m_Impl->musicMuffleDsp = std::make_unique<AudioDsp>();
	m_Impl->musicMuffleDsp->Create(AudioDsp::Type::LowPass);
	m_Impl->musicMuffleDsp->SetParameterFloat(1, 22000.0F);
	m_Impl->sfxCompressorDsp = std::make_unique<AudioDsp>();
	m_Impl->sfxCompressorDsp->Create(AudioDsp::Type::Compressor);
	m_Impl->sfxCompressorDsp->SetParameterFloat(0, -10.0F);
	m_Impl->sfxCompressorDsp->SetParameterFloat(1, 3.0F);
	m_Impl->sfxCompressorDsp->SetParameterFloat(2, 180.0F);
	m_Impl->sfxCompressorDsp->SetParameterFloat(3, 250.0F);
	m_Impl->sfxCompressorDsp->SetParameterFloat(4, 5.0F);
	m_Impl->masterLimiterDsp = std::make_unique<AudioDsp>();
	m_Impl->masterLimiterDsp->Create(AudioDsp::Type::Limiter);

	m_Impl->offlineScratch.assign(static_cast<std::size_t>(c_OfflineFramesPerUpdate * c_FixedChannels), 0.0F);

	for (int listener = 0; listener < c_MaxListeners; ++listener) {
		ma_engine_listener_set_position(&m_Impl->engine, static_cast<ma_uint32>(listener), 0.0F, 0.0F, 0.0F);
		ma_engine_listener_set_direction(&m_Impl->engine, static_cast<ma_uint32>(listener), 0.0F, 0.0F, 1.0F);
		ma_engine_listener_set_world_up(&m_Impl->engine, static_cast<ma_uint32>(listener), 0.0F, 1.0F, 0.0F);
	}
	m_Impl->listenerCount = 1;
	ma_engine_listener_set_enabled(&m_Impl->engine, 0, MA_TRUE);
	for (int listener = 1; listener < c_MaxListeners; ++listener) {
		ma_engine_listener_set_enabled(&m_Impl->engine, static_cast<ma_uint32>(listener), MA_FALSE);
	}

	m_Impl->initialized = true;
	m_Impl->ApplyMasterVolume();
	m_Impl->ApplyBus(AudioBus::SFX);
	m_Impl->ApplyBus(AudioBus::UI);
	m_Impl->ApplyBus(AudioBus::Music);
	return true;
}

void AudioEngine::Shutdown() {
	if (!m_Impl) {
		return;
	}
	if (m_Impl->channels.size() > 0) {
		for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
			if (channel) {
				channel->Uninitialize();
			}
		}
		m_Impl->channels.clear();
	}
	m_Impl->voiceManager.Reset();

	if (m_Impl->sfxGroupInitialized) {
		ma_sound_group_uninit(&m_Impl->sfxGroup);
		m_Impl->sfxGroupInitialized = false;
	}
	if (m_Impl->uiGroupInitialized) {
		ma_sound_group_uninit(&m_Impl->uiGroup);
		m_Impl->uiGroupInitialized = false;
	}
	if (m_Impl->musicGroupInitialized) {
		ma_sound_group_uninit(&m_Impl->musicGroup);
		m_Impl->musicGroupInitialized = false;
	}
	if (m_Impl->engineInitialized) {
		ma_engine_uninit(&m_Impl->engine);
		m_Impl->engineInitialized = false;
	}
	m_Impl->initialized = false;
	m_Impl->musicMuffleDsp.reset();
	m_Impl->sfxCompressorDsp.reset();
	m_Impl->masterLimiterDsp.reset();
	m_Impl->offlineScratch.clear();
	m_Impl.reset();
}

bool AudioEngine::IsInitialized() const { return m_Impl && m_Impl->initialized; }
bool AudioEngine::IsUsingNullDevice() const { return m_Impl && m_Impl->nullDevice; }
bool AudioEngine::IsOfflineRenderingEnabled() const { return m_Impl && m_Impl->renderOffline; }
int AudioEngine::GetSampleRate() const { return m_Impl ? m_Impl->sampleRate : c_FixedSampleRate; }
int AudioEngine::GetChannels() const { return m_Impl ? m_Impl->engineChannels : c_FixedChannels; }

std::vector<int> AudioEngine::Update() {
	std::vector<int> endedChannels;
	if (!m_Impl || !m_Impl->initialized) {
		return endedChannels;
	}

	m_Impl->lastRenderPeak = 0.0F;
	if (m_Impl->engineInitialized) {
		if (m_Impl->nullDevice && !m_Impl->renderOffline) {
			// Headless AudioMan mode: advance channels with deterministic 60 Hz software timing and
			// never call into miniaudio's offline renderer (the node graph busy-hangs on long runs).
			const std::uint64_t deltaFrames = static_cast<std::uint64_t>(c_OfflineFramesPerUpdate);
			m_Impl->lastEngineTimeFrames += deltaFrames;
			for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
				if (channel && channel->IsAllocated() && channel->ProcessUpdate(deltaFrames, true)) {
					endedChannels.push_back(channel->GetIndex());
				}
			}
			return endedChannels;
		}
		if (m_Impl->nullDevice) {
			ma_uint64 framesRead = 0;
			if (ma_engine_read_pcm_frames(&m_Impl->engine, m_Impl->offlineScratch.data(), c_OfflineFramesPerUpdate, &framesRead) == MA_SUCCESS) {
				const std::size_t sampleCount = static_cast<std::size_t>(framesRead) * static_cast<std::size_t>(m_Impl->engineChannels);
				float peak = 0.0F;
				for (std::size_t sampleIndex = 0; sampleIndex < sampleCount && sampleIndex < m_Impl->offlineScratch.size(); ++sampleIndex) {
					const float amplitude = std::fabs(m_Impl->offlineScratch[sampleIndex]);
					if (amplitude > peak) {
						peak = amplitude;
					}
				}
				m_Impl->lastRenderPeak = peak;
			}
		}

		// Track frames advanced since the previous update. In noDevice mode this is the block that
		// was just rendered; with a device it is the engine time advanced by the audio thread.
		const ma_uint64 currentEngineTime = ma_engine_get_time_in_pcm_frames(&m_Impl->engine);
		const std::uint64_t deltaFrames = currentEngineTime >= m_Impl->lastEngineTimeFrames ? static_cast<std::uint64_t>(currentEngineTime - m_Impl->lastEngineTimeFrames) : 0;
		m_Impl->lastEngineTimeFrames = currentEngineTime;

		for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
			if (channel && channel->IsAllocated() && channel->ProcessUpdate(deltaFrames)) {
				endedChannels.push_back(channel->GetIndex());
			}
		}
	}
	return endedChannels;
}

float AudioEngine::GetLastOfflineRenderPeak() const { return m_Impl ? m_Impl->lastRenderPeak : 0.0F; }

void AudioEngine::SetMasterVolume(float volume) {
	if (!m_Impl) {
		return;
	}
	m_Impl->masterVolume = std::clamp(volume, 0.0F, 1.0F);
	m_Impl->ApplyMasterVolume();
}

float AudioEngine::GetMasterVolume() const { return m_Impl ? m_Impl->masterVolume : 1.0F; }

void AudioEngine::SetMasterMuted(bool muted) {
	if (!m_Impl) {
		return;
	}
	m_Impl->masterMuted = muted;
	m_Impl->ApplyMasterVolume();
}

bool AudioEngine::IsMasterMuted() const { return m_Impl && m_Impl->masterMuted; }

void AudioEngine::SetBusVolume(AudioBus bus, float volume) {
	if (!m_Impl) {
		return;
	}
	const int index = AudioBusToIndex(bus);
	if (index < 0 || index >= 3) {
		return;
	}
	m_Impl->busVolume[index] = std::clamp(volume, 0.0F, 1.0F);
	m_Impl->ApplyBus(bus);
}

float AudioEngine::GetBusVolume(AudioBus bus) const {
	if (!m_Impl) {
		return 1.0F;
	}
	const int index = AudioBusToIndex(bus);
	return (index >= 0 && index < 3) ? m_Impl->busVolume[index] : 1.0F;
}

void AudioEngine::SetBusMuted(AudioBus bus, bool muted) {
	if (!m_Impl) {
		return;
	}
	const int index = AudioBusToIndex(bus);
	if (index < 0 || index >= 3) {
		return;
	}
	m_Impl->busMuted[index] = muted;
	m_Impl->ApplyBus(bus);
}

bool AudioEngine::IsBusMuted(AudioBus bus) const {
	if (!m_Impl) {
		return false;
	}
	const int index = AudioBusToIndex(bus);
	return (index >= 0 && index < 3) ? m_Impl->busMuted[index] : false;
}

void AudioEngine::SetBusPitch(AudioBus bus, float pitch) {
	if (!m_Impl) {
		return;
	}
	const int index = AudioBusToIndex(bus);
	if (index < 0 || index >= 3) {
		return;
	}
	m_Impl->busPitch[index] = pitch > 0.0F ? pitch : 0.001F;
	m_Impl->ApplyBus(bus);
}

float AudioEngine::GetBusPitch(AudioBus bus) const {
	if (!m_Impl) {
		return 1.0F;
	}
	const int index = AudioBusToIndex(bus);
	return (index >= 0 && index < 3) ? m_Impl->busPitch[index] : 1.0F;
}

void AudioEngine::SetBusPaused(AudioBus bus, bool paused) {
	if (!m_Impl) {
		return;
	}
	const int index = AudioBusToIndex(bus);
	if (index < 0 || index >= 3) {
		return;
	}
	m_Impl->busPaused[index] = paused;
	for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
		if (channel && channel->IsAllocated() && channel->GetBus() == bus) {
			channel->SetBusPaused(paused);
		}
	}
}

bool AudioEngine::IsBusPaused(AudioBus bus) const {
	if (!m_Impl) {
		return false;
	}
	const int index = AudioBusToIndex(bus);
	return (index >= 0 && index < 3) ? m_Impl->busPaused[index] : false;
}

bool AudioEngine::IsBusPlaying(AudioBus bus) const {
	if (!m_Impl) {
		return false;
	}
	for (const std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
		if (channel && channel->IsAllocated() && channel->IsReal() && channel->GetBus() == bus && !channel->IsEnded()) {
			return true;
		}
	}
	return false;
}

void AudioEngine::SetNumListeners(int numListeners) {
	if (!m_Impl || !m_Impl->engineInitialized) {
		return;
	}
	const int clamped = std::clamp(numListeners, 1, c_MaxListeners);
	m_Impl->listenerCount = clamped;
	for (int i = 0; i < c_MaxListeners; ++i) {
		ma_engine_listener_set_enabled(&m_Impl->engine, static_cast<ma_uint32>(i), i < clamped ? MA_TRUE : MA_FALSE);
	}
}

int AudioEngine::GetNumListeners() const { return m_Impl ? m_Impl->listenerCount : 1; }

void AudioEngine::SetListenerPosition(int listenerIndex, float x, float y, float z) {
	if (!m_Impl || !m_Impl->engineInitialized || listenerIndex < 0 || listenerIndex >= c_MaxListeners) {
		return;
	}
	ma_engine_listener_set_position(&m_Impl->engine, static_cast<ma_uint32>(listenerIndex), x, y, z);
}

void AudioEngine::SetListenerDirection(int listenerIndex, float x, float y, float z) {
	if (!m_Impl || !m_Impl->engineInitialized || listenerIndex < 0 || listenerIndex >= c_MaxListeners) {
		return;
	}
	ma_engine_listener_set_direction(&m_Impl->engine, static_cast<ma_uint32>(listenerIndex), x, y, z);
}

void AudioEngine::SetListenerUp(int listenerIndex, float x, float y, float z) {
	if (!m_Impl || !m_Impl->engineInitialized || listenerIndex < 0 || listenerIndex >= c_MaxListeners) {
		return;
	}
	ma_engine_listener_set_world_up(&m_Impl->engine, static_cast<ma_uint32>(listenerIndex), x, y, z);
}

AudioChannel* AudioEngine::AllocateChannel(AudioClip* clip, AudioBus bus, int priority, int loopCount, bool startPaused) {
	if (!m_Impl || !m_Impl->initialized || !clip) {
		return nullptr;
	}

	int slotIndex = -1;
	for (std::size_t i = 0; i < m_Impl->channels.size(); ++i) {
		if (m_Impl->channels[i] && !m_Impl->channels[i]->IsAllocated()) {
			slotIndex = static_cast<int>(i);
			break;
		}
	}
	if (slotIndex < 0) {
		return nullptr;
	}

	bool isReal = false;
	if (!m_Impl->voiceManager.AcquireVoice(true, &isReal)) {
		return nullptr;
	}

	const int busIndex = AudioBusToIndex(bus);
	const bool busIsPaused = (busIndex >= 0 && busIndex < 3) ? m_Impl->busPaused[busIndex] : false;
	const bool softwareTimedMode = m_Impl->nullDevice && !m_Impl->renderOffline;
	// Headless software-timed channels keep their voice kind for accounting but must not create
	// native ma_sound/ma_audio_buffer nodes: they are never rendered, and detaching them from bus
	// groups during shutdown can spin/crash in miniaudio's node graph.
	const bool createNativeSound = isReal && !softwareTimedMode;
	AudioChannel* channel = m_Impl->channels[static_cast<std::size_t>(slotIndex)].get();
	if (!channel->Initialize(&m_Impl->engine, m_Impl->GetGroup(bus), clip, bus, priority, loopCount, slotIndex, isReal, startPaused, createNativeSound)) {
		m_Impl->voiceManager.ReleaseVoice(isReal);
		return nullptr;
	}
	channel->SetSoftwareTimed(softwareTimedMode);
	channel->SetBusPaused(busIsPaused);
	return channel;
}

AudioChannel* AudioEngine::GetChannel(int channelIndex) const {
	if (!m_Impl || channelIndex < 0 || channelIndex >= static_cast<int>(m_Impl->channels.size())) {
		return nullptr;
	}
	AudioChannel* channel = m_Impl->channels[static_cast<std::size_t>(channelIndex)].get();
	return (channel && channel->IsAllocated()) ? channel : nullptr;
}

void AudioEngine::ReleaseChannel(int channelIndex) {
	if (!m_Impl || channelIndex < 0 || channelIndex >= static_cast<int>(m_Impl->channels.size())) {
		return;
	}
	AudioChannel* channel = m_Impl->channels[static_cast<std::size_t>(channelIndex)].get();
	if (!channel || !channel->IsAllocated()) {
		return;
	}
	const bool wasReal = channel->IsReal();
	channel->Uninitialize();
	m_Impl->voiceManager.ReleaseVoice(wasReal);
}

void AudioEngine::StopAll() {
	if (!m_Impl) {
		return;
	}
	for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
		if (channel && channel->IsAllocated()) {
			const bool wasReal = channel->IsReal();
			channel->Stop();
			channel->Uninitialize();
			m_Impl->voiceManager.ReleaseVoice(wasReal);
		}
	}
}

int AudioEngine::GetAllocatedChannelCount() const {
	if (!m_Impl) {
		return 0;
	}
	return m_Impl->voiceManager.GetTotalVoiceCount();
}

bool AudioEngine::GetPlayingChannelCount(int* outTotalPlaying, int* outRealPlaying) const {
	if (!m_Impl || !m_Impl->initialized) {
		if (outTotalPlaying) {
			*outTotalPlaying = 0;
		}
		if (outRealPlaying) {
			*outRealPlaying = 0;
		}
		return false;
	}
	if (outRealPlaying) {
		*outRealPlaying = m_Impl->voiceManager.GetRealVoiceCount();
	}
	if (outTotalPlaying) {
		*outTotalPlaying = m_Impl->voiceManager.GetTotalVoiceCount();
	}
	return true;
}

bool AudioEngine::GetChannelAudibility(int channelIndex, float& outAudibility) const {
	outAudibility = 0.0F;
	if (!m_Impl || channelIndex < 0 || channelIndex >= static_cast<int>(m_Impl->channels.size())) {
		return false;
	}
	AudioChannel* channel = m_Impl->channels[static_cast<std::size_t>(channelIndex)].get();
	if (!channel || !channel->IsAllocated()) {
		return false;
	}
	outAudibility = channel->GetAudibility();
	return true;
}

std::vector<AudioChannel*> AudioEngine::GetChannelsForBus(AudioBus bus) const {
	std::vector<AudioChannel*> result;
	if (!m_Impl) {
		return result;
	}
	for (const std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
		if (channel && channel->IsAllocated() && channel->GetBus() == bus) {
			result.push_back(channel.get());
		}
	}
	return result;
}

std::vector<int> AudioEngine::GetAllocatedChannelIndices() const {
	std::vector<int> result;
	if (!m_Impl) {
		return result;
	}
	for (std::size_t i = 0; i < m_Impl->channels.size(); ++i) {
		if (m_Impl->channels[i] && m_Impl->channels[i]->IsAllocated()) {
			result.push_back(static_cast<int>(i));
		}
	}
	return result;
}

void AudioEngine::SetBusLoopCount(AudioBus bus, int loopCount) {
	if (!m_Impl) {
		return;
	}
	for (std::unique_ptr<AudioChannel>& channel: m_Impl->channels) {
		if (channel && channel->IsAllocated() && channel->GetBus() == bus) {
			channel->SetLoopCount(loopCount);
		}
	}
}

AudioDsp* AudioEngine::GetMusicMuffleDsp() const { return m_Impl ? m_Impl->musicMuffleDsp.get() : nullptr; }
AudioDsp* AudioEngine::GetSfxCompressorDsp() const { return m_Impl ? m_Impl->sfxCompressorDsp.get() : nullptr; }
AudioDsp* AudioEngine::GetMasterLimiterDsp() const { return m_Impl ? m_Impl->masterLimiterDsp.get() : nullptr; }

void AudioEngine::SetMusicMuffled(bool muffled) {
	if (!m_Impl) {
		return;
	}
	m_Impl->musicMuffled = muffled;
	if (m_Impl->musicMuffleDsp) {
		m_Impl->musicMuffleDsp->SetParameterFloat(1, muffled ? 1000.0F : 22000.0F);
	}
}

bool AudioEngine::IsMusicMuffled() const { return m_Impl && m_Impl->musicMuffled; }
