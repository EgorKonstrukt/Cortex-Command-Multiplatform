#include "AudioMan.h"

#include "CameraMan.h"
#include "Constants.h"
#include "ConsoleMan.h"
#include "FrameMan.h"
#include "SceneMan.h"
#include "ActivityMan.h"
#include "SoundContainer.h"
#include "WindowMan.h"
#include "SoundSet.h"
#include "System.h"
#include "Profiler.h"

#include "Audio/AudioChannel.h"
#include "Audio/AudioClip.h"
#include "Audio/AudioDsp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

using namespace RTE;

AudioMan::AudioMan() {
	Clear();
}

AudioMan::~AudioMan() {
	Destroy();
}

void AudioMan::Clear() {
	m_AudioEnabled = false;
	m_CurrentActivityHumanPlayerPositions.clear();
	m_SoundChannelMinimumAudibleDistances.clear();
	m_SoundChannelLowpassEQs.clear();

	m_MuteMaster = false;
	m_MuteMusic = false;
	m_MuteSounds = false;
	m_MuteAudioOnFocusLoss = false;
	m_MasterVolume = 0.5F;
	m_MusicVolume = 1.0F;
	m_SoundsVolume = 1.0F;
	m_GlobalPitch = 1.0F;

	m_SoundPanningEffectStrength = 0.5F;

	//////////////////////////////////////////////////
	// TODO These need to be removed when our soundscape is sorted out. They're only here temporarily to allow for easier tweaking by pawnis.
	m_ListenerZOffset = 400;
	m_MinimumDistanceForPanning = 30.0F;
	//////////////////////////////////////////////////

	m_MusicMuffled = false;

	m_IsInMultiplayerMode = false;
	for (int i = 0; i < c_MaxClients; i++) {
		m_SoundEvents[i].clear();
	}
}

bool AudioMan::Initialize() {
	m_AudioEngine = std::make_unique<AudioEngine>();
	const bool headless = System::IsInHeadlessMode();
	// Headless uses noDevice without offline PCM rendering: channels advance with deterministic
	// software timing (miniaudio's node-graph offline render can busy-hang on long runs).
	if (!m_AudioEngine->Initialize(headless, !headless)) {
		m_AudioEngine.reset();
		m_AudioEnabled = false;
		return false;
	}

	// Set up the DSP parameter objects matching the previous backend configuration.
	if (AudioDsp* dsp_compressor = m_AudioEngine->GetSfxCompressorDsp()) {
		dsp_compressor->SetParameterFloat(0, -10.0F); // Threshold
		dsp_compressor->SetParameterFloat(1, 3.0F); // Ratio
		dsp_compressor->SetParameterFloat(2, 180.0F); // Attack time
		dsp_compressor->SetParameterFloat(3, 250.0F); // Release time
		dsp_compressor->SetParameterFloat(4, 5.0F); // Make-up gain
	}
	if (AudioDsp* dsp_limiter = m_AudioEngine->GetMasterLimiterDsp()) {
		dsp_limiter->SetActive(true);
	}
	if (AudioDsp* dsp_multibandeq = m_AudioEngine->GetMusicMuffleDsp()) {
		dsp_multibandeq->SetParameterFloat(1, 22000.0F); // Functionally inactive lowpass filter
	}
	m_AudioEngine->SetMusicMuffled(false);
	m_MusicMuffled = false;

	m_AudioEnabled = true;

	if (m_MuteSounds) {
		SetSoundsMuted();
	}
	if (m_MuteMusic) {
		SetMusicMuted();
	}
	if (m_MuteMaster) {
		SetMasterMuted();
	}

	SetGlobalPitch(m_GlobalPitch, false, false);
	SetSoundsVolume(m_SoundsVolume);
	SetMusicVolume(m_MusicVolume);
	SetMasterVolume(m_MasterVolume);

	return true;
}

void AudioMan::Destroy() {
	if (m_AudioEnabled) {
		StopAll();
		if (m_AudioEngine) {
			m_AudioEngine->Shutdown();
			m_AudioEngine.reset();
		}
		// Clips may be referenced by still-allocated channels, so the engine is shut down before
		// the clip cache is released.
		ContentFile::FreeAllLoadedSounds();
		Clear();
	} else if (m_AudioEngine) {
		m_AudioEngine->Shutdown();
		m_AudioEngine.reset();
	}
}

