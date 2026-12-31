/*          ______   ______   ______  ______  ______  __  __       ______   ______   __    __   __    __   ______   __   __   _____
           /\  ___\ /\  __ \ /\  == \/\__  _\/\  ___\/\_\_\_\     /\  ___\ /\  __ \ /\ "-./  \ /\ "-./  \ /\  __ \ /\ "-.\ \ /\  __-.
           \ \ \____\ \ \/\ \\ \  __<\/_/\ \/\ \  __\\/_/\_\/_    \ \ \____\ \ \/\ \\ \ \-./\ \\ \ \-./\ \\ \  __ \\ \ \-.  \\ \ \/\ \
            \ \_____\\ \_____\\ \_\ \_\ \ \_\ \ \_____\/\_\/\_\    \ \_____\\ \_____\\ \_\ \ \_\\ \_\ \ \_\\ \_\ \_\\ \_\\"\_\\ \____-
             \/_____/ \/_____/ \/_/ /_/  \/_/  \/_____/\/_/\/_/     \/_____/ \/_____/ \/_/  \/_/ \/_/  \/_/ \/_/\/_/ \/_/ \/_/ \/____/
   ______   ______   __    __   __    __   __  __   __   __   __   ______  __  __       ______  ______   ______      __   ______   ______   ______
  /\  ___\ /\  __ \ /\ "-./  \ /\ "-./  \ /\ \/\ \ /\ "-.\ \ /\ \ /\__  _\/\ \_\ \     /\  == \/\  == \ /\  __ \    /\ \ /\  ___\ /\  ___\ /\__  _\
  \ \ \____\ \ \/\ \\ \ \-./\ \\ \ \-./\ \\ \ \_\ \\ \ \-.  \\ \ \\/_/\ \/\ \____ \    \ \  _-/\ \  __< \ \ \/\ \  _\_\ \\ \  __\ \ \ \____\/_/\ \/
   \ \_____\\ \_____\\ \_\ \ \_\\ \_\ \ \_\\ \_____\\ \_\\"\_\\ \_\  \ \_\ \/\_____\    \ \_\   \ \_\ \_\\ \_____\/\_____\\ \_____\\ \_____\  \ \_\
    \/_____/ \/_____/ \/_/  \/_/ \/_/  \/_/ \/_____/ \/_/ \/_/ \/_/   \/_/  \/_____/     \/_/    \/_/ /_/ \/_____/\/_____/ \/_____/ \/_____/   \/_/

/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\/////\\\\\*/

/// <summary>
/// Main driver implementation of the Retro Terrain Engine.
/// Data Realms, LLC - http://www.datarealms.com
/// Cortex Command Multiplatform - created and maintained by Zarrakun (EgorKonstrukt) - https://github.com/EgorKonstrukt/Cortex-Command-Multiplatform
/// Cortex Command Community Project - https://github.com/cortex-command-community
/// Cortex Command Community Project Discord - https://discord.gg/TSU6StNQUG
/// </summary>

#include "allegro.h"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>

#include "GUI.h"
#include "GUIInputWrapper.h"
#include "AllegroScreen.h"
#include "AllegroBitmap.h"

#include "MainMenuGUI.h"
#include "ScenarioGUI.h"
#include "PauseMenuGUI.h"
#include "TitleScreen.h"
#include "LoadingScreen.h"

#include "MenuMan.h"
#include "ConsoleMan.h"
#include "SettingsMan.h"
#include "PresetMan.h"
#include "UInputMan.h"
#include "PerformanceMan.h"
#include "FrameMan.h"
#include "PostProcessMan.h"
#include "SceneMan.h"
#include "MetaMan.h"
#include "WindowMan.h"
#include "GLResourceMan.h"
#include "CameraMan.h"
#include "ActivityMan.h"
#include "PrimitiveMan.h"
#include "ThreadMan.h"
#include "LuaMan.h"
#include "MusicMan.h"
#include "System.h"
#include "DeterminismChecker.h"
#include "InputScript.h"
#include "SelfTest.h"
#include "NetSelfTest.h"
#include "SimConfig.h"
#include "MultiplayerMan.h"
#include "NetGameActivity.h"

#include "RenderTarget.h"
#include "Profiler.h"
#include "tracy/Tracy.hpp"

#include "imgui_impl_sdl3.h"

#ifdef _WIN32
#include "windows.h"
#endif

#ifdef __ANDROID__
#include <SDL3/SDL_main.h>
#include "AndroidStorage.h"
#endif

#ifndef __ANDROID__
extern "C" {
FILE __iob_func[3] = {*stdin, *stdout, *stderr};
}
#endif

#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>

using namespace RTE;

/// <summary>
/// The number of simulation updates to quit after, as set by command-line argument. Negative means to keep going.
/// </summary>
static long long s_SimUpdatesToQuitAfter = -1;

/// <summary>
/// Whether to quit once the Activity is over, as set by command-line argument.
/// </summary>
static bool s_QuitWhenActivityOver = false;

