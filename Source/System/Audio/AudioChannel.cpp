#include "AudioChannel.h"

#include "AudioClip.h"

#include "../../../external/sources/miniaudio-0.11.26/miniaudio.h"

#include <algorithm>
#include <cmath>

using namespace RTE;

namespace {

	void AudioChannelEndCallback(void* pUserData, ma_sound* /*pSound*/) {
		if (pUserData) {
			static_cast<AudioChannel*>(pUserData)->SignalEndCallback();
		}
	}

} // namespace

struct AudioChannel::Impl {
	ma_audio_buffer buffer{};
	ma_sound sound{};
	ma_engine* pEngine = nullptr;
	ma_sound_group* pGroup = nullptr;
	AudioClip* pClip = nullptr;

	bool bufferInitialized = false;
	bool soundInitialized = false;
	bool wantsPlay = false;
	bool started = false;
	bool everStarted = false;
	bool paused = false;
	bool reachedEnd = false;
	bool loopingInfinite = false;
	int loopsRemaining = 0;
	int loopCount = 0;

	// Virtual voice state (no native sound is created for virtual channels).
	double virtualSourceFramesPlayed = 0.0;
	float virtualFadeCurrent = 1.0F;
	float virtualFadeStart = 1.0F;
	float virtualFadeEnd = 1.0F;
	std::uint64_t virtualFadeDurationFrames = 0;
	std::uint64_t virtualFadeElapsedFrames = 0;
};

AudioChannel::AudioChannel() = default;

AudioChannel::~AudioChannel() {
	Uninitialize();
}

bool AudioChannel::Initialize(void* engine, void* group, AudioClip* clip, AudioBus bus, int priority, int loopCount, int index, bool real, bool startPaused, bool createNativeSound) {
	Uninitialize();

	if (!clip || !clip->IsLoaded()) {
		return false;
	}
	// Clips may be metadata-only until playback; ensure PCM is decoded before creating native
	// buffers or software-timed voices so no undecoded clip is ever played.
	if (!clip->IsDecoded() && !clip->EnsureDecoded()) {
		return false;
	}
	if (clip->GetFrameCount() == 0 || clip->GetData() == nullptr) {
		return false;
	}

	m_Impl = std::make_unique<Impl>();
	m_Impl->pEngine = static_cast<ma_engine*>(engine);
	m_Impl->pGroup = static_cast<ma_sound_group*>(group);
	m_Impl->pClip = clip;
	m_Impl->loopCount = loopCount;
	m_Impl->paused = startPaused;
	m_InitialStartPaused = startPaused;

	m_Bus = bus;
	m_Priority = priority;
	m_LoopCount = loopCount;
	m_Index = index;
	m_Volume = 1.0F;
	m_Pitch = 1.0F;
	m_Pan = 0.0F;
	m_MinDistance = 0.0F;
	m_MaxDistance = 10000.0F;
	m_3DLevel = 1.0F;
	m_LowpassFrequency = 22000.0F;
	m_Spatialized = false;
	m_Muted = false;
	m_Paused = startPaused;
	m_BusPaused = false;
	m_ReachedEnd = false;
	m_EndReported = false;
	m_EndCallbackFired.store(false);
	m_UserData = nullptr;

	if (real && createNativeSound) {
		if (!m_Impl->pEngine) {
			m_Impl.reset();
			return false;
		}

		ma_audio_buffer_config bufferConfig = ma_audio_buffer_config_init(
		    ma_format_f32,
		    static_cast<ma_uint32>(clip->GetChannels()),
		    clip->GetFrameCount(),
		    clip->GetData(),
		    nullptr);
		bufferConfig.sampleRate = static_cast<ma_uint32>(clip->GetSampleRate() > 0 ? clip->GetSampleRate() : AudioClip::c_FixedSampleRate);
		ma_result result = ma_audio_buffer_init(&bufferConfig, &m_Impl->buffer);
		if (result != MA_SUCCESS) {
			m_Impl.reset();
			return false;
		}
		m_Impl->bufferInitialized = true;

		result = ma_sound_init_from_data_source(
		    m_Impl->pEngine,
		    reinterpret_cast<ma_data_source*>(&m_Impl->buffer),
		    MA_SOUND_FLAG_NO_SPATIALIZATION,
		    m_Impl->pGroup,
		    &m_Impl->sound);
		if (result != MA_SUCCESS) {
			ma_audio_buffer_uninit(&m_Impl->buffer);
			m_Impl.reset();
			return false;
		}
		m_Impl->soundInitialized = true;

		ma_sound_set_end_callback(&m_Impl->sound, AudioChannelEndCallback, this);
		ma_sound_set_volume(&m_Impl->sound, m_Volume);
		ma_sound_set_pitch(&m_Impl->sound, m_Pitch);
		ma_sound_set_pan(&m_Impl->sound, m_Pan);
		ma_sound_set_looping(&m_Impl->sound, loopCount < 0 ? MA_TRUE : MA_FALSE);
		if (loopCount > 0) {
			m_Impl->loopsRemaining = loopCount;
		}
		m_Impl->loopingInfinite = loopCount < 0;
	} else {
		// Virtual voices and software-timed real channels (headless no-render mode) never create a
		// native ma_audio_buffer/ma_sound, so they do not attach any node to the bus group.
		m_Impl->loopingInfinite = loopCount < 0;
		if (loopCount > 0) {
			m_Impl->loopsRemaining = loopCount;
		}
	}

	m_Real = real;
	m_SoftwareTimed = false;
	m_Allocated = true;
	return true;
}