void AudioMan::Update() {
	if (m_AudioEnabled && m_AudioEngine) {
		// In headless mode the engine uses miniaudio's noDevice mode with deterministic software-timed
		// channel advancement (no offline PCM rendering); window focus does not exist, so focus-loss
		// muting is skipped there.
		if (m_MuteAudioOnFocusLoss && !System::IsInHeadlessMode() && !g_WindowMan.AnyWindowHasFocus()) {
			m_AudioEngine->SetMasterMuted(true);
		} else {
			m_AudioEngine->SetMasterMuted(m_MuteMaster);
		}

		float timeScale = g_TimerMan.GetTimeScale();
		// Soften the ratio of the pitch adjustment so it's not such an extreme effect on the audio.
		// TODO: This coefficient should probably move to SettingsMan and be loaded from ini. That way this effect can be lessened or even turned off entirely by users. 0.35 is a good default value though.
		float globalPitch = timeScale + (1.0F - timeScale) * 0.35F;

		SetGlobalPitch(globalPitch);

		if (!g_ActivityMan.ActivityPaused()) {
			const Activity* currentActivity = g_ActivityMan.GetActivity();
			uint8_t currentActivityHumanCount = 0;
			if (m_IsInMultiplayerMode) {
				currentActivityHumanCount = 1;
			} else if (currentActivity) {
				for (int player = Players::PlayerOne; player < Players::MaxPlayerCount && currentActivityHumanCount < c_MaxScreenCount; player++) {
					const int screen = currentActivity->ScreenOfPlayer(player);
					if (currentActivity->PlayerActive(player) && currentActivity->PlayerHuman(player) && !currentActivity->IsPlayerRemote(player) && screen >= 0 && screen < static_cast<int>(c_MaxScreenCount)) {
						currentActivityHumanCount++;
					}
				}
			}

			if (m_CurrentActivityHumanPlayerPositions.size() != currentActivityHumanCount) {
				m_AudioEngine->SetNumListeners(currentActivityHumanCount);
			}

			m_CurrentActivityHumanPlayerPositions.clear();
			if (currentActivity) {
				for (int player = Players::PlayerOne; player < Players::MaxPlayerCount && m_CurrentActivityHumanPlayerPositions.size() < currentActivityHumanCount; player++) {
					if (currentActivity->PlayerActive(player) && currentActivity->PlayerHuman(player) && !currentActivity->IsPlayerRemote(player)) {
						int screen = currentActivity->ScreenOfPlayer(player);
						if (screen < 0 || screen >= static_cast<int>(c_MaxScreenCount)) {
							continue;
						}
						Vector humanPlayerPosition = g_CameraMan.GetScrollTarget(screen);
						if (IsInMultiplayerMode()) {
							humanPlayerPosition += (Vector(static_cast<float>(g_FrameMan.GetPlayerFrameBufferWidth(screen)), static_cast<float>(g_FrameMan.GetPlayerFrameBufferHeight(screen))) / 2);
						}
						m_CurrentActivityHumanPlayerPositions.push_back(std::make_unique<const Vector>(humanPlayerPosition));
					}
				}
			}

			int listenerNumber = 0;
			for (const std::unique_ptr<const Vector>& humanPlayerPosition: m_CurrentActivityHumanPlayerPositions) {
				AudioVector3 playerPosition = GetAsAudioVector(*(humanPlayerPosition.get()), m_ListenerZOffset);
				m_AudioEngine->SetListenerPosition(listenerNumber, playerPosition.x, playerPosition.y, playerPosition.z);
				m_AudioEngine->SetListenerDirection(listenerNumber, c_AudioForward.x, c_AudioForward.y, c_AudioForward.z);
				m_AudioEngine->SetListenerUp(listenerNumber, c_AudioUp.x, c_AudioUp.y, c_AudioUp.z);
				listenerNumber++;
			}

			{
				PROFILE_SCOPE("Audio 3D Effects");
				Update3DEffectsForSFXChannels();
			}
		} else {
			if (!m_CurrentActivityHumanPlayerPositions.empty()) {
				m_CurrentActivityHumanPlayerPositions.clear();
				m_AudioEngine->SetNumListeners(1);
			}
			AudioVector3 scrollTarget = GetAsAudioVector(g_CameraMan.GetScrollTarget(), m_ListenerZOffset);
			m_AudioEngine->SetListenerPosition(0, scrollTarget.x, scrollTarget.y, scrollTarget.z);
			m_AudioEngine->SetListenerDirection(0, c_AudioForward.x, c_AudioForward.y, c_AudioForward.z);
			m_AudioEngine->SetListenerUp(0, c_AudioUp.x, c_AudioUp.y, c_AudioUp.z);
		}

		{
			PROFILE_SCOPE("Audio Engine Update");
			ProcessEndedChannels();
		}
	}
}