/// <summary>
/// Scripted per-tick input driver, loaded from the -input-script command-line argument.
/// </summary>
static InputScript s_InputScript;

/// <summary>
/// Whether the -seed command-line argument was supplied.
/// </summary>
static bool s_SeedSpecified = false;

/// <summary>
/// Whether the headless -selftest command-line hook was requested.
/// </summary>
static bool s_SelfTest = false;

/// <summary>
/// Whether the headless -netselftest command-line hook was requested.
/// </summary>
static bool s_NetSelfTest = false;

/// <summary>
/// Optional file path written when this process reaches the end of main (used by the Android determinism harness).
/// </summary>
static std::string s_CompletionMarkerPath;

/// <summary>
/// Direct-IP lockstep networking launch configuration parsed from early command-line arguments.
/// </summary>
static NetLaunchConfig s_NetConfig;

/// <summary>
/// Whether launching the network Activity failed in the main loop.
/// </summary>
static bool s_NetActivityStartFailed = false;

/// <summary>
/// Whether the user requested cancel/back while a direct-IP network session was waiting pre-match (Phase 6 replaces this with the lobby).
/// </summary>
static bool s_NetCancelRequested = false;

/// <summary>
/// Parses a bounded unsigned integer command-line value.
/// </summary>
static bool ParseUnsignedArgument(const std::string& text, uint32_t minValue, uint32_t maxValue, uint32_t& outValue) {
	if (text.empty()) {
		return false;
	}
	uint32_t value = 0;
	const char* begin = text.data();
	const char* end = begin + text.size();
	const auto result = std::from_chars(begin, end, value, 10);
	if (result.ec != std::errc() || result.ptr != end || value < minValue || value > maxValue) {
		return false;
	}
	outValue = value;
	return true;
}

/// <summary>
/// Initializes all the essential managers.
/// </summary>
void InitializeManagers() {
	{
		PROFILE_SCOPE("Managers Construct");
		ThreadMan::Construct();
		TimerMan::Construct();
		PresetMan::Construct();
		SettingsMan::Construct();
		WindowMan::Construct();
		GLResourceMan::Construct();
		LuaMan::Construct();
		FrameMan::Construct();
		PerformanceMan::Construct();
		PostProcessMan::Construct();
		PrimitiveMan::Construct();
		AudioMan::Construct();
		GUISound::Construct();
		MusicMan::Construct();
		UInputMan::Construct();
		ConsoleMan::Construct();
		SceneMan::Construct();
		MovableMan::Construct();
		MetaMan::Construct();
		MenuMan::Construct();
		CameraMan::Construct();
		ActivityMan::Construct();
		MultiplayerMan::Construct();
		LoadingScreen::Construct();
	}

	if (s_InputScript.IsLoaded()) {
		// Enter injected mode before UInputMan::Initialize so it does not even snapshot boot keyboard/gamepad hardware.
		g_UInputMan.SetInputFrameSource(UInputMan::InputFrameSource::InjectedFrames);
	}

	{
		PROFILE_SCOPE("g_ThreadMan Initialize");
		g_ThreadMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_SettingsMan Initialize");
		g_SettingsMan.Initialize();
	}
	{
		PROFILE_SCOPE("Prepare SimConfig for Launch");
		SimConfig::PrepareForLaunch(DeterminismChecker::IsActive() || s_InputScript.IsLoaded() || s_SeedSpecified || s_NetConfig.Enabled);
	}
	{
		PROFILE_SCOPE("g_WindowMan Initialize");
		g_WindowMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_GLResourceMan Initialize");
		g_GLResourceMan.Initialize();
	}

	{
		PROFILE_SCOPE("g_LuaMan Initialize");
		g_LuaMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_TimerMan Initialize");
		g_TimerMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_FrameMan Initialize");
		g_FrameMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_PostProcessMan Initialize");
		g_PostProcessMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_PerformanceMan Initialize");
		g_PerformanceMan.Initialize();
	}

	if (g_AudioMan.Initialize()) {
		g_GUISound.Initialize();
		g_MusicMan.Initialize();
	}

	{
		PROFILE_SCOPE("g_UInputMan Initialize");
		g_UInputMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_ConsoleMan Initialize");
		g_ConsoleMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_SceneMan Initialize");
		g_SceneMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_MovableMan Initialize");
		g_MovableMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_MetaMan Initialize");
		g_MetaMan.Initialize();
	}
	{
		PROFILE_SCOPE("g_MenuMan Initialize");
		g_MenuMan.Initialize();
	}

	// Overwrite Settings.ini after all the managers are created to fully populate the file. Up until this moment Settings.ini is populated only with minimal required properties to run.
	// If Settings.ini already exists and is fully populated, this will deal with overwriting it to apply any overrides performed by the managers at boot (e.g resolution validation).
	if (g_SettingsMan.SettingsNeedOverwrite()) {
		g_SettingsMan.UpdateSettingsFile();
	}
}