void AudioChannel::Uninitialize() {
	if (m_Impl) {
		if (m_Impl->soundInitialized) {
			ma_sound_stop(&m_Impl->sound);
			ma_sound_uninit(&m_Impl->sound);
			m_Impl->soundInitialized = false;
		}
		if (m_Impl->bufferInitialized) {
			ma_audio_buffer_uninit(&m_Impl->buffer);
			m_Impl->bufferInitialized = false;
		}
		m_Impl.reset();
	}
	m_Allocated = false;
	m_Real = false;
	m_SoftwareTimed = false;
	m_Paused = false;
	m_BusPaused = false;
	m_ReachedEnd = false;
	m_EndReported = false;
	m_UserData = nullptr;
	m_EndCallbackFired.store(false);
	m_Index = -1;
}

void AudioChannel::SignalEndCallback() {
	m_EndCallbackFired.store(true, std::memory_order_release);
}

bool AudioChannel::IsAllocated() const { return m_Allocated && m_Impl != nullptr; }
bool AudioChannel::IsReal() const { return m_Allocated && m_Real; }
bool AudioChannel::IsEnded() const { return m_ReachedEnd; }

void AudioChannel::SetSoftwareTimed(bool softwareTimed) {
	m_SoftwareTimed = softwareTimed;
}

bool AudioChannel::IsPlaying() const {
	if (!IsAllocated() || m_ReachedEnd || !m_Impl) {
		return false;
	}
	if (!m_Real) {
		return m_Impl->everStarted && m_Impl->wantsPlay && !m_Impl->paused;
	}
	if (m_SoftwareTimed) {
		return m_Impl->everStarted && m_Impl->wantsPlay && !m_Impl->paused && m_Impl->started;
	}
	if (!m_Impl->soundInitialized) {
		return false;
	}
	return m_Impl->started && m_Impl->wantsPlay && !m_Impl->paused;
}

AudioClip* AudioChannel::GetClip() const { return m_Impl ? m_Impl->pClip : nullptr; }