void AudioMan::SetGlobalPitch(float pitch, bool includeImmobileSounds, bool includeMusic) {
	if (!m_AudioEnabled) {
		return;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_SET_GLOBAL_PITCH, nullptr);
	}

	m_GlobalPitch = std::clamp(pitch, 0.125F, 8.0F);

	if (!m_AudioEngine) {
		return;
	}

	m_AudioEngine->SetBusPitch(AudioBus::SFX, m_GlobalPitch);

	if (includeImmobileSounds) {
		m_AudioEngine->SetBusPitch(AudioBus::UI, m_GlobalPitch);
	}

	if (includeMusic) {
		m_AudioEngine->SetBusPitch(AudioBus::Music, m_GlobalPitch);
	}
}

bool AudioMan::SetMusicPitch(float pitch) {
	if (!m_AudioEnabled || !m_AudioEngine) {
		return false;
	}

	pitch = Limit(pitch, 8, 0.125); // Limit pitch change to 8 octaves up or down
	m_AudioEngine->SetBusPitch(AudioBus::Music, pitch);
	return true;
}

void AudioMan::FinishIngameLoopingSounds() {
	if (m_AudioEnabled && m_AudioEngine) {
		m_AudioEngine->SetBusLoopCount(AudioBus::SFX, 0);
	}
}

void AudioMan::StopAll() {
	if (!m_AudioEnabled || !m_AudioEngine) {
		return;
	}
	const std::vector<int> channels = m_AudioEngine->GetAllocatedChannelIndices();
	for (int channelIndex: channels) {
		if (AudioChannel* channel = m_AudioEngine->GetChannel(channelIndex)) {
			channel->Stop();
		}
		HandleChannelFinished(channelIndex);
	}
}

SoundContainer* AudioMan::PlaySound(const std::string& filePath, const Vector& position, int player) {
	if (m_IsInMultiplayerMode) {
		return nullptr;
	}

	SoundContainer* newSoundContainer = new SoundContainer();
	newSoundContainer->SetPosition(position);
	newSoundContainer->GetTopLevelSoundSet().AddSound(filePath);
	if (newSoundContainer->HasAnySounds()) {
		PlaySoundContainer(newSoundContainer, player);
	}
	return newSoundContainer;
}

void AudioMan::GetSoundEvents(int player, std::list<NetworkSoundData>& list) {
	if (player < 0 || player >= c_MaxClients) {
		return;
	}
	list.clear();

	g_SoundEventsListMutex[player].lock();
	const NetworkSoundData* lastSetGlobalPitchEvent = nullptr;
	for (const NetworkSoundData& soundEvent: m_SoundEvents[player]) {
		if (soundEvent.State == SOUND_SET_GLOBAL_PITCH) {
			lastSetGlobalPitchEvent = &soundEvent;
		} else {
			list.push_back(soundEvent);
		}
	}
	if (lastSetGlobalPitchEvent) {
		list.push_back(*lastSetGlobalPitchEvent);
	}
	m_SoundEvents[player].clear();
	g_SoundEventsListMutex[player].unlock();
}

void AudioMan::RegisterSoundEvent(int player, NetworkSoundState state, const SoundContainer* soundContainer, int fadeoutTime) {
	// Legacy network sound events are sized by c_MaxClients (4 local screens); ignore logical slots above that.
	if (player < Players::NoPlayer || player >= static_cast<int>(c_MaxClients)) {
		return;
	}
	if (player == -1) {
		for (int i = 0; i < c_MaxClients; i++) {
			RegisterSoundEvent(i, state, soundContainer, fadeoutTime);
		}
	} else {
		std::vector<NetworkSoundData> soundDataVector;

		if (state == SOUND_SET_GLOBAL_PITCH) {
			NetworkSoundData soundData;
			soundData.State = state;
			soundData.Pitch = m_GlobalPitch;
			soundDataVector.push_back(soundData);
		} else if (soundContainer) {
			for (int playingChannel: *soundContainer->GetPlayingChannels()) {
				AudioChannel* soundChannel = m_AudioEngine ? m_AudioEngine->GetChannel(playingChannel) : nullptr;
				if (!soundChannel) {
					continue;
				}
				AudioClip* sound = soundChannel->GetClip();
				if (!sound) {
					continue;
				}
				const SoundData* soundDataForSound = soundContainer->GetSoundDataForSound(sound);
				if (!soundDataForSound) {
					continue;
				}
				NetworkSoundData soundData;
				soundData.State = state;
				soundData.SoundFileHash = soundDataForSound->SoundFile.GetHash();
				soundData.Channel = playingChannel;
				soundData.Immobile = soundContainer->IsImmobile();
				soundData.AttenuationStartDistance = soundContainer->GetAttenuationStartDistance();
				soundData.Loops = soundContainer->GetLoopSetting();
				soundData.Priority = soundContainer->GetPriority();
				soundData.AffectedByGlobalPitch = soundContainer->IsAffectedByGlobalPitch();
				soundData.Position[0] = soundContainer->GetPosition().m_X;
				soundData.Position[1] = soundContainer->GetPosition().m_Y;
				soundData.Volume = soundContainer->GetVolume();
				soundData.Pitch = soundContainer->GetPitch();
				soundData.FadeOutTime = fadeoutTime;
				soundDataVector.push_back(soundData);
			}
		}

		g_SoundEventsListMutex[player].lock();
		m_SoundEvents[player].insert(m_SoundEvents[player].end(), soundDataVector.begin(), soundDataVector.end());
		g_SoundEventsListMutex[player].unlock();
	}
}