/// <summary>
/// Destroys all the managers and frees all loaded data before termination.
/// </summary>
void DestroyManagers() {
	g_MultiplayerMan.Destroy();
	g_MetaMan.Destroy();
	g_PerformanceMan.Destroy();
	g_MovableMan.Destroy();
	g_SceneMan.Destroy();
	g_ActivityMan.Destroy();
	g_GUISound.Destroy();
	g_AudioMan.Destroy();
	g_MusicMan.Destroy();
	g_PresetMan.Destroy();
	g_UInputMan.Destroy();
	g_PostProcessMan.Destroy();
	g_FrameMan.Destroy();
	g_TimerMan.Destroy();
	g_LuaMan.Destroy();
	ContentFile::FreeAllLoaded();
	g_ConsoleMan.Destroy();
	g_GLResourceMan.Destroy();
	g_WindowMan.Destroy();

#ifdef DEBUG_BUILD
	Entity::ClassInfo::DumpPoolMemoryInfo(Writer("MemCleanupInfo.txt"));
#endif
}

/// <summary>
/// Handling of the command-line arguments that affect how the managers are initialized, so have to be dealt with before that happens.
/// </summary>
/// <param name="argCount">Argument count.</param>
/// <param name="argValue">Argument values.</param>
void HandleEarlyMainArgs(int argCount, char** argValue) {
	auto missingValue = [](const std::string& arg) {
		std::cerr << "Missing value for command-line argument '" << arg << "'" << std::endl;
		std::exit(EXIT_FAILURE);
	};

	// Skip the first argument because it's always the executable path/name
	for (int i = 1; i < argCount; ++i) {
		const std::string currentArg = argValue[i];
		const bool lastArg = i + 1 == argCount;

		if (currentArg == "-headless") {
			System::EnableHeadlessMode();
		} else if (currentArg == "-selftest") {
			s_SelfTest = true;
		} else if (currentArg == "-netselftest") {
			s_NetSelfTest = true;
			System::EnableHeadlessMode();
		} else if (currentArg == "-net-host") {
			if (s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Client)) {
				std::cerr << "Cannot combine -net-host and -net-join" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Enabled = true;
			s_NetConfig.Mode = static_cast<uint8_t>(MultiplayerMan::Mode::Host);
			if (!lastArg && !argValue[i + 1][0]) {
				missingValue(currentArg);
			}
			if (!lastArg) {
				uint32_t port = 0;
				if (ParseUnsignedArgument(argValue[i + 1], 1, 65535, port)) {
					s_NetConfig.Port = static_cast<uint16_t>(port);
					s_NetConfig.HostPortExplicit = true;
					++i;
				}
			}
		} else if (currentArg == "-net-join") {
			if (lastArg) {
				missingValue(currentArg);
			}
			if (s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Host)) {
				std::cerr << "Cannot combine -net-host and -net-join" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Enabled = true;
			s_NetConfig.Mode = static_cast<uint8_t>(MultiplayerMan::Mode::Client);
			s_NetConfig.JoinHostPort = argValue[++i];
		} else if (currentArg == "-net-port") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t port = 0;
			if (!ParseUnsignedArgument(argValue[++i], 1, 65535, port)) {
				std::cerr << "Invalid value for -net-port (expected 1..65535)" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Port = static_cast<uint16_t>(port);
		} else if (currentArg == "-net-slots") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t slots = 0;
			if (!ParseUnsignedArgument(argValue[++i], 2, 16, slots)) {
				std::cerr << "Invalid value for -net-slots (expected 2..16)" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Slots = static_cast<uint8_t>(slots);
		} else if (currentArg == "-net-humans") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t humans = 0;
			if (!ParseUnsignedArgument(argValue[++i], 2, 16, humans)) {
				std::cerr << "Invalid value for -net-humans (expected 2..16)" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Humans = static_cast<uint8_t>(humans);
		} else if (currentArg == "-net-name") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_NetConfig.PlayerName = argValue[++i];
		} else if (currentArg == "-net-activity") {
			if (i + 3 >= argCount) {
				missingValue(currentArg);
			}
			s_NetConfig.ActivityType = argValue[i + 1];
			s_NetConfig.ActivityName = argValue[i + 2];
			s_NetConfig.ScenarioName = argValue[i + 3];
			i += 3;
		} else if (currentArg == "-net-join-timeout-ms") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t timeoutMs = 0;
			if (!ParseUnsignedArgument(argValue[++i], 100, 600000, timeoutMs)) {
				std::cerr << "Invalid value for -net-join-timeout-ms" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.JoinTimeoutMs = timeoutMs;
		} else if (currentArg == "-profile") {
			Profiler::Instance().SetEnabled(true);
		} else if (currentArg == "-profile-report" || currentArg == "-profile-csv" || currentArg == "-determinism-record" || currentArg == "-determinism-verify" || currentArg == "-seed" || currentArg == "-input-script" || currentArg == "-completion-marker") {
			if (lastArg) {
				missingValue(currentArg);
			}
			const std::string value = argValue[++i];
			if (currentArg == "-profile-report") {
				Profiler::Instance().SetReportPath(value);
				Profiler::Instance().SetEnabled(true);
			} else if (currentArg == "-profile-csv") {
				Profiler::Instance().SetCsvPath(value);
				Profiler::Instance().SetEnabled(true);
			} else if (currentArg == "-determinism-record") {
				DeterminismChecker::StartRecording(value);
			} else if (currentArg == "-determinism-verify") {
				DeterminismChecker::StartVerifying(value);
			} else if (currentArg == "-seed") {
				SetRNGSeedOffset(static_cast<uint32_t>(std::atoll(value.c_str())));
				s_SeedSpecified = true;
			} else if (currentArg == "-input-script") {
				std::string error;
				if (!s_InputScript.LoadFromFile(value, &error)) {
					std::cerr << "Failed to load input script \"" << value << "\": " << error << std::endl;
					std::exit(EXIT_FAILURE);
				}
			} else if (currentArg == "-completion-marker") {
				s_CompletionMarkerPath = value;
			}
		}
	}
}