bool AudioChannel::Start() {
	if (!IsAllocated() || !m_Impl) {
		return false;
	}
	m_Impl->wantsPlay = true;
	m_Impl->everStarted = true;
	if (m_ReachedEnd || m_Impl->reachedEnd) {
		return true;
	}
	if (m_SoftwareTimed) {
		// Software-timed channels do not touch miniaudio's transport or render graph.
		m_Impl->started = !m_Impl->paused;
		return true;
	}
	if (!m_Real || !m_Impl->soundInitialized) {
		return true;
	}
	if (m_Impl->paused) {
		return true;
	}
	if (ma_sound_at_end(&m_Impl->sound)) {
		return true;
	}
	ma_result result = ma_sound_start(&m_Impl->sound);
	if (result != MA_SUCCESS) {
		return false;
	}
	m_Impl->started = true;
	return true;
}

void AudioChannel::Stop() {
	if (!m_Impl) {
		return;
	}
	m_Impl->wantsPlay = false;
	if (m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_stop(&m_Impl->sound);
	}
	m_Impl->started = false;
}

void AudioChannel::SetPaused(bool paused) {
	m_Paused = paused;
	UpdatePaused();
}

void AudioChannel::SetBusPaused(bool paused) {
	m_BusPaused = paused;
	UpdatePaused();
}

void AudioChannel::UpdatePaused() {
	if (!m_Impl) {
		return;
	}
	const bool effectivePaused = m_Paused || m_BusPaused;
	const bool wasPaused = m_Impl->paused;
	m_Impl->paused = effectivePaused;
	if (m_SoftwareTimed) {
		m_Impl->started = !effectivePaused && m_Impl->wantsPlay && !m_ReachedEnd && !m_Impl->reachedEnd;
		return;
	}
	if (!m_Real || !m_Impl->soundInitialized) {
		return;
	}
	if (effectivePaused) {
		if (m_Impl->started && !ma_sound_at_end(&m_Impl->sound)) {
			ma_sound_stop(&m_Impl->sound);
		}
	} else if (wasPaused && m_Impl->wantsPlay && !m_ReachedEnd && !m_Impl->reachedEnd && !ma_sound_at_end(&m_Impl->sound)) {
		if (ma_sound_start(&m_Impl->sound) == MA_SUCCESS) {
			m_Impl->started = true;
		}
	}
}

void AudioChannel::SetVolume(float volume) {
	m_Volume = volume;
	if (m_Impl && m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_volume(&m_Impl->sound, m_Muted ? 0.0F : m_Volume);
	}
}

void AudioChannel::SetMuted(bool muted) {
	m_Muted = muted;
	if (m_Impl && m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_volume(&m_Impl->sound, m_Muted ? 0.0F : m_Volume);
	}
}

float AudioChannel::GetAudibility() const {
	if (!IsAllocated() || m_ReachedEnd) {
		return 0.0F;
	}
	if (m_Muted) {
		return 0.0F;
	}
	if (!m_Impl) {
		return 0.0F;
	}
	if (!m_Real || m_SoftwareTimed || !m_Impl->soundInitialized) {
		// Virtual voices, software-timed real channels, and channels without a native sound are not
		// mixed, but report their intended gain so containers that rely on audibility (e.g. MusicMan)
		// do not release still-active playback prematurely.
		return m_Volume * std::max(0.0F, m_Impl->virtualFadeCurrent);
	}
	float fadeVolume = ma_sound_get_current_fade_volume(&m_Impl->sound);
	if (fadeVolume < 0.0F) {
		fadeVolume = 0.0F;
	}
	return m_Volume * fadeVolume;
}

void AudioChannel::SetPitch(float pitch) {
	m_Pitch = pitch;
	if (m_Impl && m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_pitch(&m_Impl->sound, m_Pitch > 0.0F ? m_Pitch : 0.001F);
	}
}

void AudioChannel::SetPan(float pan) {
	m_Pan = std::clamp(pan, -1.0F, 1.0F);
	if (m_Impl && m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_pan(&m_Impl->sound, m_Pan);
	}
}