void AudioMan::ClearSoundEvents(int player) {
	if (player == -1 || player >= c_MaxClients) {
		for (int i = 0; i < c_MaxClients; i++) {
			ClearSoundEvents(i);
		}
	} else {
		g_SoundEventsListMutex[player].lock();
		m_SoundEvents[player].clear();
		g_SoundEventsListMutex[player].unlock();
	}
}

bool AudioMan::PlaySoundContainer(SoundContainer* soundContainer, int player) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || soundContainer->GetPlayingChannels()->size() >= c_MaxPlayingSoundsPerContainer) {
		return false;
	}

	if (!soundContainer->SoundPropertiesUpToDate()) {
		const bool propertiesOk = soundContainer->UpdateSoundProperties();
		soundContainer->GetTopLevelSoundSet().SelectNextSounds();
		if (!propertiesOk) {
			g_ConsoleMan.PrintString("ERROR: Could not update sound properties for SoundContainer " + soundContainer->GetPresetName());
			return false;
		}
	}

	AudioBus busToPlayIn = AudioBus::SFX;

	switch (soundContainer->GetBusRouting()) {
		case SoundContainer::UI:
			busToPlayIn = AudioBus::UI;
			break;
		case SoundContainer::SFX:
			busToPlayIn = AudioBus::SFX;
			break;
		case SoundContainer::MUSIC:
			busToPlayIn = AudioBus::Music;
			break;
	}

	std::vector<const SoundData*> selectedSoundData;
	soundContainer->GetTopLevelSoundSet().GetFlattenedSoundData(selectedSoundData, true);
	float pitchVariationFactor = 1.0F + std::abs(soundContainer->GetPitchVariation());
	std::vector<int> startedChannels;
	auto rollbackStartedChannels = [this, &startedChannels]() {
		for (int startedChannelIndex: startedChannels) {
			if (AudioChannel* startedChannel = m_AudioEngine->GetChannel(startedChannelIndex)) {
				startedChannel->Stop();
			}
			HandleChannelFinished(startedChannelIndex);
		}
		startedChannels.clear();
	};
	for (const SoundData* soundData: selectedSoundData) {
		if (!soundData || !soundData->SoundObject || !soundData->SoundObject->IsLoaded()) {
			g_ConsoleMan.PrintString("ERROR: Could not play sounds from SoundContainer " + soundContainer->GetPresetName() + ": sound clip is not loaded.");
			rollbackStartedChannels();
			return false;
		}
		// Preset-loaded clips are metadata-only until first playback; decode on demand here.
		std::string decodeError;
		if (!soundData->SoundObject->EnsureDecoded(&decodeError)) {
			g_ConsoleMan.PrintString("ERROR: Could not play sounds from SoundContainer " + soundContainer->GetPresetName() + ": " + (decodeError.empty() ? "sound clip could not be decoded." : decodeError));
			rollbackStartedChannels();
			return false;
		}

		AudioChannel* channel = m_AudioEngine->AllocateChannel(
		    soundData->SoundObject,
		    busToPlayIn,
		    soundContainer->GetPriority(),
		    soundContainer->GetLoopSetting(),
		    soundContainer->IsPaused());
		if (!channel) {
			g_ConsoleMan.PrintString("ERROR: Could not play sounds from SoundContainer " + soundContainer->GetPresetName() + ": no audio voice available.");
			rollbackStartedChannels();
			return false;
		}

		const int channelIndex = channel->GetIndex();
		channel->SetUserData(soundContainer);

		float pitchVariationMultiplier = pitchVariationFactor == 1.0F ? 1.0F : g_DrawRandomGenerator.RandomNum(1.0F / pitchVariationFactor, 1.0F * pitchVariationFactor);
		channel->SetPitch(soundContainer->GetPitch() * pitchVariationMultiplier);

		if (soundContainer->GetCustomPanValue() != 0.0f) {
			channel->SetPan(soundContainer->GetCustomPanValue());
		}

		if (soundContainer->IsImmobile()) {
			channel->SetSpatialized(false);
			channel->SetVolume(soundContainer->GetVolume());
		} else {
			channel->SetSpatialized(true);

			std::unique_ptr<AudioDsp> dsp_multibandeq = std::make_unique<AudioDsp>();
			dsp_multibandeq->Create(AudioDsp::Type::LowPass);
			dsp_multibandeq->SetParameterFloat(1, 22000.0F); // Functionally inactive lowpass filter

			{
				std::scoped_lock<std::mutex> lock(m_SoundChannelMinimumAudibleDistancesMutex);
				m_SoundChannelMinimumAudibleDistances.insert({channelIndex, soundData->MinimumAudibleDistance});
				m_SoundChannelLowpassEQs[channelIndex] = std::move(dsp_multibandeq);
			}

			channel->Set3DLevel(m_SoundPanningEffectStrength * soundContainer->GetPanningStrengthMultiplier());
			channel->SetMinMaxDistance(soundData->MinimumAudibleDistance + soundContainer->GetAttenuationStartDistance(), static_cast<float>(c_SoundMaxAudibleDistance));

			AudioVector3 soundContainerPosition = GetAsAudioVector(soundContainer->GetPosition() + soundData->Offset);
			channel->SetPosition(soundContainerPosition.x, soundContainerPosition.y, soundContainerPosition.z);
			UpdatePositionalEffectsForSoundChannel(channel, &soundContainerPosition);
		}

		// At this point the sound is ready to go, but if the SoundContainer is explicitly paused, it and this new channel will hopefully be unpaused
		// at some later point in time by whatever paused it.
		if (!channel->Start()) {
			g_ConsoleMan.PrintString("ERROR: Failed to start playing sounds from SoundContainer " + soundContainer->GetPresetName() + " after setting it up.");
			HandleChannelFinished(channelIndex);
			rollbackStartedChannels();
			return false;
		}

		soundContainer->AddPlayingChannel(channelIndex);
		startedChannels.push_back(channelIndex);
	}

	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(player, SOUND_PLAY, soundContainer);
	}

	// Choose the sounds for next time
	bool choseNext = soundContainer->GetTopLevelSoundSet().SelectNextSounds();
	RTEAssert(choseNext, "Unable to select new sounds to play for SoundContainer " + soundContainer->GetPresetName());

	return true;
}