/// <summary>
/// Command-line argument handling.
/// </summary>
/// <param name="argCount">Argument count.</param>
/// <param name="argValue">Argument values.</param>
void HandleMainArgs(int argCount, char** argValue) {
	// Discard the first argument because it's always the executable path/name
	argCount--;
	argValue++;
	if (argCount == 0) {
		return;
	}
	bool launchModeSet = false;
	bool singleModuleSet = false;

	for (int i = 0; i < argCount;) {
		std::string currentArg = argValue[i];
		bool lastArg = i + 1 == argCount;

		if (currentArg == "-cout") {
			System::EnableLoggingToCLI();
		}

		if (currentArg == "-ext-validate") {
			System::EnableExternalModuleValidationMode();
		}

		if (!lastArg && !singleModuleSet && currentArg == "-module") {
			std::string moduleToLoad = argValue[++i];
			if (moduleToLoad.find(System::GetModulePackageExtension()) == moduleToLoad.length() - System::GetModulePackageExtension().length()) {
				g_PresetMan.SetSingleModuleToLoad(moduleToLoad);
				singleModuleSet = true;
			}
		}
		if (!lastArg && currentArg == "-sim-updates") {
			s_SimUpdatesToQuitAfter = std::atoll(argValue[++i]);
		}
		if (currentArg == "-quit-when-over") {
			s_QuitWhenActivityOver = true;
		}
		if (!launchModeSet) {
			if (!lastArg && currentArg == "-editor") {
				g_ActivityMan.SetEditorToLaunch(argValue[++i]);
				launchModeSet = true;
			} else if (!lastArg && currentArg == "-save") {
				g_ActivityMan.SetSaveGameToLaunch(argValue[++i]);
				launchModeSet = true;
			} else if (i + 3 < argCount && currentArg == "-activity") {
				g_ActivityMan.SetActivityToLaunch(argValue[i + 1], argValue[i + 2], argValue[i + 3]);
				i += 3;
				launchModeSet = true;
			}
		}
		++i;
	}
	if (launchModeSet) {
		g_SettingsMan.SetSkipIntro(true);
	}
}

/// <summary>
/// Polls the SDL event queue and passes events to be handled by the relevant managers.
/// </summary>
void PollSDLEvents() {
	SDL_Event sdlEvent;
	while (SDL_PollEvent(&sdlEvent)) {
		switch (sdlEvent.type) {
			case SDL_EVENT_QUIT:
				System::SetQuit(true);
				return;
			case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
				System::SetQuit(true);
				return;
			case SDL_EVENT_KEY_DOWN:
				if (sdlEvent.key.key == SDLK_ESCAPE && g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsMatchRunning()) {
					s_NetCancelRequested = true;
				}
				g_UInputMan.HandleInputEvent(sdlEvent);
				break;
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
				if (sdlEvent.gbutton.button == SDL_GAMEPAD_BUTTON_BACK && g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsMatchRunning()) {
					s_NetCancelRequested = true;
				}
				g_UInputMan.HandleInputEvent(sdlEvent);
				break;
			case SDL_EVENT_KEY_UP:
			case SDL_EVENT_TEXT_INPUT:
			case SDL_EVENT_MOUSE_MOTION:
			case SDL_EVENT_MOUSE_BUTTON_UP:
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_WHEEL:
			case SDL_EVENT_GAMEPAD_AXIS_MOTION:
			case SDL_EVENT_GAMEPAD_BUTTON_UP:
			case SDL_EVENT_JOYSTICK_AXIS_MOTION:
			case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
			case SDL_EVENT_JOYSTICK_BUTTON_UP:
			case SDL_EVENT_JOYSTICK_ADDED:
			case SDL_EVENT_JOYSTICK_REMOVED:
				g_UInputMan.HandleInputEvent(sdlEvent);
				break;
#ifdef __ANDROID__
			case SDL_EVENT_FINGER_DOWN:
			case SDL_EVENT_FINGER_MOTION:
			case SDL_EVENT_FINGER_UP:
			case SDL_EVENT_FINGER_CANCELED:
				g_UInputMan.HandleTouchEvent(sdlEvent);
				break;
#endif
			default:
				break;
		}
		ImGui_ImplSDL3_ProcessEvent(&sdlEvent);
		if (sdlEvent.type >= SDL_EVENT_WINDOW_FIRST && sdlEvent.type <= SDL_EVENT_WINDOW_LAST) {
			g_WindowMan.QueueWindowEvent(sdlEvent);
		}
	}
}