void AudioChannel::SetLoopCount(int loopCount) {
	m_LoopCount = loopCount;
	if (!m_Impl) {
		return;
	}
	const bool loopCountChanged = m_Impl->loopCount != loopCount;
	m_Impl->loopCount = loopCount;
	m_Impl->loopsRemaining = loopCount > 0 ? loopCount : 0;
	m_Impl->loopingInfinite = loopCount < 0;
	if (loopCountChanged) {
		// Software-timed channels accumulate frames across passes; reset so switching from an
		// infinite loop to a finite count does not immediately hit the accumulated end threshold.
		m_Impl->virtualSourceFramesPlayed = 0.0;
	}
	m_EndCallbackFired.store(false);
	if (m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_looping(&m_Impl->sound, loopCount < 0 ? MA_TRUE : MA_FALSE);
	}
}

void AudioChannel::SetPosition(float x, float y, float z) {
	m_PositionX = x;
	m_PositionY = y;
	m_PositionZ = z;
}

void AudioChannel::GetPosition(float& x, float& y, float& z) const {
	x = m_PositionX;
	y = m_PositionY;
	z = m_PositionZ;
}

void AudioChannel::SetMinMaxDistance(float minDistance, float maxDistance) {
	m_MinDistance = minDistance;
	m_MaxDistance = maxDistance;
}

void AudioChannel::Set3DLevel(float level) {
	m_3DLevel = std::clamp(level, 0.0F, 1.0F);
}

void AudioChannel::FadeIn(int fadeInTimeMs) {
	if (!m_Impl) {
		return;
	}
	const ma_uint64 fadeLength = static_cast<ma_uint64>(std::max(0, fadeInTimeMs));
	// Track virtual fade state for all channels; software-timed and virtual channels use it directly,
	// while device-mode real channels also drive miniaudio's fader.
	m_Impl->virtualFadeStart = 0.0F;
	m_Impl->virtualFadeEnd = 1.0F;
	m_Impl->virtualFadeDurationFrames = fadeLength * static_cast<ma_uint64>(AudioClip::c_FixedSampleRate) / 1000;
	m_Impl->virtualFadeElapsedFrames = 0;
	m_Impl->virtualFadeCurrent = m_Impl->virtualFadeDurationFrames == 0 ? m_Impl->virtualFadeEnd : m_Impl->virtualFadeStart;
	if (m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_fade_in_milliseconds(&m_Impl->sound, 0.0F, 1.0F, fadeLength);
	}
}

void AudioChannel::FadeOut(int fadeOutTimeMs) {
	if (!m_Impl) {
		return;
	}
	const ma_uint64 fadeLength = static_cast<ma_uint64>(std::max(0, fadeOutTimeMs));
	m_Impl->virtualFadeStart = m_Impl->virtualFadeCurrent;
	m_Impl->virtualFadeEnd = 0.0F;
	m_Impl->virtualFadeDurationFrames = fadeLength * static_cast<ma_uint64>(AudioClip::c_FixedSampleRate) / 1000;
	m_Impl->virtualFadeElapsedFrames = 0;
	if (m_Impl->virtualFadeDurationFrames == 0) {
		m_Impl->virtualFadeCurrent = m_Impl->virtualFadeEnd;
	}
	if (m_Real && !m_SoftwareTimed && m_Impl->soundInitialized) {
		ma_sound_set_fade_in_milliseconds(&m_Impl->sound, 1.0F, 0.0F, fadeLength);
	}
}