bool AudioMan::ChangeSoundContainerPlayingChannelsPosition(const SoundContainer* soundContainer) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer) {
		return false;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_SET_POSITION, soundContainer);
	}

	bool result = true;
	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			result = false;
			continue;
		}
		const SoundData* soundData = soundContainer->GetSoundDataForSound(soundChannel->GetClip());
		AudioVector3 soundPosition = GetAsAudioVector(soundContainer->GetPosition() + ((soundData == nullptr) ? Vector() : soundData->Offset));
		if (!UpdatePositionalEffectsForSoundChannel(soundChannel, &soundPosition)) {
			result = false;
			g_ConsoleMan.PrintString("ERROR: Could not set sound position for the sound being played on channel " + std::to_string(channelIndex) + " for SoundContainer " + soundContainer->GetPresetName());
		}
	}
	return result;
}

float AudioMan::GetSoundContainerAudibleVolume(const SoundContainer* soundContainer) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return 0.0F;
	}

	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channel: channels) {
		float audibleVolume = 0.0F;
		if (m_AudioEngine->GetChannelAudibility(channel, audibleVolume)) {
			// Simply return the first one, they are all the same
			return audibleVolume;
		}
	}
	return 0.0F;
}

bool AudioMan::ChangeSoundContainerPlayingChannelsVolume(const SoundContainer* soundContainer, float newVolume) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return false;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_SET_VOLUME, soundContainer);
	}

	bool result = true;
	float soundContainerOldVolume = soundContainer->GetVolume() == 0 ? 1.0F : soundContainer->GetVolume();

	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			result = false;
			continue;
		}
		float soundChannelCurrentVolume = soundChannel->GetVolume();

		if (newVolume == 0.0F) {
			soundChannel->SetMuted(true);
			soundChannel->SetVolume(soundChannelCurrentVolume / soundContainerOldVolume);
		} else {
			soundChannel->SetMuted(false);
			soundChannel->SetVolume(newVolume / soundContainerOldVolume * soundChannelCurrentVolume);
		}
	}
	if (!result) {
		g_ConsoleMan.PrintString("ERROR: Could not update sound volume for SoundContainer " + soundContainer->GetPresetName());
	}
	return result;
}