/// <summary>
/// Game menus loop.
/// </summary>
void RunMenuLoop() {
	// There's no one to use the menus when headless, so ending up here means there's nothing left to do.
	if (System::IsInHeadlessMode()) {
		System::SetQuit();
		return;
	}

	g_MenuMan.SetIsInMenuScreen(true);
	g_UInputMan.DisableKeys(false);
	g_UInputMan.TrapMousePos(false);

	while (!System::IsSetToQuit()) {
		g_WindowMan.ClearBackbuffer();
		PollSDLEvents();

		g_WindowMan.Update();

		g_UInputMan.Update();
		g_TimerMan.Update();
		g_TimerMan.UpdateSim();
		g_AudioMan.Update();
		g_MusicMan.Update();

		const bool uiScaleChanged = g_SettingsMan.ConsumeUIMenuScaleChanged();
		if (uiScaleChanged) {
			g_SettingsMan.SetReopenSettingsAfterUIReload(true);
		}
		if (g_WindowMan.ResolutionChanged() || uiScaleChanged) {
			g_MenuMan.Reinitialize();
			g_ConsoleMan.Destroy();
			g_ConsoleMan.Initialize();
			g_LoadingScreen.CreateLoadingSplash();
			g_WindowMan.CompleteResolutionChange();
		}

		if (g_MenuMan.Update()) {
			g_UInputMan.EndFrame();
			break;
		}

		g_ConsoleMan.Update();

		g_UInputMan.EndFrame();
		g_WindowMan.GetScreenBuffer()->Begin();
		g_MenuMan.Draw();
		g_ConsoleMan.Draw(g_FrameMan.GetBackBuffer32());
		g_WindowMan.GetScreenBuffer()->End();
		g_WindowMan.UploadFrame();
	}

	g_MenuMan.SetIsInMenuScreen(false);
}