bool AudioChannel::ProcessUpdate(std::uint64_t deltaFrames, bool forceSoftware) {
	if (!IsAllocated() || !m_Impl) {
		return false;
	}
	if (m_ReachedEnd || m_EndReported) {
		return false;
	}

	if (!m_Real || m_SoftwareTimed || forceSoftware) {
		if (!m_Impl->pClip) {
			m_ReachedEnd = true;
			m_EndReported = true;
			m_Impl->reachedEnd = true;
			m_Impl->started = false;
			return true;
		}
		if (m_Impl->everStarted && !m_Impl->wantsPlay) {
			// Stopped or detached voice: retire it so the slot and voice are released.
			m_ReachedEnd = true;
			m_EndReported = true;
			m_Impl->reachedEnd = true;
			m_Impl->started = false;
			return true;
		}
		if (m_Impl->paused || !m_Impl->wantsPlay) {
			return false;
		}

		if (m_Impl->virtualFadeElapsedFrames < m_Impl->virtualFadeDurationFrames) {
			m_Impl->virtualFadeElapsedFrames += deltaFrames;
			if (m_Impl->virtualFadeElapsedFrames >= m_Impl->virtualFadeDurationFrames) {
				m_Impl->virtualFadeElapsedFrames = m_Impl->virtualFadeDurationFrames;
				m_Impl->virtualFadeCurrent = m_Impl->virtualFadeEnd;
			} else {
				const float fadeProgress = static_cast<float>(m_Impl->virtualFadeElapsedFrames) / static_cast<float>(m_Impl->virtualFadeDurationFrames);
				m_Impl->virtualFadeCurrent = m_Impl->virtualFadeStart + (m_Impl->virtualFadeEnd - m_Impl->virtualFadeStart) * fadeProgress;
			}
		} else {
			m_Impl->virtualFadeCurrent = m_Impl->virtualFadeEnd;
		}

		if (m_Impl->loopingInfinite) {
			return false;
		}
		// loopCount 0 plays once; loopCount N>0 plays N+1 passes (matching the real voice behavior).
		const double loopMultiplier = m_Impl->loopCount >= 0 ? static_cast<double>(m_Impl->loopCount) + 1.0 : 1.0;
		const double totalSourceFrames = static_cast<double>(m_Impl->pClip->GetFrameCount()) * loopMultiplier;
		const double pitch = m_Pitch > 0.0F ? static_cast<double>(m_Pitch) : 0.001;
		m_Impl->virtualSourceFramesPlayed += static_cast<double>(deltaFrames) * pitch;
		if (totalSourceFrames <= 0.0 || m_Impl->virtualSourceFramesPlayed >= totalSourceFrames) {
			m_ReachedEnd = true;
			m_EndReported = true;
			m_Impl->reachedEnd = true;
			m_Impl->started = false;
			return true;
		}
		return false;
	}

	if (!m_Impl->soundInitialized) {
		return false;
	}

	// Check the natural end before pausing so a sound that reached its end while paused is handled.
	const bool callbackFired = m_EndCallbackFired.exchange(false, std::memory_order_acq_rel);
	const bool atEnd = callbackFired || ma_sound_at_end(&m_Impl->sound);
	if (!atEnd) {
		return false;
	}

	if (m_Impl->loopCount < 0) {
		// Infinite loops are handled by the data source looping flag; recover if we somehow see end.
		if (!ma_sound_is_looping(&m_Impl->sound)) {
			ma_sound_set_looping(&m_Impl->sound, MA_TRUE);
			m_EndCallbackFired.store(false);
			if (m_Impl->wantsPlay && !m_Impl->paused) {
				ma_sound_start(&m_Impl->sound);
			}
		}
		return false;
	}

	if (m_Impl->loopsRemaining > 0) {
		m_Impl->loopsRemaining--;
		m_EndCallbackFired.store(false);
		ma_sound_seek_to_pcm_frame(&m_Impl->sound, 0);
		if (m_Impl->wantsPlay && !m_Impl->paused) {
			ma_sound_start(&m_Impl->sound);
			m_Impl->started = true;
		}
		return false;
	}

	m_ReachedEnd = true;
	m_EndReported = true;
	m_Impl->reachedEnd = true;
	m_Impl->started = false;
	return true;
}