bool AudioMan::ChangeSoundContainerPlayingChannelsPitch(const SoundContainer* soundContainer) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return false;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_SET_PITCH, soundContainer);
	}

	bool result = true;
	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			result = false;
			continue;
		}
		soundChannel->SetPitch(soundContainer->GetPitch());
	}
	if (!result) {
		g_ConsoleMan.PrintString("ERROR: Could not update sound pitch for SoundContainer " + soundContainer->GetPresetName());
	}
	return result;
}

bool AudioMan::ChangeSoundContainerPlayingChannelsCustomPanValue(const SoundContainer* soundContainer) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return false;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_SET_CUSTOMPANVALUE, soundContainer);
	}

	bool result = true;
	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			result = false;
			continue;
		}
		soundChannel->SetPan(soundContainer->GetCustomPanValue());
	}
	if (!result) {
		g_ConsoleMan.PrintString("ERROR: Could not update sound custom pan value for SoundContainer " + soundContainer->GetPresetName());
	}
	return result;
}

bool AudioMan::StopSoundContainerPlayingChannels(SoundContainer* soundContainer, int player) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return false;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(player, SOUND_STOP, soundContainer);
	}

	bool result = true;
	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			soundContainer->RemovePlayingChannel(channelIndex);
			result = false;
			continue;
		}
		soundChannel->Stop();
		HandleChannelFinished(channelIndex);
	}
	if (!result) {
		g_ConsoleMan.PrintString("Error: Failed to stop playing channel in SoundContainer " + soundContainer->GetPresetName());
	}
	return result;
}

void AudioMan::DetachSoundContainerPlayingChannels(SoundContainer* soundContainer) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer) {
		return;
	}

	// Stopping a channel takes it out of the SoundContainer's own collection of them, so it's a copy that is gone through here.
	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			continue;
		}
		if (soundChannel->GetLoopCount() < 0) {
			soundChannel->Stop();
			HandleChannelFinished(channelIndex);
		} else {
			soundChannel->SetUserData(nullptr);
		}
	}
}

void AudioMan::FadeOutSoundContainerPlayingChannels(SoundContainer* soundContainer, int fadeOutTime) {
	if (!m_AudioEnabled || !m_AudioEngine || !soundContainer || !soundContainer->IsBeingPlayed()) {
		return;
	}
	if (m_IsInMultiplayerMode) {
		RegisterSoundEvent(-1, SOUND_FADE_OUT, soundContainer, fadeOutTime);
	}

	const std::unordered_set<int> channels = *soundContainer->GetPlayingChannels();
	for (int channelIndex: channels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (!soundChannel) {
			continue;
		}
		soundChannel->FadeOut(fadeOutTime);
	}
}

void AudioMan::SetPausedSoundContainerPlayingChannels(SoundContainer* soundContainer, bool paused) const {
	if (!m_AudioEngine || !soundContainer) {
		return;
	}

	const std::unordered_set<int>* playingChannels = soundContainer->GetPlayingChannels();
	for (int channelIndex: *playingChannels) {
		AudioChannel* soundChannel = m_AudioEngine->GetChannel(channelIndex);
		if (soundChannel) {
			soundChannel->SetPaused(paused);
		}
	}
}

void AudioMan::Update3DEffectsForSFXChannels() {
	if (!m_AudioEngine) {
		return;
	}

	for (AudioChannel* soundChannel: m_AudioEngine->GetChannelsForBus(AudioBus::SFX)) {
		if (!soundChannel || !soundChannel->IsSpatialized()) {
			continue;
		}
		float channelX = 0.0F;
		float channelY = 0.0F;
		float channelZ = 0.0F;
		soundChannel->GetPosition(channelX, channelY, channelZ);
		AudioVector3 channelPosition{channelX, channelY, channelZ};

		UpdatePositionalEffectsForSoundChannel(soundChannel, &channelPosition);

		if (m_CurrentActivityHumanPlayerPositions.size() == 1) {
			float channel3dLevel = soundChannel->Get3DLevel();
			float sqrDistanceToPlayer = (*(m_CurrentActivityHumanPlayerPositions[0].get()) - GetAsVector(channelPosition)).GetSqrMagnitude();
			float doubleMinimumDistanceForPanning = m_MinimumDistanceForPanning * 2.0F;
			void* userData = soundChannel->GetUserData();
			// A sound that is playing out after its SoundContainer got destroyed stays the way it was left.
			if (userData) {
				const SoundContainer* soundContainer = static_cast<SoundContainer*>(userData);
				if (sqrDistanceToPlayer < (m_MinimumDistanceForPanning * m_MinimumDistanceForPanning) || soundContainer->GetCustomPanValue() != 0.0f) {
					soundChannel->Set3DLevel(0);
				} else if (sqrDistanceToPlayer < (doubleMinimumDistanceForPanning * doubleMinimumDistanceForPanning)) {
					soundChannel->Set3DLevel(Lerp(0, 1, 0, m_SoundPanningEffectStrength * soundContainer->GetPanningStrengthMultiplier(), channel3dLevel));
				} else {
					soundChannel->Set3DLevel(m_SoundPanningEffectStrength * soundContainer->GetPanningStrengthMultiplier());
				}
				UpdatePositionalEffectsForSoundChannel(soundChannel, &channelPosition);
			}
		}
	}
}