/// <summary>
/// Game simulation loop.
/// </summary>
void RunGameLoop() {
	if (System::IsSetToQuit()) {
		return;
	}
	g_TimerMan.PauseSim(false);

	if (g_ActivityMan.ActivitySetToRestart()) {
		g_LoadingScreen.DrawLoadingSplash();
		g_WindowMan.UploadFrame();
		if (!g_ActivityMan.RestartActivity()) {
			// This doesn't work.
			// Somewhat related to https://github.com/cortex-command-community/Cortex-Command-Community-Project-Source/issues/472
			// Deal with later.
			// g_MenuMan.GetTitleScreen()->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeIn);
		}
	}

	long long updateStartTime = 0;
	long long updateTotalTime = 0;
	long long updateEndAndDrawStartTime = 0;
	long long drawStartTime = 0;
	long long drawTotalTime = 0;

	if (s_InputScript.IsLoaded()) {
		g_UInputMan.SetInputFrameSource(UInputMan::InputFrameSource::InjectedFrames);
	}

	while (!System::IsSetToQuit()) {
		PROFILE_SCOPE("Game Loop");

		bool serverUpdated = false;
		updateStartTime = g_TimerMan.GetAbsoluteTime();

		PollSDLEvents();
		g_WindowMan.Update();
		// Nothing gets drawn to the backbuffer when headless, so there's nothing to clear from it either.
		if (!System::IsInHeadlessMode()) {
			g_WindowMan.ClearBackbuffer();
		}

		g_TimerMan.Update();

		const bool netMode = g_MultiplayerMan.IsNetRequested();
		bool netQuitRequested = false;
		if (netMode) {
			if (s_NetCancelRequested && !g_MultiplayerMan.IsMatchRunning()) {
				std::cerr << "NET: cancelled before match start" << std::endl;
				if (auto* netActivity = dynamic_cast<NetGameActivity*>(g_ActivityMan.GetActivity())) {
					netActivity->EndForNetworkFault();
				}
				System::SetQuit();
				netQuitRequested = true;
			}
			if (!netQuitRequested) {
				g_MultiplayerMan.Poll();
				std::string activityType;
				std::string activityName;
				if (g_MultiplayerMan.ConsumeStartActivityRequest(activityType, activityName)) {
					if (!g_ActivityMan.IsInActivity()) {
						if (g_ActivityMan.StartActivity(activityType, activityName) < 0) {
							std::cerr << "NET ERROR: failed to start activity '" << activityType << "' '" << activityName << "'" << std::endl;
							g_ConsoleMan.PrintString("NET ERROR: failed to start activity '" + activityType + "' '" + activityName + "'");
							g_ConsoleMan.SetEnabled(true);
							s_NetActivityStartFailed = true;
							System::SetQuit();
							netQuitRequested = true;
						}
					}
				}
				if (!netQuitRequested) {
					if (const auto* netActivity = dynamic_cast<const NetGameActivity*>(g_ActivityMan.GetActivity())) {
						const_cast<NetGameActivity*>(netActivity)->RefreshNetworkOverlay();
					}
					const MultiplayerMan::Status netStatus = g_MultiplayerMan.GetStatus();
					const bool netFault = netStatus.HostLost || netStatus.DesyncPaused || g_MultiplayerMan.HasFatalError();
					if (netFault) {
						if (auto* netActivity = dynamic_cast<NetGameActivity*>(g_ActivityMan.GetActivity())) {
							netActivity->EndForNetworkFault();
						}
						const char* reason = netStatus.HostLost ? "host_lost" : (netStatus.DesyncPaused ? "desync" : "fatal");
						if (System::IsInHeadlessMode()) {
							std::cerr << "NET: headless quit reason=" << reason << " tick=" << netStatus.DesyncTick << " detail=" << netStatus.ErrorDetail << std::endl;
						} else {
							const std::string message = "NET ERROR: " + (netStatus.ErrorDetail.empty() ? std::string(reason) : netStatus.ErrorDetail);
							std::cerr << message << std::endl;
							g_ConsoleMan.PrintString(message);
							g_ConsoleMan.SetEnabled(true);
						}
						System::SetQuit();
						netQuitRequested = true;
					}
				}
			}
		}
		if (netQuitRequested) {
			break;
		}

		// Simulation update, as many times as the fixed update step allows in the span since last frame draw.
		while (g_TimerMan.TimeForSimUpdate()) {
			if (netMode) {
				if (!g_ActivityMan.IsInActivity() || !g_MultiplayerMan.IsTickReady()) {
					break;
				}
				if (!g_MultiplayerMan.BeginSimTick()) {
					break;
				}
			}

			ZoneScopedN("Simulation Update");
			PROFILE_SCOPE("Simulation Update");

			serverUpdated = false;

			{
				PROFILE_SCOPE("Performance Sample");
				g_PerformanceMan.NewPerformanceSample();
				g_PerformanceMan.UpdateMSPSU();
			}
			g_TimerMan.UpdateSim();

			if (!netMode && s_InputScript.IsLoaded()) {
				std::array<PlayerInputFrame, Players::MaxPlayerCount> scriptedFrames;
				s_InputScript.GetFramesForTick(g_TimerMan.GetSimUpdateCount(), scriptedFrames);
				g_UInputMan.SetInjectedInputFrames(scriptedFrames);
			}

			g_PerformanceMan.StartPerformanceMeasurement(PerformanceMan::SimTotal);

			g_LuaMan.Update();

			g_UInputMan.Update();

			g_FrameMan.Update();

			{
				PROFILE_SCOPE("Complete Queued MOID Drawings");
				g_MovableMan.CompleteQueuedMOIDDrawings();
			}

			g_ConsoleMan.Update();
			g_ActivityMan.Update();

			if (g_SceneMan.GetScene()) {
				g_SceneMan.GetScene()->Update();
			}

			g_LuaMan.ClearScriptTimings();
			g_MovableMan.Update();
			{
				PROFILE_SCOPE("Update Sorted Script Timings");
				if (g_PerformanceMan.IsShowingPerformanceStats()) {
					g_PerformanceMan.UpdateSortedScriptTimings(g_LuaMan.GetScriptTimings());
				}
			}

			{
				PROFILE_SCOPE("AudioMan Update");
				g_AudioMan.Update();
			}
			{
				PROFILE_SCOPE("MusicMan Update");
				g_MusicMan.Update();
			}

			{
				PROFILE_SCOPE("Late Update Global Scripts");
				g_ActivityMan.LateUpdateGlobalScripts();
			}

			// This is to support hot reloading entities in SceneEditorGUI. It's a bit hacky to put it in Main like this, but PresetMan has no update in which to clear the value, and I didn't want to set up a listener for the job.
			// It's in this spot to allow it to be set by UInputMan update and ConsoleMan update, and read from ActivityMan update.
			g_PresetMan.ClearReloadEntityPresetCalledThisUpdate();

			g_PerformanceMan.StopPerformanceMeasurement(PerformanceMan::SimTotal);
			if (netMode) {
				g_MultiplayerMan.OnSimTickCompleted();
			}
			{
				PROFILE_SCOPE("UInputMan EndFrame");
				g_UInputMan.EndFrame();
			}

			if (s_SimUpdatesToQuitAfter >= 0 && g_TimerMan.GetSimUpdateCount() >= s_SimUpdatesToQuitAfter) {
				System::SetQuit();
				break;
			}
			if (s_QuitWhenActivityOver && g_ActivityMan.GetActivity() && g_ActivityMan.GetActivity()->IsOver()) {
				System::SetQuit();
				break;
			}

			if (!g_ActivityMan.IsInActivity()) {
				g_TimerMan.PauseSim(true);

				if (!g_ActivityMan.ActivitySetToRestart()) {
					g_MenuMan.HandleTransitionIntoMenuLoop();
					RunMenuLoop();
				}
			}
			if (g_ActivityMan.ActivitySetToRestart()) {
				g_LoadingScreen.DrawLoadingSplash();
				g_WindowMan.UploadFrame();
				if (!g_ActivityMan.RestartActivity()) {
					break;
				}
			}
			if (g_ActivityMan.ActivitySetToResume()) {
				g_ActivityMan.ResumeActivity();
				g_PerformanceMan.ResetSimUpdateTimer();
				updateStartTime = g_TimerMan.GetAbsoluteTime();
			}
		}

		updateEndAndDrawStartTime = g_TimerMan.GetAbsoluteTime();
		updateTotalTime = updateEndAndDrawStartTime - updateStartTime;
		drawStartTime = updateEndAndDrawStartTime;

		if (!System::IsInHeadlessMode()) {
			PROFILE_SCOPE("Draw Frame");
			g_FrameMan.Draw();
			g_WindowMan.DrawPostProcessBuffer();
			g_WindowMan.UploadFrame();
		}

		drawTotalTime = g_TimerMan.GetAbsoluteTime() - drawStartTime;
		g_PerformanceMan.UpdateMSPF(updateTotalTime, drawTotalTime);

		if (Profiler::Instance().IsEnabled()) {
			Profiler::Instance().RecordFrame(static_cast<uint64_t>(g_TimerMan.GetAbsoluteTime() - updateStartTime) * 1000);
		}

		if (netMode && System::IsInHeadlessMode() && !g_MultiplayerMan.IsTickReady()) {
			// Avoid busy-spinning while waiting for a lockstep bundle/handshake; simulation ticks stay gated.
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
}

/// <summary>
/// Self-invoking lambda that installs exception handlers before Main is executed.
/// </summary>
static const bool RTESetExceptionHandlers = []() {
	RTEError::SetExceptionHandlers();
	return true;
}();

/// <summary>
/// Implementation of the main function.
/// </summary>
int main(int argc, char** argv) {
	install_allegro(SYSTEM_NONE, &errno, std::atexit);
	loadpng_init();

#ifdef __ANDROID__
	// The game handles touches itself (mouse emulation in menus/GUIs, on-screen dual-stick controls in gameplay).
	SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");
	// Keep the activity alive on back; SDLActivity forwards it to the game as a synthetic Escape key press.
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
	// Lock to landscape in both directions; never allow portrait when the device is rotated.
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif

#ifdef __ANDROID__
	// Android build uses native touch controls instead of gamepads.
	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
#else
	SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
#endif

#ifdef __ANDROID__
	PrepareAndroidStorage();
#endif

	SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");
	SDL_SetHint("SDL_ALLOW_TOPMOST", "0");
	SDL_HideCursor();

#ifndef __ANDROID__
	if (std::filesystem::exists("Base.rte/gamecontrollerdb.txt")) {
		SDL_AddGamepadMappingsFromFile("Base.rte/gamecontrollerdb.txt");
	}
#endif

#ifdef WIN32
	// Stops framespiking from our child threads being sat on for too long
	// TODO: use a better thread system that'll do what we want ASAP instead of letting the OS schedule all over us
	// Disabled for now because windows is great and this means when the game lags out it freezes the entire computer. Which we wouldn't expect with anything but REALTIME priority.
	// Because apparently high priority class is preferred over "processing mouse input"?!
	// SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
#endif // WIN32

	// argv[0] actually unreliable for exe path and name, because of course, why would it be, why would anything be simple and make sense.
	// Just use it anyway until some dumb edge case pops up and it becomes a problem.
	System::Initialize(argv[0]);

	HandleEarlyMainArgs(argc, argv);

	// This comes after the early arguments because the seed can be set by them, and before the managers because the Lua states get their seeds from it.
	SeedRNG();

	{
		PROFILE_SCOPE("Initialize Managers");
		InitializeManagers();
	}

	if (s_InputScript.IsLoaded()) {
		// Enter injected mode before any activity can launch so hardware input state is cleared up front.
		g_UInputMan.SetInputFrameSource(UInputMan::InputFrameSource::InjectedFrames);
	}

	{
		PROFILE_SCOPE("Handle Main Args");
		HandleMainArgs(argc, argv);
	}

	g_MultiplayerMan.Configure(s_NetConfig);

	if (s_NetSelfTest) {
		const bool netSelfTestPassed = NetSelfTest::Run();
#ifdef __ANDROID__
		ReleaseMulticastLock();
#endif
		DestroyManagers();
		allegro_exit();
		SDL_Quit();
		return netSelfTestPassed ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	{
		PROFILE_SCOPE("Load Data Modules");
		g_PresetMan.LoadAllDataModules();
	}

	if (s_SelfTest) {
		const bool selfTestPassed = SelfTest::Run();
#ifdef __ANDROID__
		ReleaseMulticastLock();
#endif
		DestroyManagers();
		allegro_exit();
		SDL_Quit();
		return selfTestPassed ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	if (!System::IsInExternalModuleValidationMode()) {
		// Load the different input device icons. This can't be done during UInputMan::Create() because the icon presets don't exist so we need to do this after modules are loaded.
		g_UInputMan.LoadDeviceIcons();

		if (g_ConsoleMan.LoadWarningsExist()) {
			g_ConsoleMan.PrintString("WARNING: Encountered non-fatal errors during module loading!\nSee \"LogLoadingWarning.txt\" for information.");
			g_ConsoleMan.SaveLoadWarningLog("LogLoadingWarning.txt");
			// Open the console so the user is aware there are loading warnings.
			g_ConsoleMan.SetEnabled(true);
		} else {
			// Delete an existing log if there are no warnings so there's less junk in the root folder.
			if (std::filesystem::exists(System::GetWorkingDirectory() + "LogLoadingWarning.txt")) {
				std::remove("LogLoadingWarning.txt");
			}
		}

		if (s_NetConfig.Enabled) {
			// Validate the configured network activity preset after data modules are loaded and before starting host/client.
			const Entity* activityPreset = g_PresetMan.GetEntityPreset(s_NetConfig.ActivityType, s_NetConfig.ActivityName);
			const Activity* networkActivityPreset = dynamic_cast<const Activity*>(activityPreset);
			std::string netActivityError;
			if (!activityPreset) {
				netActivityError = "activity preset '" + s_NetConfig.ActivityType + "' '" + s_NetConfig.ActivityName + "' not found";
			} else if (!networkActivityPreset) {
				netActivityError = "preset '" + s_NetConfig.ActivityType + "' '" + s_NetConfig.ActivityName + "' is not an Activity";
			} else if (!networkActivityPreset->GetNetworkCompatible()) {
				netActivityError = "activity preset '" + s_NetConfig.ActivityType + "' '" + s_NetConfig.ActivityName + "' is not network-compatible";
			} else if (networkActivityPreset->GetSceneName() != s_NetConfig.ScenarioName) {
				netActivityError = "activity preset scene '" + networkActivityPreset->GetSceneName() + "' does not match -net-activity scenario '" + s_NetConfig.ScenarioName + "'";
			}
			if (!netActivityError.empty()) {
				std::cerr << "NET ERROR: " << netActivityError << std::endl;
				g_ConsoleMan.PrintString("NET ERROR: " + netActivityError);
				g_ConsoleMan.SetEnabled(true);
				s_NetActivityStartFailed = true;
				System::SetQuit();
			} else {
				if (s_InputScript.IsLoaded()) {
					g_MultiplayerMan.SetLocalInputProvider([](uint32_t targetTick, int localSlot, PlayerInputFrame& outFrame) {
						std::array<PlayerInputFrame, Players::MaxPlayerCount> scriptedFrames;
						s_InputScript.GetFramesForTick(static_cast<int64_t>(targetTick), scriptedFrames);
						outFrame = (localSlot >= Players::PlayerOne && localSlot < Players::MaxPlayerCount) ? scriptedFrames[localSlot] : scriptedFrames[Players::PlayerOne];
					});
				}
				g_MultiplayerMan.Start();
			}
		}

		if (!g_ActivityMan.Initialize()) {
			if (!s_NetConfig.Enabled) {
				RunMenuLoop();
			}
		}

		RunGameLoop();
	}

	g_ThreadMan.GetPriorityThreadPool().wait_for_tasks();
	g_ThreadMan.GetBackgroundThreadPool().wait_for_tasks();

	DeterminismChecker::Stop();

	{
		PROFILE_SCOPE("Write Profile Reports");
		Profiler::Instance().WriteReports();
		if (Profiler::Instance().IsEnabled()) {
			g_LuaMan.WriteScriptProfileReport(Profiler::Instance().GetReportPath() + ".scripts.txt");
			g_PresetMan.WritePresetLoadProfile(Profiler::Instance().GetReportPath() + ".presets.txt");
		}
	}

	DestroyManagers();

#ifdef __ANDROID__
	ReleaseMulticastLock();
#endif

	allegro_exit();
	SDL_Quit();

	const bool netFailed = s_NetActivityStartFailed || (s_NetConfig.Enabled && g_MultiplayerMan.HasFatalError());
	int exitCode = (DeterminismChecker::HasDiverged() || netFailed) ? EXIT_FAILURE : EXIT_SUCCESS;
	if (!s_CompletionMarkerPath.empty()) {
		std::ofstream marker(s_CompletionMarkerPath, std::ios::out | std::ios::trunc);
		if (marker) {
			marker << (exitCode == EXIT_SUCCESS ? "ok\n" : "diverged\n");
			marker.flush();
		} else {
			std::cerr << "Failed to write completion marker \"" << s_CompletionMarkerPath << "\"" << std::endl;
			if (exitCode == EXIT_SUCCESS) {
				exitCode = EXIT_FAILURE;
			}
		}
	}

	return exitCode;
}

#ifdef _WIN32
int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) { return main(__argc, __argv); }
#endif
