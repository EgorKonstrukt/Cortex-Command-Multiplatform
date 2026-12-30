#include "SelfTest.h"

#include "Activity.h"
#include "AudioMan.h"
#include "Audio/AudioChannel.h"
#include "Audio/AudioClip.h"
#include "Audio/AudioDsp.h"
#include "Audio/AudioEngine.h"
#include "Audio/AudioVoiceManager.h"
#include "Constants.h"
#include "ContentFile.h"
#include "PlayerColorTable.h"
#include "Reader.h"
#include "Shader.h"
#include "System.h"
#include "Writer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace RTE;

namespace {

	bool s_AllPassed = true;

	void Check(bool condition, const std::string& description) {
		if (condition) {
			std::cout << "[selftest] PASS " << description << "\n";
		} else {
			s_AllPassed = false;
			std::cerr << "[selftest] FAIL " << description << "\n";
		}
	}

	struct ExpectedColor {
		const char* Name;
		uint32_t RGB;
	};

	bool CheckColorTable() {
		constexpr std::array<ExpectedColor, PlayerColorTable::c_ColorCount> expectedColors = {{
		    {"Red", 0xE6194B},
		    {"Blue", 0x0082C8},
		    {"Green", 0x3CB44B},
		    {"Yellow", 0xFFE119},
		    {"Orange", 0xF58231},
		    {"Purple", 0x911EB4},
		    {"Cyan", 0x46F0F0},
		    {"Magenta", 0xF032E6},
		    {"Lime", 0xD2F53C},
		    {"Pink", 0xFABED4},
		    {"Teal", 0x008080},
		    {"Lavender", 0xDCBEFF},
		    {"Brown", 0xAA6E28},
		    {"Maroon", 0x800000},
		    {"Navy", 0x000080},
		    {"White", 0xE6E6E6},
		}};
		bool ok = true;
		for (int colorIndex = 0; colorIndex < PlayerColorTable::c_ColorCount; ++colorIndex) {
			const PlayerColorTable::ColorRGB color = PlayerColorTable::GetColor(colorIndex);
			const std::string name = PlayerColorTable::GetName(colorIndex);
			const bool colorOk = color.ToRGB24() == expectedColors[colorIndex].RGB && name == expectedColors[colorIndex].Name;
			if (!colorOk) {
				std::ostringstream error;
				error << "color " << colorIndex << " expected " << expectedColors[colorIndex].Name << " #" << std::hex << std::uppercase << expectedColors[colorIndex].RGB
				      << " got " << name << " #" << static_cast<uint32_t>(color.ToRGB24());
				Check(false, error.str());
				ok = false;
			}
		}
		Check(ok, "16 exact PlayerColorTable colors and names");
		return ok;
	}

	void CheckLowestFreeColor() {
		Check(PlayerColorTable::FindLowestFreeColorIndex(0x0000) == 0, "lowest-free color starts at index 0");
		Check(PlayerColorTable::FindLowestFreeColorIndex(0x0001) == 1, "lowest-free color skips index 0");
		Check(PlayerColorTable::FindLowestFreeColorIndex(0x0003) == 2, "lowest-free color skips used bits 0-1");
		Check(PlayerColorTable::FindLowestFreeColorIndex(0x7FFF) == 15, "lowest-free color finds index 15");
		Check(PlayerColorTable::FindLowestFreeColorIndex(0xFFFF) == -1, "lowest-free color returns -1 when palette is full");
		bool paletteSafe = true;
		for (int colorIndex = 0; colorIndex < PlayerColorTable::c_ColorCount; ++colorIndex) {
			const int markerIndex = PlayerColorTable::GetPaletteSafeIndex(colorIndex);
			paletteSafe = paletteSafe && markerIndex >= 0 && markerIndex < PlayerColorTable::c_MarkerColorCount;
		}
		Check(paletteSafe, "palette-safe marker indices stay in 0-3");
	}