bool AudioMan::UpdatePositionalEffectsForSoundChannel(AudioChannel* soundChannel, const AudioVector3* positionOverride) {
	if (!soundChannel) {
		return false;
	}

	void* userData = soundChannel->GetUserData();
	const SoundContainer* channelSoundContainer = static_cast<SoundContainer*>(userData);
	// A sound that is playing out after its SoundContainer got destroyed stays the way it was left.
	if (!channelSoundContainer) {
		return true;
	}

	bool sceneWraps = g_SceneMan.SceneWrapsX();

	AudioVector3 channelPosition{};
	if (positionOverride) {
		channelPosition = *positionOverride;
	} else {
		soundChannel->GetPosition(channelPosition.x, channelPosition.y, channelPosition.z);
	}

	float halfSceneWidth = static_cast<float>(g_SceneMan.GetSceneWidth()) / 2.0F;
	std::array<AudioVector3, 2> wrappedChannelPositions;
	if (!sceneWraps) {
		wrappedChannelPositions = {channelPosition, channelPosition};
	} else {
		if (channelPosition.x <= halfSceneWidth) {
			wrappedChannelPositions = {channelPosition, AudioVector3{channelPosition.x + static_cast<float>(g_SceneMan.GetSceneWidth()), channelPosition.y, 0.0F}};
		} else {
			wrappedChannelPositions = {AudioVector3{channelPosition.x - static_cast<float>(g_SceneMan.GetSceneWidth()), channelPosition.y, 0.0F}, channelPosition};
		}
	}

	float sqrShortestDistance = static_cast<float>(c_SoundMaxAudibleDistance) * static_cast<float>(c_SoundMaxAudibleDistance);
	float sqrLongestDistance = 0.0F;
	for (const std::unique_ptr<const Vector>& humanPlayerPosition: m_CurrentActivityHumanPlayerPositions) {
		for (const AudioVector3& wrappedChannelPosition: wrappedChannelPositions) {
			float sqrDistanceToChannelPosition = (*(humanPlayerPosition.get()) - GetAsVector(wrappedChannelPosition)).GetSqrMagnitude();
			if (sqrDistanceToChannelPosition < sqrShortestDistance) {
				sqrShortestDistance = sqrDistanceToChannelPosition;
				channelPosition = wrappedChannelPosition;
			}
			if (sqrDistanceToChannelPosition > sqrLongestDistance) {
				sqrLongestDistance = sqrDistanceToChannelPosition;
			}
			if (!sceneWraps) {
				break;
			}
		}
	}
	float shortestDistance = std::sqrt(sqrShortestDistance);

	const int soundChannelIndex = soundChannel->GetIndex();

	const float attenuationStartDistance = soundChannel->GetMinDistance();
	const float soundMaxDistance = soundChannel->GetMaxDistance();

	float attenuatedVolume = (shortestDistance <= attenuationStartDistance || shortestDistance <= 0.0F) ? 1.0F : attenuationStartDistance / shortestDistance;

	// Lowpass as distance increases
	float factor = 1.0F - std::pow(1.0F - attenuatedVolume, 3);
	float lowpassFrequency = 22000.0F * factor;
	lowpassFrequency = std::clamp(lowpassFrequency, 350.0F, 22000.0F);
	soundChannel->SetLowpassFrequency(lowpassFrequency);
	{
		std::scoped_lock<std::mutex> lock(m_SoundChannelMinimumAudibleDistancesMutex);
		auto lowpassIt = m_SoundChannelLowpassEQs.find(soundChannelIndex);
		if (lowpassIt != m_SoundChannelLowpassEQs.end() && lowpassIt->second) {
			lowpassIt->second->SetParameterFloat(1, lowpassFrequency);
		}
	}

	if (channelSoundContainer->GetCustomPanValue() != 0.0f) {
		soundChannel->SetPan(channelSoundContainer->GetCustomPanValue());
	}

	bool hasMinimumAudibleDistance = false;
	float minimumAudibleDistance = 0.0F;
	{
		std::scoped_lock<std::mutex> lock(m_SoundChannelMinimumAudibleDistancesMutex);
		auto minimumAudibleIt = m_SoundChannelMinimumAudibleDistances.find(soundChannelIndex);
		if (minimumAudibleIt != m_SoundChannelMinimumAudibleDistances.end()) {
			hasMinimumAudibleDistance = true;
			minimumAudibleDistance = minimumAudibleIt->second;
		}
	}
	if (shortestDistance >= soundMaxDistance) {
		attenuatedVolume = 0.0F;
	} else if (!hasMinimumAudibleDistance) {
		g_ConsoleMan.PrintString("ERROR: An error occurred when checking to see if the sound at channel " + std::to_string(soundChannelIndex) + " was less than its minimum audible distance away from the farthest listener.");
	} else if (sqrLongestDistance < (minimumAudibleDistance * minimumAudibleDistance)) {
		attenuatedVolume = 0.0F;
	}

	float panLevel = soundChannel->Get3DLevel();
	if (channelSoundContainer->GetCustomPanValue() == 0.0f && !m_CurrentActivityHumanPlayerPositions.empty()) {
		const Vector& listenerPosition = *(m_CurrentActivityHumanPlayerPositions[0].get());
		float deltaX = channelPosition.x - listenerPosition.m_X;
		float panRange = std::max(m_MinimumDistanceForPanning * 2.0F, 1.0F);
		float pan = std::clamp(deltaX / panRange, -1.0F, 1.0F) * panLevel * m_SoundPanningEffectStrength;
		soundChannel->SetPan(pan);
	}

	soundChannel->SetVolume(attenuatedVolume * channelSoundContainer->GetVolume());

	if (sceneWraps || positionOverride) {
		soundChannel->SetPosition(channelPosition.x, channelPosition.y, channelPosition.z);
	}

	return true;
}