	void CheckPlayersAndTeams() {
		Check(Players::MaxPlayerCount == 16, "Players::MaxPlayerCount == 16");
		Check(Activity::Teams::MaxTeamCount == 16, "Activity::MaxTeamCount == 16");
		Check(c_MaxScreenCount == 4, "c_MaxScreenCount remains 4");
		Check(c_MaxLocalPlayerCount == 4, "c_MaxLocalPlayerCount remains 4");
		Check(static_cast<int>(Players::PlayerFive) == 4 && static_cast<int>(Players::PlayerSixteen) == 15, "PlayerFive..PlayerSixteen enum values are additive");
		Check(static_cast<int>(Activity::Teams::TeamFive) == 4 && static_cast<int>(Activity::Teams::TeamSixteen) == 15, "TeamFive..TeamSixteen enum values are additive");
	}

	bool CheckSlotModel() {
		Activity activity;
		activity.ClearPlayers(false);
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			activity.AddPlayer(player, true, player, 100.0F);
		}
		// Make slot 1 (Player 2) a remote human and merge slots 4-5 onto team 1 to exercise team handling.
		activity.SetPlayerRemote(Players::PlayerTwo, true);
		activity.SetTeamOfPlayer(Players::PlayerFive, Activity::Teams::TeamOne);
		activity.SetupPlayers();

		bool ok = true;
		ok = ok && activity.PlayerActive(Players::PlayerOne) && activity.IsPlayerLocalHuman(Players::PlayerOne);
		ok = ok && activity.ScreenOfPlayer(Players::PlayerOne) == 0;
		ok = ok && activity.PlayerHuman(Players::PlayerTwo) && activity.IsPlayerRemote(Players::PlayerTwo);
		ok = ok && activity.ScreenOfPlayer(Players::PlayerTwo) == -1;
		ok = ok && activity.IsPlayerLocalHuman(Players::PlayerThree) && activity.ScreenOfPlayer(Players::PlayerThree) == 1;

		// Local screens are capped at 4 even when many local humans are active.
		int localScreenCount = 0;
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			const int screen = activity.ScreenOfPlayer(player);
			if (screen >= 0) {
				localScreenCount++;
				ok = ok && screen < static_cast<int>(c_MaxScreenCount);
			}
		}
		ok = ok && localScreenCount == 4;
		ok = ok && activity.PlayerOfScreen(0) == Players::PlayerOne;
		ok = ok && activity.PlayerOfScreen(4) == Players::NoPlayer;
		ok = ok && activity.PlayerOfScreen(-1) == Players::NoPlayer;
		Check(ok, "local/remote slot model: local screens 0-3, remote screen -1, cap 4");
		return ok;
	}

	bool CheckActivityRoundTrip() {
		Activity activity;
		activity.Create();
		activity.ClearPlayers(false);
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			activity.AddPlayer(player, true, player, 1000.0F + player);
			activity.SetTeamName(player, "Team " + std::to_string(player + 1) + " RoundTrip");
			activity.SetTeamFunds(2000.0F + player, player);
		}
		activity.SetPlayerRemote(Players::PlayerFour, true);
		activity.SetNetworkCompatible(true);
		activity.SetupPlayers();

		const std::string serialized = [&activity]() {
			auto outStream = std::make_unique<std::ostringstream>();
			std::ostringstream* outPtr = outStream.get();
			Writer writer(std::move(outStream));
			writer << &activity;
			return outPtr->str();
		}();

		auto inStream = std::make_unique<std::istringstream>(serialized);
		Reader reader(std::move(inStream), "selftest", false, nullptr, false, true);
		Activity loaded;
		Serializable& loadedSerializable = loaded;
		const int createError = loadedSerializable.Create(reader);
		if (createError < 0) {
			Check(false, "Activity INI round-trip create failed");
			return false;
		}
		loaded.SetupPlayers();

		bool ok = loaded.GetNetworkCompatible() && loaded.GetPlayerCount() == Players::MaxPlayerCount && loaded.GetTeamCount() == Activity::Teams::MaxTeamCount;
		for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
			ok = ok && loaded.PlayerActive(player);
			ok = ok && loaded.GetTeamOfPlayer(player) == player;
			ok = ok && loaded.PlayerHuman(player);
			ok = ok && loaded.IsPlayerRemote(player) == (player == Players::PlayerFour);
			ok = ok && loaded.GetTeamName(player) == "Team " + std::to_string(player + 1) + " RoundTrip";
		}
		ok = ok && loaded.ScreenOfPlayer(Players::PlayerOne) == 0;
		ok = ok && loaded.ScreenOfPlayer(Players::PlayerFour) == -1;
		Check(ok, "Activity INI round-trip preserves 16 player/team slots, remote flag and NetworkCompatible");
		return ok;
	}

	bool CheckShaderPreprocessing() {
		const std::string fragmentSource =
		    "#version 330 core\r\n"
		    "#extension GL_KHR_blend_equation_advanced: enable\r\n"
		    "   #extension GL_ARB_sample_shading: enable  \r\n"
		    "\r\n"
		    "in vec2 textureUV;\r\n"
		    "in vec4 vertexColor;\r\n"
		    "\r\n"
		    "#ifdef GL_KHR_blend_equation_advanced\r\n"
		    "layout(blend_support_all_equations) out;\r\n"
		    "#endif\r\n"
		    "out vec4 FragColor;\r\n"
		    "void main() { FragColor = vertexColor; }\r\n";
		const std::string converted = Shader::PreprocessSourceForOpenGLES(fragmentSource, true);
		const size_t khrIfdef = converted.find("#ifdef GL_KHR_blend_equation_advanced\n");
		const size_t khrEnable = converted.find("#extension GL_KHR_blend_equation_advanced : enable\n");
		const size_t khrEndif = converted.find("#endif\n", khrEnable == std::string::npos ? 0 : khrEnable);
		const size_t precision = converted.find("precision highp float;");
		const size_t layoutLine = converted.find("layout(blend_support_all_equations) out;");
		const size_t fragmentOut = converted.find("out vec4 FragColor;");
		bool ok = converted.rfind("#version 300 es\n", 0) == 0;
		ok = ok && converted.find("#version 330 core") == std::string::npos;
		ok = ok && converted.find("#version", 1) == std::string::npos;
		ok = ok && converted.find("GL_ARB_sample_shading") == std::string::npos;
		ok = ok && converted.find("#extension GL_KHR_blend_equation_advanced:") == std::string::npos;
		ok = ok && khrIfdef != std::string::npos && khrEnable != std::string::npos && khrEndif != std::string::npos && precision != std::string::npos;
		ok = ok && khrIfdef < khrEnable && khrEnable < khrEndif && khrEndif < precision;
		ok = ok && converted.find("#extension", precision) == std::string::npos;
		ok = ok && layoutLine != std::string::npos && fragmentOut != std::string::npos && converted.find("in vec2 textureUV;") < layoutLine;
		ok = ok && converted.find("void main() { FragColor = vertexColor; }") != std::string::npos;
		Check(ok, "OpenGL ES fragment preprocessing enables KHR blend extension before precision and strips desktop extensions");

		const std::string vertexSource = "// leading comment\r\n#version 330 core\r\n#extension GL_ARB_sample_shading: enable\r\nin vec2 a;\r\nvoid main() { gl_Position = vec4(a, 0.0, 1.0); }\r\n";
		const std::string vertexConverted = Shader::PreprocessSourceForOpenGLES(vertexSource, false);
		bool vertexOk = vertexConverted.rfind("#version 300 es\n", 0) == 0;
		vertexOk = vertexOk && vertexConverted.find("#version 330 core") == std::string::npos;
		vertexOk = vertexOk && vertexConverted.find("// leading comment") == std::string::npos;
		vertexOk = vertexOk && vertexConverted.find("#extension") == std::string::npos;
		vertexOk = vertexOk && vertexConverted.find("precision ") == std::string::npos;
		vertexOk = vertexOk && vertexConverted.find("gl_Position = vec4(a, 0.0, 1.0);") != std::string::npos;
		Check(vertexOk, "OpenGL ES vertex preprocessing hoists version, drops leading content and extensions");

		const std::string esSource = "#version 300 es\nprecision highp float;\nvoid main() {}\n";
		Check(Shader::PreprocessSourceForOpenGLES(esSource, true) == esSource, "OpenGL ES preprocessing leaves already-ES sources unchanged");
		return ok && vertexOk;
	}

	bool WriteMinimalWavFile(const std::filesystem::path& path) {
		std::ofstream out(path, std::ios::binary);
		if (!out) {
			return false;
		}
		const uint32_t sampleRate = 8000;
		const uint16_t channels = 1;
		const uint16_t bitsPerSample = 16;
		const uint32_t sampleCount = 800; // 0.1 seconds
		const uint32_t dataSize = sampleCount * channels * (bitsPerSample / 8);
		const uint32_t riffSize = 36 + dataSize;

		auto writeU32 = [&out](uint32_t value) {
			char bytes[4] = {static_cast<char>(value & 0xFF), static_cast<char>((value >> 8) & 0xFF), static_cast<char>((value >> 16) & 0xFF), static_cast<char>((value >> 24) & 0xFF)};
			out.write(bytes, 4);
		};
		auto writeU16 = [&out](uint16_t value) {
			char bytes[2] = {static_cast<char>(value & 0xFF), static_cast<char>((value >> 8) & 0xFF)};
			out.write(bytes, 2);
		};

		out.write("RIFF", 4);
		writeU32(riffSize);
		out.write("WAVE", 4);
		out.write("fmt ", 4);
		writeU32(16);
		writeU16(1); // PCM
		writeU16(channels);
		writeU32(sampleRate);
		writeU32(sampleRate * channels * (bitsPerSample / 8));
		writeU16(channels * (bitsPerSample / 8));
		writeU16(bitsPerSample);
		out.write("data", 4);
		writeU32(dataSize);
		for (uint32_t i = 0; i < sampleCount; ++i) {
			const int16_t sample = static_cast<int16_t>((i % 20 < 10) ? 4000 : -4000);
			writeU16(static_cast<uint16_t>(sample));
		}
		out.close();
		return static_cast<bool>(out);
	}

	void CheckAudioBackend() {
		// DSP parameter object smoke.
		AudioDsp dsp;
		const bool dspCreated = dsp.Create(AudioDsp::Type::Compressor);
		dsp.SetParameterFloat(0, -10.0F);
		dsp.SetParameterFloat(4, 5.0F);
		Check(dspCreated && dsp.IsValid() && dsp.GetType() == AudioDsp::Type::Compressor && dsp.GetParameterFloat(0) == -10.0F && dsp.GetParameterFloat(4) == 5.0F, "audio DSP object stores compressor parameters");

		// Voice manager policy: 128 real / 1024 virtual.
		AudioVoiceManager voiceManager;
		voiceManager.Initialize();
		bool realOk = true;
		for (int i = 0; i < AudioVoiceManager::c_DefaultMaxRealVoices; ++i) {
			bool isReal = false;
			if (!voiceManager.AcquireVoice(true, &isReal) || !isReal) {
				realOk = false;
			}
		}
		bool virtualOk = true;
		for (int i = 0; i < AudioVoiceManager::c_DefaultMaxVirtualVoices; ++i) {
			bool isReal = true;
			if (!voiceManager.AcquireVoice(true, &isReal) || isReal) {
				virtualOk = false;
			}
		}
		bool isReal = true;
		const bool overflowRefused = !voiceManager.AcquireVoice(true, &isReal);
		Check(realOk && virtualOk && overflowRefused && voiceManager.GetRealVoiceCount() == AudioVoiceManager::c_DefaultMaxRealVoices && voiceManager.GetVirtualVoiceCount() == AudioVoiceManager::c_DefaultMaxVirtualVoices, "audio voice manager 128 real / 1024 virtual limits");
		voiceManager.ReleaseVoice(true);
		voiceManager.ReleaseVoice(false);
		Check(voiceManager.GetRealVoiceCount() == AudioVoiceManager::c_DefaultMaxRealVoices - 1 && voiceManager.GetVirtualVoiceCount() == AudioVoiceManager::c_DefaultMaxVirtualVoices - 1, "audio voice manager releases real and virtual voices");

		// Offline engine init/buses/listeners/channel playback.
		std::filesystem::path tempWav;
		{
			std::error_code ec;
			const std::string uniqueSuffix = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
			tempWav = std::filesystem::temp_directory_path(ec) / ("cccp_audio_selftest_" + uniqueSuffix + ".wav");
			if (ec) {
				tempWav = std::filesystem::path("cccp_audio_selftest_" + uniqueSuffix + ".wav");
			}
		}
		const bool wavWritten = WriteMinimalWavFile(tempWav);
		Check(wavWritten, "audio selftest writes temporary WAV fixture");

		AudioClip wavClip;
		std::string loadError;
		const bool clipLoaded = wavWritten && wavClip.LoadFromFile(tempWav.generic_string(), &loadError);
		Check(clipLoaded && wavClip.IsLoaded() && wavClip.GetFrameCount() > 0 && wavClip.GetChannels() == AudioClip::c_FixedChannels && wavClip.GetSampleRate() == AudioClip::c_FixedSampleRate, "audio decodes WAV fixture to stereo 48 kHz f32 PCM");
		Check(clipLoaded && wavClip.GetLengthInMilliseconds() > 80.0 && wavClip.GetLengthInMilliseconds() < 120.0 && wavClip.GetMemorySizeInBytes() > 0, "audio clip length-ms and memory queries match WAV fixture");

		std::filesystem::path missingPath = tempWav;
		missingPath += ".missing";
		AudioClip missingClip;
		std::string missingError;
		Check(!missingClip.LoadFromFile(missingPath.generic_string(), &missingError) && !missingError.empty(), "audio invalid/missing clip returns failure with error string");

		AudioEngine engine;
		const bool engineInitialized = engine.Initialize(true);
		Check(engineInitialized && engine.IsInitialized() && engine.IsUsingNullDevice() && engine.GetSampleRate() == 48000 && engine.GetChannels() == 2, "audio engine initializes offline with noDevice at stereo 48 kHz");

		if (engineInitialized) {
			AudioDsp* compressor = engine.GetSfxCompressorDsp();
			AudioDsp* limiter = engine.GetMasterLimiterDsp();
			AudioDsp* muffle = engine.GetMusicMuffleDsp();
			Check(compressor && compressor->GetParameterFloat(0) == -10.0F && compressor->GetParameterFloat(1) == 3.0F && compressor->GetParameterFloat(2) == 180.0F && compressor->GetParameterFloat(3) == 250.0F && compressor->GetParameterFloat(4) == 5.0F, "audio engine sets SFX compressor parameters (-10 dB, ratio 3, 180 ms/250 ms, +5 dB)");
			Check(limiter && limiter->IsValid() && muffle && muffle->GetParameterFloat(1) == 22000.0F, "audio engine exposes limiter and music muffle DSP setup");
			engine.SetMusicMuffled(true);
			Check(engine.IsMusicMuffled() && muffle && muffle->GetParameterFloat(1) == 1000.0F, "audio engine music muffle switches lowpass to 1000 Hz");
			engine.SetMusicMuffled(false);

			engine.SetMasterVolume(0.75F);
			engine.SetMasterMuted(true);
			const bool masterOk = engine.GetMasterVolume() == 0.75F && engine.IsMasterMuted();
			engine.SetMasterMuted(false);
			engine.SetBusVolume(AudioBus::SFX, 0.5F);
			engine.SetBusMuted(AudioBus::UI, true);
			engine.SetBusPitch(AudioBus::Music, 1.5F);
			const bool busesOk = engine.GetBusVolume(AudioBus::SFX) == 0.5F && engine.IsBusMuted(AudioBus::UI) && engine.GetBusPitch(AudioBus::Music) == 1.5F;
			engine.SetBusMuted(AudioBus::UI, false);
			Check(masterOk && busesOk, "audio engine master and SFX/UI/Music bus volume/mute/pitch state");

			engine.SetNumListeners(4);
			const bool listenersMax = engine.GetNumListeners() == 4;
			engine.SetListenerPosition(0, 100.0F, 200.0F, 0.0F);
			engine.SetNumListeners(0);
			Check(listenersMax && engine.GetNumListeners() == 1, "audio engine listener count clamps to 1..4");

			if (clipLoaded) {
				AudioChannel* channel = engine.AllocateChannel(&wavClip, AudioBus::SFX, 128, 0);
				Check(channel != nullptr, "audio engine allocates channel for decoded clip");
				if (channel) {
					const int channelIndex = channel->GetIndex();
					int totalPlaying = 0;
					int realPlaying = 0;
					const bool countsOk = engine.GetPlayingChannelCount(&totalPlaying, &realPlaying) && totalPlaying == 1 && realPlaying == 1;
					channel->SetVolume(0.5F);
					channel->SetPitch(1.25F);
					channel->SetPan(0.25F);
					channel->SetPosition(10.0F, 20.0F, 0.0F);
					channel->Set3DLevel(0.5F);
					channel->SetMinMaxDistance(100.0F, 10000.0F);
					const bool propsOk = countsOk && channel->GetVolume() == 0.5F && channel->GetPitch() == 1.25F && channel->GetPan() == 0.25F && channel->Get3DLevel() == 0.5F && channel->GetMinDistance() == 100.0F;
					channel->Start();
					channel->FadeOut(20);
					bool reachedEnd = false;
					for (int update = 0; update < 180 && !reachedEnd; ++update) {
						for (int endedIndex: engine.Update()) {
							if (endedIndex == channelIndex) {
								reachedEnd = true;
							}
						}
					}
					Check(propsOk && reachedEnd && channel->IsEnded(), "audio channel property setters and finite playback reaches END");
					engine.ReleaseChannel(channelIndex);
				}

				AudioChannel* loopChannel = engine.AllocateChannel(&wavClip, AudioBus::SFX, 128, 1);
				Check(loopChannel != nullptr && loopChannel->GetLoopCount() == 1, "audio channel loop count is stored");
				if (loopChannel) {
					const int loopIndex = loopChannel->GetIndex();
					loopChannel->Start();
					// loopCount 1 plays twice: ~0.2 s, should advance via offline updates.
					bool loopEnded = false;
					for (int update = 0; update < 240 && !loopEnded; ++update) {
						for (int endedIndex: engine.Update()) {
							if (endedIndex == loopIndex) {
								loopEnded = true;
							}
						}
					}
					Check(loopEnded, "audio channel finite loop count restarts and ends naturally");
					engine.ReleaseChannel(loopIndex);
				}

				// Bus groups and channels must not be spatialized: a distant listener must not silence them.
				engine.SetMasterMuted(false);
				engine.SetMasterVolume(1.0F);
				engine.SetBusMuted(AudioBus::SFX, false);
				engine.SetBusVolume(AudioBus::SFX, 1.0F);
				engine.SetNumListeners(1);
				engine.SetListenerPosition(0, 1000000.0F, 1000000.0F, 0.0F);
				float distantPeak = 0.0F;
				AudioChannel* distantChannel = engine.AllocateChannel(&wavClip, AudioBus::SFX, 128, 0);
				if (distantChannel) {
					distantChannel->SetVolume(1.0F);
					distantChannel->Start();
					for (int update = 0; update < 4; ++update) {
						engine.Update();
						distantPeak = std::max(distantPeak, engine.GetLastOfflineRenderPeak());
					}
					Check(distantPeak > 0.01F, "audio bus and channel output stays audible with listener far from origin");
					engine.ReleaseChannel(distantChannel->GetIndex());
				} else {
					Check(false, "audio bus and channel output stays audible with listener far from origin");
				}
				engine.SetListenerPosition(0, 0.0F, 0.0F, 0.0F);

				// Allocate past the 128 real-voice limit to exercise virtual voices and their retirement.
				const int overloadCount = AudioVoiceManager::c_DefaultMaxRealVoices + 4;
				std::vector<int> overloadedChannels;
				std::vector<int> virtualChannels;
				for (int i = 0; i < overloadCount; ++i) {
					AudioChannel* overloadChannel = engine.AllocateChannel(&wavClip, AudioBus::SFX, 128, 0);
					if (!overloadChannel) {
						break;
					}
					overloadChannel->SetVolume(1.0F);
					if (!overloadChannel->Start()) {
						engine.ReleaseChannel(overloadChannel->GetIndex());
						break;
					}
					overloadedChannels.push_back(overloadChannel->GetIndex());
					if (!overloadChannel->IsReal()) {
						virtualChannels.push_back(overloadChannel->GetIndex());
					}
				}
				int virtualEnded = 0;
				int overloadReleased = 0;
				for (int update = 0; update < 60 && overloadReleased < static_cast<int>(overloadedChannels.size()); ++update) {
					for (int endedIndex: engine.Update()) {
						if (std::find(virtualChannels.begin(), virtualChannels.end(), endedIndex) != virtualChannels.end()) {
							virtualEnded++;
						}
						if (engine.GetChannel(endedIndex)) {
							engine.ReleaseChannel(endedIndex);
							overloadReleased++;
						}
					}
				}
				int remainingTotal = -1;
				int remainingReal = -1;
				const bool remainingCountsOk = engine.GetPlayingChannelCount(&remainingTotal, &remainingReal) && remainingTotal == 0 && remainingReal == 0;
				const bool virtualChannelsOk = !virtualChannels.empty() && virtualEnded == static_cast<int>(virtualChannels.size());
				Check(virtualChannelsOk && overloadReleased == static_cast<int>(overloadedChannels.size()) && overloadReleased == overloadCount && remainingCountsOk && engine.GetAllocatedChannelCount() == 0,
				      "virtual audio channels advance engine updates, end, and release their voice slots");
				for (int remainingIndex: engine.GetAllocatedChannelIndices()) {
					engine.ReleaseChannel(remainingIndex);
				}
			}

			engine.StopAll();
			engine.Shutdown();
		}
		Check(!engine.IsInitialized(), "audio engine shuts down cleanly");

		// Headless AudioMan mode: noDevice without offline PCM rendering; real channels advance with
		// deterministic software timing and never report a render peak.
		if (clipLoaded) {
			AudioEngine softwareEngine;
			const bool softwareInitialized = softwareEngine.Initialize(true, false);
			Check(softwareInitialized && softwareEngine.IsUsingNullDevice() && !softwareEngine.IsOfflineRenderingEnabled(), "audio engine initializes headless software-timed mode without offline rendering");
			if (softwareInitialized) {
				float softwarePeak = 0.0F;
				AudioChannel* softwareChannel = softwareEngine.AllocateChannel(&wavClip, AudioBus::SFX, 128, 0);
				bool softwareEnded = false;
				if (softwareChannel) {
					const int softwareIndex = softwareChannel->GetIndex();
					softwareChannel->Start();
					for (int update = 0; update < 30 && !softwareEnded; ++update) {
						for (int endedIndex: softwareEngine.Update()) {
							if (endedIndex == softwareIndex) {
								softwareEnded = true;
							}
						}
						softwarePeak = std::max(softwarePeak, softwareEngine.GetLastOfflineRenderPeak());
					}
					Check(softwareEnded && softwareChannel->IsEnded() && softwareChannel->IsReal() && softwareChannel->IsSoftwareTimed(), "audio software-timed real channel advances 800 frames per update and reaches END");
					softwareEngine.ReleaseChannel(softwareIndex);
				} else {
					Check(false, "audio software-timed real channel advances 800 frames per update and reaches END");
				}

				AudioChannel* infiniteChannel = softwareEngine.AllocateChannel(&wavClip, AudioBus::SFX, 128, -1);
				if (infiniteChannel) {
					const int infiniteIndex = infiniteChannel->GetIndex();
					infiniteChannel->Start();
					bool infiniteEndedEarly = false;
					for (int update = 0; update < 120; ++update) {
						for (int endedIndex: softwareEngine.Update()) {
							if (endedIndex == infiniteIndex) {
								infiniteEndedEarly = true;
							}
						}
						softwarePeak = std::max(softwarePeak, softwareEngine.GetLastOfflineRenderPeak());
					}
					const bool infiniteStillPlaying = infiniteChannel->IsPlaying() && !infiniteChannel->IsEnded();
					bool infiniteStoppedEnded = false;
					infiniteChannel->Stop();
					for (int endedIndex: softwareEngine.Update()) {
						if (endedIndex == infiniteIndex) {
							infiniteStoppedEnded = true;
						}
					}
					Check(!infiniteEndedEarly && infiniteStillPlaying && infiniteStoppedEnded && softwarePeak == 0.0F, "audio software-timed infinite loop stays active until stopped with no render peak");
					softwareEngine.ReleaseChannel(infiniteIndex);
				} else {
					Check(false, "audio software-timed infinite loop stays active until stopped with no render peak");
				}
				softwareEngine.StopAll();
				softwareEngine.Shutdown();
			}
		}

		std::error_code removeError;
		std::filesystem::remove(tempWav, removeError);

		// Decode existing Data fixtures when present (repo/package tree).
		const std::filesystem::path workingDir(System::GetWorkingDirectory());
		const std::array<std::filesystem::path, 3> fixturePaths = {
		    workingDir / "Data/Base.rte/Sounds/Plopp1.flac",
		    workingDir / "Data/Browncoats.rte/Scenes/Sounds/Ambience/RefineryAmbienceInt9.ogg",
		    workingDir / "Data/MuIlaak.rte/Shared/Gear/LaakJetpack/Sounds/LaakJetpackStart1.mp3"};
		const std::array<const char*, 3> fixtureNames = {"FLAC", "OGG/Vorbis", "MP3"};
		for (size_t i = 0; i < fixturePaths.size(); ++i) {
			if (!std::filesystem::exists(fixturePaths[i])) {
				std::cout << "[selftest] SKIP audio " << fixtureNames[i] << " fixture not present\n";
				continue;
			}
			AudioClip clip;
			std::string error;
			const bool loaded = clip.LoadFromFile(fixturePaths[i].generic_string(), &error);
			Check(loaded && clip.IsLoaded() && clip.GetLengthInMilliseconds() > 0.0, std::string("audio decodes ") + fixtureNames[i] + " fixture");
		}

		// Shared clip cache through ContentFile (when audio is enabled and the Base fixture exists).
		const std::filesystem::path baseFlacPath = workingDir / "Data/Base.rte/Sounds/Plopp1.flac";
		if (!g_AudioMan.IsAudioEnabled()) {
			std::cout << "[selftest] SKIP ContentFile audio clip cache check (audio disabled)\n";
		} else if (!std::filesystem::exists(baseFlacPath)) {
			std::cout << "[selftest] SKIP ContentFile audio clip cache check (Base fixture not present)\n";
		} else {
			ContentFile soundFile("Base.rte/Sounds/Plopp1.flac");
			AudioClip* firstClip = soundFile.GetAsSound(false);
			AudioClip* secondClip = soundFile.GetAsSound(false);
			Check(firstClip != nullptr && firstClip == secondClip && firstClip->IsLoaded() && firstClip->GetLengthInMilliseconds() > 0.0, "ContentFile shared audio clip cache returns the same clip instance");
		}
	}

} // namespace

bool SelfTest::Run() {
	s_AllPassed = true;
	std::cout << "[selftest] Starting 16-player/16-color/16-team self-test\n";
	CheckPlayersAndTeams();
	CheckColorTable();
	CheckLowestFreeColor();
	CheckSlotModel();
	CheckActivityRoundTrip();
	CheckShaderPreprocessing();
	CheckAudioBackend();
	std::cout << "[selftest] " << (s_AllPassed ? "ALL CHECKS PASSED" : "FAILED") << "\n";
	return s_AllPassed;
}