void AudioMan::HandleChannelFinished(int channelIndex) {
	if (!m_AudioEngine) {
		return;
	}

	AudioChannel* channel = m_AudioEngine->GetChannel(channelIndex);
	if (!channel) {
		std::scoped_lock<std::mutex> lock(m_SoundChannelMinimumAudibleDistancesMutex);
		m_SoundChannelMinimumAudibleDistances.erase(channelIndex);
		m_SoundChannelLowpassEQs.erase(channelIndex);
		return;
	}

	SoundContainer* channelSoundContainer = static_cast<SoundContainer*>(channel->GetUserData());
	// Remove this playing sound index from the SoundContainer if it has any playing sounds, i.e. it hasn't been reset before this callback happened.
	// There is no SoundContainer to remove it from if that got destroyed while the sound was left to play out.
	if (channelSoundContainer && channelSoundContainer->IsBeingPlayed()) {
		channelSoundContainer->RemovePlayingChannel(channelIndex);
	}
	channel->SetUserData(nullptr);

	{
		std::scoped_lock<std::mutex> lock(m_SoundChannelMinimumAudibleDistancesMutex);
		m_SoundChannelMinimumAudibleDistances.erase(channelIndex);
		m_SoundChannelLowpassEQs.erase(channelIndex);
	}

	m_AudioEngine->ReleaseChannel(channelIndex);
}

void AudioMan::ProcessEndedChannels() {
	if (!m_AudioEngine) {
		return;
	}
	const std::vector<int> endedChannels = m_AudioEngine->Update();
	for (int channelIndex: endedChannels) {
		HandleChannelFinished(channelIndex);
	}
}

bool AudioMan::SetMusicMuffledState(bool musicMuffledState) {
	bool status = true;
	if (musicMuffledState != m_MusicMuffled) {
		if (m_AudioEnabled && m_AudioEngine) {
			const float frequency = musicMuffledState ? 1000.0F : 22000.0F;
			if (AudioDsp* dsp_multibandeq = m_AudioEngine->GetMusicMuffleDsp()) {
				dsp_multibandeq->SetParameterFloat(1, frequency);
			}
			m_AudioEngine->SetMusicMuffled(musicMuffledState);
			status = true;
		} else {
			status = false;
		}
		m_MusicMuffled = musicMuffledState;
	}
	return status;
}

AudioVector3 AudioMan::GetAsAudioVector(const Vector& vector, float zValue) const {
	Vector sceneDimensions = g_SceneMan.GetScene() ? g_SceneMan.GetSceneDim() : Vector();
	return sceneDimensions.IsZero() ? AudioVector3{0.0F, 0.0F, zValue} : AudioVector3{vector.m_X, sceneDimensions.m_Y - vector.m_Y, zValue};
}

Vector AudioMan::GetAsVector(const AudioVector3& audioVector) const {
	Vector sceneDimensions = g_SceneMan.GetScene() ? g_SceneMan.GetSceneDim() : Vector();
	return sceneDimensions.IsZero() ? Vector() : Vector(audioVector.x, sceneDimensions.m_Y - audioVector.y);
}
