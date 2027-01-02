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
#include "NetCrypto.h"
#include "NetLog.h"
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

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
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
/// Phase 6 headless scripted lobby test role (-net-lobby-test <role>), empty when not requested.
/// </summary>
static std::string s_LobbyTestRole;

/// <summary>
/// Phase 7: whether `-netselftest --fuzz` bounded deterministic fuzz vectors were requested.
/// </summary>
static bool s_NetSelfTestFuzz = false;

/// <summary>
/// Phase 8: `-netselftest --manifest --modsync` pure manifest/sync checks (included by default; flags accepted).
/// </summary>
static bool s_NetSelfTestManifest = true;
static bool s_NetSelfTestModSync = true;

/// <summary>
/// Phase 9: `-netselftest --security` crypto/security/port-mapper checks requested.
/// </summary>
static bool s_NetSelfTestSecurity = false;

/// <summary>
/// Phase 10: `-netselftest --resync` restart-only rejoin fallback contract checks requested.
/// </summary>
static bool s_NetSelfTestResync = false;

/// <summary>
/// Phase 8 headless scripted mod-sync test role (-net-modsync-test <role>), empty when not requested.
/// </summary>
static std::string s_ModSyncTestRole;

/// <summary>
/// Phase 7: structured network log path (`-net-log <path>`), empty when disabled.
/// </summary>
static std::string s_NetLogPath;

/// <summary>
/// Phase 7: headless input log replay path (`-net-replay <path>`), empty when not requested.
/// </summary>
static std::string s_NetReplayPath;

/// <summary>
/// Phase 7: dedicated headless host mode (`-host`).
/// </summary>
static bool s_DedicatedHostMode = false;

/// <summary>
/// Optional file path written when this process reaches the end of main (used by the Android determinism harness).
/// </summary>
static std::string s_CompletionMarkerPath;

/// <summary>
/// Direct-IP lockstep networking launch configuration parsed from early command-line arguments.
/// </summary>
static NetLaunchConfig s_NetConfig;

/// <summary>
/// CLI conflict/validation flags tracked during early argument parsing.
/// </summary>
static bool s_SawDedicatedHostArg = false;
static bool s_SawNetHostArg = false;
static bool s_SawNetSlotsArg = false;
static bool s_SawNetHumansArg = false;

/// <summary>
/// Replay start failure detail captured before the MultiplayerMan state is reset/destroyed (printed on failure).
/// </summary>
static std::string s_ReplayStartError;

/// <summary>
/// Minimal graceful termination flag set by SIGINT/SIGTERM (and Windows console ctrl handler) and polled by
/// the main loops; handlers never touch engine state or log.
/// </summary>
static volatile std::sig_atomic_t s_TerminationSignalRequested = 0;

/// <summary>
/// Whether signal-triggered quit handling already sent the End request, and its deadline.
/// </summary>
static bool s_TerminationQuitHandled = false;
static std::chrono::steady_clock::time_point s_TerminationQuitStart{};

/// <summary>
/// In-game network confirmation state (two-press keyboard confirmation for surrender/end).
/// </summary>
enum class NetConfirmAction : uint8_t {
	None = 0,
	Surrender = 1,
	End = 2
};
static NetConfirmAction s_NetConfirmAction = NetConfirmAction::None;
static uint64_t s_NetConfirmDeadlineMs = 0;

/// <summary>
/// Signal/console handler: only records the request (async-signal-safe).
/// </summary>
extern "C" void HandleTerminationSignal(int) {
	s_TerminationSignalRequested = 1;
}

#ifdef _WIN32
static BOOL WINAPI ConsoleCtrlHandler(DWORD ctrlType) {
	if (ctrlType == CTRL_C_EVENT || ctrlType == CTRL_BREAK_EVENT || ctrlType == CTRL_CLOSE_EVENT || ctrlType == CTRL_SHUTDOWN_EVENT) {
		s_TerminationSignalRequested = 1;
		return TRUE;
	}
	return FALSE;
}
#endif

/// <summary>
/// Installs minimal graceful termination signal/console handlers.
/// </summary>
static void InstallTerminationSignalHandlers() {
	std::signal(SIGINT, HandleTerminationSignal);
	std::signal(SIGTERM, HandleTerminationSignal);
#ifdef _WIN32
	SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
#endif
}

/// <summary>
/// Polls the async termination flag on the main thread and requests a clean host End when a net match runs.
/// </summary>
static void PollTerminationSignal(bool netMode) {
	if (!s_TerminationSignalRequested) {
		return;
	}
	if (!s_TerminationQuitHandled) {
		s_TerminationQuitHandled = true;
		s_TerminationQuitStart = std::chrono::steady_clock::now();
		if (netMode && g_MultiplayerMan.IsMatchRunning() && !g_MultiplayerMan.IsReplayActive()) {
			g_MultiplayerMan.RequestMatchEnd();
		}
	}
	const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - s_TerminationQuitStart).count();
	const bool gracefulDone = !netMode || !g_MultiplayerMan.IsMatchRunning() || elapsedMs > 2000;
	if (gracefulDone) {
		System::SetQuit(true);
		s_TerminationSignalRequested = 0;
		s_TerminationQuitHandled = false;
	}
}

/// <summary>
/// Whether launching the network Activity failed in the main loop.
/// </summary>
static bool s_NetActivityStartFailed = false;

/// <summary>
/// Whether the user requested cancel/back while a direct-IP network session was waiting pre-match (Phase 6 replaces this with the lobby).
/// </summary>
static bool s_NetCancelRequested = false;

/// <summary>
/// Which input opened the local network match pause menu overlay and must be released before the overlay processes input.
/// </summary>
enum class NetPauseMenuOpeningInput : uint8_t {
	None = 0,
	Escape = 1,
	GamepadButton = 2
};
static bool s_NetPauseMenuOpen = false;
static NetPauseMenuOpeningInput s_NetPauseMenuOpeningInput = NetPauseMenuOpeningInput::None;
static SDL_JoystickID s_NetPauseMenuOpeningGamepadID = 0;
static int s_NetPauseMenuOpeningGamepadButton = -1;
static uint64_t s_NetPauseMenuBackInputSuppressUntilMs = 0;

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
		} else if (currentArg == "--fuzz" || currentArg == "-fuzz") {
			s_NetSelfTestFuzz = true;
		} else if (currentArg == "--manifest" || currentArg == "-manifest") {
			s_NetSelfTestManifest = true;
		} else if (currentArg == "--modsync" || currentArg == "-modsync") {
			s_NetSelfTestModSync = true;
		} else if (currentArg == "--security" || currentArg == "-security") {
			s_NetSelfTestSecurity = true;
		} else if (currentArg == "--resync" || currentArg == "-resync") {
			s_NetSelfTestResync = true;
		} else if (currentArg == "-net-sync-mods") {
			s_NetConfig.AllowModSync = true;
		} else if (currentArg == "-net-modsync-test") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_ModSyncTestRole = argValue[++i];
			System::EnableHeadlessMode();
		} else if (currentArg == "-host") {
			if (s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Client)) {
				std::cerr << "Cannot combine -host and -net-join" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			if (s_SawNetHostArg) {
				std::cerr << "Cannot combine -host and -net-host" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_SawDedicatedHostArg = true;
			s_DedicatedHostMode = true;
			s_NetConfig.Enabled = true;
			s_NetConfig.Mode = static_cast<uint8_t>(MultiplayerMan::Mode::Host);
			s_NetConfig.LobbyMode = true;
			s_NetConfig.DedicatedHost = true;
			System::EnableHeadlessMode();
		} else if (currentArg == "-port") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t port = 0;
			if (!ParseUnsignedArgument(argValue[++i], 1, 65535, port)) {
				std::cerr << "Invalid value for -port (expected 1..65535)" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Port = static_cast<uint16_t>(port);
			s_NetConfig.HostPortExplicit = true;
		} else if (currentArg == "-maxplayers") {
			if (lastArg) {
				missingValue(currentArg);
			}
			uint32_t maxPlayers = 0;
			if (!ParseUnsignedArgument(argValue[++i], 2, 16, maxPlayers)) {
				std::cerr << "Invalid value for -maxplayers (expected 2..16)" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			// -maxplayers is the human peer cap only; -net-slots alone sets total slots. Slot layout is
			// resolved after parsing (dedicated default 16; grow only when -net-slots was not given) so
			// `-net-slots 4 -maxplayers 8` and `-maxplayers 8 -net-slots 4` behave identically.
			s_NetConfig.Humans = static_cast<uint8_t>(maxPlayers);
		} else if (currentArg == "-autostart") {
			s_NetConfig.AutoStart = true;
		} else if (currentArg == "-activity") {
			if (i + 3 >= argCount) {
				missingValue(currentArg);
			}
			s_NetConfig.ActivityType = argValue[i + 1];
			s_NetConfig.ActivityName = argValue[i + 2];
			s_NetConfig.ScenarioName = argValue[i + 3];
			i += 3;
		} else if (currentArg == "-net-log") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_NetLogPath = argValue[++i];
		} else if (currentArg == "-net-replay") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_NetReplayPath = argValue[++i];
			System::EnableHeadlessMode();
		} else if (currentArg == "-net-record-input") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_NetConfig.InputLogPath = argValue[++i];
		} else if (currentArg == "-require-encryption") {
			s_NetConfig.RequireEncryption = true;
		} else if (currentArg == "-net-lobby-test") {
			if (lastArg) {
				missingValue(currentArg);
			}
			s_LobbyTestRole = argValue[++i];
			System::EnableHeadlessMode();
		} else if (currentArg == "-net-host") {
			if (s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Client)) {
				std::cerr << "Cannot combine -net-host and -net-join" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			if (s_SawDedicatedHostArg) {
				std::cerr << "Cannot combine -host and -net-host" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_SawNetHostArg = true;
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
			s_SawNetSlotsArg = true;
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
			s_SawNetHumansArg = true;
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

	if (s_NetConfig.RequireEncryption && !(s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Host))) {
		std::cerr << "-require-encryption requires host mode (-host or -net-host)" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (s_NetConfig.Enabled && s_NetConfig.Password.empty() && !s_DedicatedHostMode) {
		// Phase 9: in-memory passwords come only from the UI or environment (never argv/repo/logs).
		const char* envValue = nullptr;
		if (s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Host)) {
			envValue = std::getenv("CCCP_NET_PASSWORD");
		} else if (s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Client)) {
			envValue = std::getenv("CCCP_NET_CLIENT_PASSWORD");
			if (!envValue || envValue[0] == '\0') {
				envValue = std::getenv("CCCP_NET_PASSWORD");
			}
		}
		if (envValue && envValue[0] != '\0') {
			std::string envSecret(envValue);
			if (envSecret.size() > RTE::NetCrypto::c_MaxPasswordBytes) {
				RTE::NetCrypto::WipeString(envSecret);
				std::cerr << "Network password from environment exceeds " << RTE::NetCrypto::c_MaxPasswordBytes << " bytes" << std::endl;
				std::exit(EXIT_FAILURE);
			}
			s_NetConfig.Password = envSecret;
			RTE::NetCrypto::WipeString(envSecret);
		}
	}
	if (s_NetConfig.Password.size() > RTE::NetCrypto::c_MaxPasswordBytes) {
		std::cerr << "Network password exceeds " << RTE::NetCrypto::c_MaxPasswordBytes << " bytes" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (s_NetConfig.AllowModSync && s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Host) && (s_NetConfig.RequireEncryption || !s_NetConfig.Password.empty())) {
		// H2 fail-closed: plaintext mod-sync negotiation cannot be combined with secure host mode.
		std::cerr << "-net-sync-mods cannot be combined with -require-encryption or a host password (secure mode)" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (s_NetConfig.AutoStart && !s_DedicatedHostMode) {
		std::cerr << "-autostart requires dedicated host mode (-host)" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (s_NetConfig.AllowModSync && !(s_NetConfig.Enabled && s_NetConfig.Mode == static_cast<uint8_t>(MultiplayerMan::Mode::Host))) {
		std::cerr << "-net-sync-mods requires host mode (-net-host or -host)" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (!s_LobbyTestRole.empty() && s_SawDedicatedHostArg) {
		std::cerr << "Cannot combine -net-lobby-test with -host" << std::endl;
		std::exit(EXIT_FAILURE);
	}
	if (!s_ModSyncTestRole.empty()) {
		const bool validModSyncRole = s_ModSyncTestRole == "host" || s_ModSyncTestRole == "host-nosync" || s_ModSyncTestRole == "client-expect-mismatch" || s_ModSyncTestRole == "client-expect-manifest-fail" || s_ModSyncTestRole == "client-decline" || s_ModSyncTestRole == "client-accept" || s_ModSyncTestRole == "client-accept-overwrite" || s_ModSyncTestRole == "client-decline-overwrite";
		if (!validModSyncRole) {
			std::cerr << "Invalid -net-modsync-test role: " << s_ModSyncTestRole << " (allowed: host, host-nosync, client-expect-mismatch, client-expect-manifest-fail, client-decline, client-accept, client-accept-overwrite, client-decline-overwrite)" << std::endl;
			std::exit(EXIT_FAILURE);
		}
		if (s_SawDedicatedHostArg || s_SawNetHostArg) {
			std::cerr << "Cannot combine -net-modsync-test with -host/-net-host" << std::endl;
			std::exit(EXIT_FAILURE);
		}
		if (!s_LobbyTestRole.empty()) {
			std::cerr << "Cannot combine -net-modsync-test with -net-lobby-test" << std::endl;
			std::exit(EXIT_FAILURE);
		}
		if (!s_NetReplayPath.empty()) {
			std::cerr << "Cannot combine -net-modsync-test with -net-replay" << std::endl;
			std::exit(EXIT_FAILURE);
		}
	}
	if (s_DedicatedHostMode) {
		// Dedicated -host default: 16 logical slots unless -net-slots requested an explicit layout.
		// -maxplayers only caps human peers and never changes Slots (order-independent CLI).
		if (!s_SawNetSlotsArg) {
			s_NetConfig.Slots = 16;
		}
	}
	if (s_NetConfig.Humans > s_NetConfig.Slots) {
		if (!s_SawNetSlotsArg) {
			// No explicit -net-slots: grow total slots to fit the requested humans (-net-humans/-maxplayers).
			s_NetConfig.Slots = s_NetConfig.Humans;
		} else {
			std::cerr << "Invalid network slot layout: humans (" << static_cast<int>(s_NetConfig.Humans) << ") exceed total slots (" << static_cast<int>(s_NetConfig.Slots) << ")" << std::endl;
			std::exit(EXIT_FAILURE);
		}
	}

	if (!s_NetReplayPath.empty()) {
		if (s_NetConfig.Enabled || s_DedicatedHostMode) {
			std::cerr << "Cannot combine -net-replay with host/join networking flags" << std::endl;
			std::exit(EXIT_FAILURE);
		}
		uint32_t replaySeed = 0;
		std::string replayError;
		if (!MultiplayerMan::ReadInputLogSeed(s_NetReplayPath, replaySeed, replayError)) {
			std::cerr << "NET ERROR: failed to read input log seed: " << replayError << std::endl;
			std::exit(EXIT_FAILURE);
		}
		SetRNGSeedOffset(replaySeed);
		s_SeedSpecified = true;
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
				// Never pre-arm a local Activity for net sessions/dedicated host/replay: the network/lobby
				// start barrier (or replay StartActivityPending) launches the activity once configured.
				if (!s_NetConfig.Enabled && !s_DedicatedHostMode && s_NetReplayPath.empty()) {
					g_ActivityMan.SetActivityToLaunch(argValue[i + 1], argValue[i + 2], argValue[i + 3]);
					launchModeSet = true;
				}
				i += 3;
			}
		}
		++i;
	}
	if (launchModeSet) {
		g_SettingsMan.SetSkipIntro(true);
	}
}

/// <summary>
/// Sets a short confirmation prompt on the live NetGameActivity overlay (palette-safe screen 0 text).
/// </summary>
static void SetNetConfirmPrompt(const std::string& prompt) {
	if (auto* netActivity = dynamic_cast<NetGameActivity*>(g_ActivityMan.GetActivity())) {
		netActivity->SetConfirmPrompt(prompt);
	}
}

/// <summary>
/// Clears any pending in-game network confirmation state and overlay prompt.
/// </summary>
static void ClearNetConfirmation() {
	s_NetConfirmAction = NetConfirmAction::None;
	s_NetConfirmDeadlineMs = 0;
	SetNetConfirmPrompt("");
}

/// <summary>
/// Two-press confirmation for network Surrender/End (keyboard F8/F9). First press arms within 3 s.
/// </summary>
static void HandleNetConfirmAction(NetConfirmAction action) {
	if (!g_MultiplayerMan.IsNetRequested() || !g_MultiplayerMan.IsMatchRunning() || g_MultiplayerMan.IsReplayActive()) {
		return;
	}
	const uint64_t nowMs = RTE::NetLog::GetMonotonicMs();
	if (s_NetConfirmAction == action && nowMs <= s_NetConfirmDeadlineMs) {
		const NetConfirmAction confirmed = action;
		ClearNetConfirmation();
		if (confirmed == NetConfirmAction::Surrender) {
			g_MultiplayerMan.RequestSurrender();
		} else {
			g_MultiplayerMan.RequestMatchEnd();
		}
		return;
	}
	s_NetConfirmAction = action;
	s_NetConfirmDeadlineMs = nowMs + 3000ULL;
	SetNetConfirmPrompt(action == NetConfirmAction::Surrender ? "Press F8 again to confirm SURRENDER" : "Press F9 again to confirm END MATCH");
}

/// <summary>
/// Expires an armed confirmation prompt after its 3 s window.
/// </summary>
static void PollNetConfirmationTimeout() {
	if (s_NetConfirmAction != NetConfirmAction::None && RTE::NetLog::GetMonotonicMs() > s_NetConfirmDeadlineMs) {
		ClearNetConfirmation();
	}
}

/// <summary>
/// Closes the local network pause menu overlay and clears its opening-input guard state.
/// </summary>
static void CloseNetPauseMenuOverlay() {
	if (s_NetPauseMenuOpen || g_MenuMan.IsNetPauseOverlayOpen()) {
		g_MenuMan.CloseNetPauseOverlay();
	}
	s_NetPauseMenuOpen = false;
	s_NetPauseMenuOpeningInput = NetPauseMenuOpeningInput::None;
	s_NetPauseMenuOpeningGamepadButton = -1;
	s_NetPauseMenuBackInputSuppressUntilMs = 0;
}

/// <summary>
/// Whether the local network match pause overlay can be opened (net match running or paused, not a replay, not in menus, in an activity).
/// </summary>
static bool CanOpenNetPauseMenuOverlay() {
	return g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsReplayActive() && !g_MenuMan.GetIsInMenuScreen() && g_ActivityMan.IsInActivity() && (g_MultiplayerMan.IsMatchRunning() || g_MultiplayerMan.IsMatchPaused());
}

/// <summary>
/// Opens the local network pause overlay and remembers the input that opened it so it can be released before the menu consumes input.
/// </summary>
static void OpenNetPauseMenuOverlay(NetPauseMenuOpeningInput openingInput, SDL_JoystickID gamepadID, int gamepadButton) {
	ClearNetConfirmation();
	s_NetPauseMenuOpeningInput = openingInput;
	s_NetPauseMenuOpeningGamepadID = gamepadID;
	s_NetPauseMenuOpeningGamepadButton = gamepadButton;
	g_MenuMan.OpenNetPauseOverlay();
	s_NetPauseMenuOpen = g_MenuMan.IsNetPauseOverlayOpen();
	if (!s_NetPauseMenuOpen) {
		s_NetPauseMenuOpeningInput = NetPauseMenuOpeningInput::None;
		s_NetPauseMenuOpeningGamepadButton = -1;
		s_NetPauseMenuBackInputSuppressUntilMs = 0;
	} else {
		// Fallback release for the ESC/back suppression in case the opening key state never clears (keyboard unplug, focus loss).
		s_NetPauseMenuBackInputSuppressUntilMs = RTE::NetLog::GetMonotonicMs() + 1000ULL;
	}
}

/// <summary>
/// Whether the input that opened the network pause overlay is still held so ESC/back close handling stays suppressed
/// until it is released (or the fallback timeout/mouse press releases it).
/// Must be called while UInputMan hardware forcing is enabled.
/// </summary>
static bool IsNetPauseMenuOpeningInputHeld() {
	switch (s_NetPauseMenuOpeningInput) {
		case NetPauseMenuOpeningInput::Escape:
			return g_UInputMan.KeyHeld(SDLK_ESCAPE);
		case NetPauseMenuOpeningInput::GamepadButton:
			if (SDL_Gamepad* gamepad = SDL_GetGamepadFromID(s_NetPauseMenuOpeningGamepadID)) {
				return SDL_GetGamepadButton(gamepad, static_cast<SDL_GamepadButton>(s_NetPauseMenuOpeningGamepadButton));
			}
			return false;
		default:
			return false;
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
				if (sdlEvent.key.key == SDLK_ESCAPE && g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsMatchRunning() && !g_MenuMan.GetIsInMenuScreen()) {
					s_NetCancelRequested = true;
				} else if (!sdlEvent.key.repeat && sdlEvent.key.key == SDLK_ESCAPE && !s_NetPauseMenuOpen && CanOpenNetPauseMenuOverlay()) {
					OpenNetPauseMenuOverlay(NetPauseMenuOpeningInput::Escape, 0, -1);
				} else if (!sdlEvent.key.repeat && sdlEvent.key.key == SDLK_F8 && g_MultiplayerMan.IsNetRequested() && g_MultiplayerMan.IsMatchRunning() && !g_MultiplayerMan.IsReplayActive() && !g_MenuMan.GetIsInMenuScreen()) {
					HandleNetConfirmAction(NetConfirmAction::Surrender);
				} else if (!sdlEvent.key.repeat && sdlEvent.key.key == SDLK_F9 && g_MultiplayerMan.IsNetRequested() && g_MultiplayerMan.IsMatchRunning() && !g_MultiplayerMan.IsReplayActive() && !g_MenuMan.GetIsInMenuScreen()) {
					HandleNetConfirmAction(NetConfirmAction::End);
				}
				g_UInputMan.HandleInputEvent(sdlEvent);
				break;
			case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
				if (sdlEvent.gbutton.button == SDL_GAMEPAD_BUTTON_BACK && g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsMatchRunning() && !g_MenuMan.GetIsInMenuScreen()) {
					s_NetCancelRequested = true;
				} else if ((sdlEvent.gbutton.button == SDL_GAMEPAD_BUTTON_BACK || sdlEvent.gbutton.button == SDL_GAMEPAD_BUTTON_START) && !s_NetPauseMenuOpen && CanOpenNetPauseMenuOverlay()) {
					OpenNetPauseMenuOverlay(NetPauseMenuOpeningInput::GamepadButton, sdlEvent.gbutton.which, static_cast<int>(sdlEvent.gbutton.button));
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
/// Render-only 60 FPS frame limiter for the menu and game draw loops (FrameLimit = 60). Sleeps on a steady_clock deadline
/// (never busy-spins, resets the deadline when behind to avoid catch-up bursts) and never touches TimerMan or simulation stepping.
/// Skipped for headless runs, automation/determinism flags, completion-marker harness runs, the profiler, and while a network
/// session is active/requested (lockstep tick polling must not be delayed by the sleep limiter; Display VSync remains a user option).
/// </summary>
static void LimitFrameRate() {
	if (System::IsInHeadlessMode() || g_SettingsMan.GetFrameLimitMode() != SettingsMan::FrameLimit60) {
		return;
	}
	if (g_MultiplayerMan.IsNetRequested() || s_SimUpdatesToQuitAfter >= 0 || s_QuitWhenActivityOver || s_InputScript.IsLoaded() || DeterminismChecker::IsActive() || !s_CompletionMarkerPath.empty() || Profiler::Instance().IsEnabled()) {
		return;
	}
	using Clock = std::chrono::steady_clock;
	static Clock::time_point nextFrameDeadline = Clock::now();
	const Clock::time_point now = Clock::now();
	if (now > nextFrameDeadline) {
		// Fell behind (long frame): restart the cadence instead of bursting to catch up.
		nextFrameDeadline = now;
	}
	nextFrameDeadline += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / 60.0));
	std::this_thread::sleep_until(nextFrameDeadline);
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
	s_NetCancelRequested = false;

	while (!System::IsSetToQuit()) {
		PollTerminationSignal(false);
		if (System::IsSetToQuit()) {
			break;
		}
		g_WindowMan.ClearBackbuffer();
		PollSDLEvents();
		PollNetConfirmationTimeout();

		g_WindowMan.Update();

		g_UInputMan.Update();
		g_TimerMan.Update();
		g_TimerMan.UpdateSim();
		g_AudioMan.Update();
		g_MusicMan.Update();

		// Phase 6: drive lobby/discovery networking while in the menu (MultiplayerMenuGUI consumes MultiplayerMan APIs).
		g_MultiplayerMan.Poll();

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

		std::string lobbyActivityType;
		std::string lobbyActivityName;
		if (g_MultiplayerMan.ConsumeStartActivityRequest(lobbyActivityType, lobbyActivityName)) {
			s_NetCancelRequested = false;
			// StartActivity applies any pending high resolution HUD rebuild after destroying the previous Activity and before the new Activity creates its GUI.
			if (g_ActivityMan.StartActivity(lobbyActivityType, lobbyActivityName) >= 0) {
				g_UInputMan.EndFrame();
				break;
			}
			const std::string message = "NET ERROR: failed to start activity '" + lobbyActivityType + "' '" + lobbyActivityName + "'";
			std::cerr << message << std::endl;
			g_ConsoleMan.PrintString(message);
			g_ConsoleMan.SetEnabled(true);
			s_NetActivityStartFailed = true;
			g_MultiplayerMan.AbortLobbyStart(message);
			s_NetCancelRequested = false;
		}

		g_ConsoleMan.Update();

		g_UInputMan.EndFrame();
		g_WindowMan.GetScreenBuffer()->Begin();
		g_MenuMan.Draw();
		g_ConsoleMan.Draw(g_FrameMan.GetBackBuffer32());
		g_WindowMan.GetScreenBuffer()->End();
		g_WindowMan.UploadFrame();
		LimitFrameRate();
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
		// RestartActivity goes through StartActivity, which applies any pending high resolution HUD rebuild after destroying the previous Activity and before the new Activity creates its GUI.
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

		PollTerminationSignal(g_MultiplayerMan.IsNetRequested() && !g_MultiplayerMan.IsReplayActive());
		if (System::IsSetToQuit()) {
			break;
		}
		PollNetConfirmationTimeout();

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
						// StartActivity applies any pending high resolution HUD rebuild after destroying the previous Activity and before the new Activity creates its GUI.
						if (g_ActivityMan.StartActivity(activityType, activityName) < 0) {
							const std::string message = "NET ERROR: failed to start activity '" + activityType + "' '" + activityName + "'";
							std::cerr << message << std::endl;
							g_ConsoleMan.PrintString(message);
							g_ConsoleMan.SetEnabled(true);
							s_NetActivityStartFailed = true;
							g_MultiplayerMan.AbortLobbyStart(message);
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
					} else if (netStatus.MatchEnded) {
						RTE::NetLog::Instance().LogFields(netStatus.CompletedSimTicks, "match_ended_exit", {{"mode", netStatus.ReplayActive ? "replay" : "match"}, {"ticks", std::to_string(netStatus.CompletedSimTicks)}});
						if (auto* netActivity = dynamic_cast<NetGameActivity*>(g_ActivityMan.GetActivity())) {
							netActivity->EndForNetworkFault();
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

		if (s_NetPauseMenuOpen) {
			// The lockstep simulation reads injected frames, so the local overlay temporarily forces hardware input reads for
			// the GUI update only and restores the previous flag before any simulation tick runs (RAII covers early exits).
			struct ForceHardwareCaptureGuard {
				UInputMan& inputMan;
				const bool previous;
				explicit ForceHardwareCaptureGuard(UInputMan& inputManRef) :
				    inputMan(inputManRef), previous(inputManRef.IsForceHardwareCapture()) { inputMan.SetForceHardwareCapture(true); }
				~ForceHardwareCaptureGuard() { inputMan.SetForceHardwareCapture(previous); }
			};
			const ForceHardwareCaptureGuard forceHardwareCaptureGuard(g_UInputMan);

			if (g_MenuMan.IsNetPauseOverlayOpen()) {
				const uint64_t nowMs = RTE::NetLog::GetMonotonicMs();
				const bool openingInputHeld = IsNetPauseMenuOpeningInputHeld();
				const bool suppressExpired = nowMs >= s_NetPauseMenuBackInputSuppressUntilMs;
				const bool mouseButtonPressed = g_UInputMan.AnyMouseButtonPress();
				if (!openingInputHeld || suppressExpired || mouseButtonPressed) {
					g_MenuMan.SetNetPauseOverlayBackInputSuppressed(false);
					s_NetPauseMenuOpeningInput = NetPauseMenuOpeningInput::None;
					s_NetPauseMenuOpeningGamepadButton = -1;
				}
#ifdef __ANDROID__
				// Keep the touch pointer layer updated even when the host-paused match runs no simulation tick.
				g_UInputMan.UpdateMenuTouchControls();
#endif
				g_MenuMan.UpdateNetPauseOverlay();
			}
			// GUI input ran first; consume hardware edge flags for this overlay frame even when no simulation tick runs
			// (host-paused or merge of frames), so ESC/wheel/text/mouse edges do not accumulate or cascade.
			g_UInputMan.EndFrame();
			if (!g_MenuMan.IsNetPauseOverlayOpen()) {
				s_NetPauseMenuOpen = false;
				s_NetPauseMenuOpeningInput = NetPauseMenuOpeningInput::None;
				s_NetPauseMenuOpeningGamepadButton = -1;
				s_NetPauseMenuBackInputSuppressUntilMs = 0;
			}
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
				if (s_NetPauseMenuOpen) {
					CloseNetPauseMenuOverlay();
				}
				g_TimerMan.PauseSim(true);

				if (!g_ActivityMan.ActivitySetToRestart()) {
					g_MenuMan.HandleTransitionIntoMenuLoop();
					RunMenuLoop();
				}
			}
			if (g_ActivityMan.ActivitySetToRestart()) {
				g_LoadingScreen.DrawLoadingSplash();
				g_WindowMan.UploadFrame();
				// RestartActivity goes through StartActivity, which applies any pending high resolution HUD rebuild after destroying the previous Activity and before the new Activity creates its GUI.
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
			// A windowed network start can loop here before the start barrier launches an Activity/Scene;
			// skip drawing into an unloaded scene while net polling keeps running on the cleared window.
			if (g_ActivityMan.IsInActivity() && g_SceneMan.GetScene() != nullptr) {
				g_FrameMan.Draw();
				g_WindowMan.DrawPostProcessBuffer();
				if (s_NetPauseMenuOpen) {
					g_MenuMan.DrawNetPauseOverlay();
				}
				g_WindowMan.UploadFrame();
			}
		}

		drawTotalTime = g_TimerMan.GetAbsoluteTime() - drawStartTime;
		g_PerformanceMan.UpdateMSPF(updateTotalTime, drawTotalTime);

		if (Profiler::Instance().IsEnabled()) {
			Profiler::Instance().RecordFrame(static_cast<uint64_t>(g_TimerMan.GetAbsoluteTime() - updateStartTime) * 1000);
		}

		LimitFrameRate();

		if (netMode && System::IsInHeadlessMode() && !g_MultiplayerMan.IsTickReady()) {
			// Avoid busy-spinning while waiting for a lockstep bundle/handshake; simulation ticks stay gated.
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
}

/// <summary>
/// Phase 6 headless scripted lobby end-to-end test (Tools/net_lobby_test.py).
/// Drives MultiplayerMan public lobby/discovery/chat APIs on loopback without GUI or Data scene loading.
/// Runs after data modules are loaded (the full main startup path). Roles: host (legacy alias "host-config"),
/// client, host-password, host-full, client-expect-password, client-expect-full, client-timeout, client-hold.
/// </summary>
static bool RunLobbyHeadlessTest(const std::string& role) {
	using Clock = std::chrono::steady_clock;
	const auto sleepMs = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
	auto waitFor = [&](auto&& predicate, int timeoutMs) -> bool {
		const auto startTime = Clock::now();
		for (;;) {
			g_MultiplayerMan.Poll();
			if (predicate()) {
				return true;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			sleepMs(5);
		}
	};
	auto runTicks = [&](int tickCount, int timeoutMs) -> bool {
		int done = 0;
		const auto startTime = Clock::now();
		while (done < tickCount) {
			g_MultiplayerMan.Poll();
			if (g_MultiplayerMan.IsTickReady()) {
				if (!g_MultiplayerMan.BeginSimTick()) {
					return false;
				}
				g_MultiplayerMan.OnSimTickCompleted();
				++done;
				continue;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			sleepMs(2);
		}
		return true;
	};
	auto waitForMatchEnded = [&](int tickLimit, int timeoutMs) -> bool {
		int extraTicks = 0;
		const auto startTime = Clock::now();
		while (!g_MultiplayerMan.IsMatchEnded()) {
			g_MultiplayerMan.Poll();
			if (g_MultiplayerMan.IsMatchEnded()) {
				break;
			}
			if (g_MultiplayerMan.IsTickReady()) {
				if (extraTicks >= tickLimit) {
					return false;
				}
				if (!g_MultiplayerMan.BeginSimTick()) {
					return false;
				}
				g_MultiplayerMan.OnSimTickCompleted();
				++extraTicks;
				continue;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			sleepMs(2);
		}
		return true;
	};
	auto pass = [&](const std::string& detail) {
		std::cout << "LOBBY_TEST_PASS " << role << " " << detail << std::endl;
		return true;
	};
	auto fail = [&](const std::string& detail) {
		std::cout << "LOBBY_TEST_FAIL " << role << " " << detail << std::endl;
		return false;
	};

	const std::string defaultName = role.rfind("client", 0) == 0 ? "Client" : "Host";
	const std::string playerName = s_NetConfig.PlayerName.empty() ? defaultName : s_NetConfig.PlayerName;
	g_MultiplayerMan.SetLocalInputProvider([](uint32_t, int, PlayerInputFrame& outFrame) { outFrame.Reset(); });

	if (role == "host" || role == "host-config") {
		// "host-config" is a legacy alias for "host" (kept for compatibility; Tools/net_lobby_test.py uses "host").
		LobbyHostConfig config;
		config.Port = s_NetConfig.Port;
		config.MaxPlayers = std::clamp<uint8_t>(s_NetConfig.Slots, 2, static_cast<uint8_t>(Players::MaxPlayerCount));
		config.HostName = playerName;
		config.ActivityType = s_NetConfig.ActivityType;
		config.ActivityName = s_NetConfig.ActivityName;
		config.ScenarioName = s_NetConfig.ScenarioName;
		if (!g_MultiplayerMan.StartHostingLobby(config)) {
			return fail("StartHostingLobby failed");
		}
		const uint8_t expectedClients = s_NetConfig.Humans >= 2 ? static_cast<uint8_t>(s_NetConfig.Humans - 1) : 1;
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
			        int remoteHumans = 0;
			        for (const LobbySlotInfo& slot: snapshot.Slots) {
				        if (slot.Active && slot.Human && slot.Remote) {
					        ++remoteHumans;
				        }
			        }
			        return remoteHumans >= expectedClients;
		        },
		        30000)) {
			return fail("clients did not join lobby");
		}
		LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		if (snapshot.TotalSlots > 2) {
			if (!g_MultiplayerMan.HostSetLobbySlotIsAI(2, true)) {
				return fail("AI conversion no-op failed");
			}
			if (g_MultiplayerMan.HostSetLobbySlotIsAI(2, false)) {
				return fail("AI to human conversion unexpectedly succeeded");
			}
			const LobbySnapshot aiFailureSnapshot = g_MultiplayerMan.GetLobbySnapshot();
			if (aiFailureSnapshot.Failure == LobbyFailureReason::None || aiFailureSnapshot.ErrorDetail.empty()) {
				return fail("AI to human conversion failure not visible");
			}
			if (!g_MultiplayerMan.HostUpdateLobbySlot(2, 5, 0, true, false, "AI 3")) {
				return fail("HostUpdateLobbySlot failed");
			}
			if (!waitFor(
			        [&]() {
				        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
				        return current.Slots[2].Team == 5 && current.Slots[2].ColorIndex == 2;
			        },
			        10000)) {
				return fail("host slot update/color collision not reflected");
			}
		}
		const std::string invalidUtf8("\xFF\xFE", 2);
		if (g_MultiplayerMan.SendChat(0, invalidUtf8)) {
			return fail("invalid UTF-8 chat accepted");
		}
		if (g_MultiplayerMan.SendChat(0, std::string(241, 'a'))) {
			return fail("oversized chat accepted");
		}
		if (!g_MultiplayerMan.SendChat(0, "host hello")) {
			return fail("valid host chat rejected");
		}
		if (!waitFor(
		        [&]() {
			        for (const NetChatEntry& entry: g_MultiplayerMan.GetChatLog()) {
				        if (entry.SenderSlot >= 1) {
					        return true;
				        }
			        }
			        return false;
		        },
		        15000)) {
			return fail("client chat not relayed");
		}
		// Team chat from the client's team (7) must not leak to the host (team 0).
		{
			const auto settleStart = Clock::now();
			while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - settleStart).count() < 300) {
				g_MultiplayerMan.Poll();
				sleepMs(5);
			}
			for (const NetChatEntry& entry: g_MultiplayerMan.GetChatLog()) {
				if (entry.Scope == 1 && entry.SenderSlot >= 1) {
					return fail("other-team chat leaked to host");
				}
			}
		}
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        return current.Slots[1].Human && current.Slots[1].Team == 7 && current.Slots[1].ColorIndex == 1 && current.Slots[1].Ready;
		        },
		        15000)) {
			return fail("client lobby request not applied");
		}
		int burstAccepted = 0;
		for (int index = 0; index < 6; ++index) {
			if (g_MultiplayerMan.SendChat(0, "burst")) {
				++burstAccepted;
			}
		}
		if (burstAccepted >= 6) {
			return fail("chat rate limit not enforced");
		}
		if (!g_MultiplayerMan.StartMatchFromLobby()) {
			return fail("StartMatchFromLobby failed");
		}
		if (!waitFor([&]() { return g_MultiplayerMan.IsMatchRunning(); }, 30000)) {
			return fail("match did not start");
		}
		if (!g_MultiplayerMan.HasRoster()) {
			return fail("roster missing after start");
		}
		if (!runTicks(5, 30000)) {
			return fail("host lockstep ticks failed");
		}
		std::string activityType;
		std::string activityName;
		if (!g_MultiplayerMan.ConsumeStartActivityRequest(activityType, activityName)) {
			return fail("start activity request missing");
		}
		// Loopback End-order exchange: host issues End, both peers apply it at the tick barrier and report match_end.
		if (!g_MultiplayerMan.RequestMatchEnd()) {
			return fail("RequestMatchEnd failed");
		}
		if (!waitForMatchEnded(64, 15000)) {
			return fail("host did not reach applied MatchEnded");
		}
		return pass("ticks=5 end=1");
	}

	if (role == "client") {
		LobbyJoinConfig config;
		config.Address = s_NetConfig.JoinHostPort;
		config.DefaultPort = s_NetConfig.Port;
		config.PlayerName = playerName;
		config.ActivityType = s_NetConfig.ActivityType;
		config.ActivityName = s_NetConfig.ActivityName;
		config.ScenarioName = s_NetConfig.ScenarioName;
		config.TimeoutMs = s_NetConfig.JoinTimeoutMs;
		if (!g_MultiplayerMan.StartJoiningLobby(config)) {
			return fail("StartJoiningLobby failed");
		}
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        return current.State == LobbyState::InLobby && !current.Slots[current.LocalSlot].PlayerName.empty();
		        },
		        30000)) {
			return fail("lobby roster not received");
		}
		LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		if (snapshot.LocalSlot == 0 || snapshot.LocalSlot >= static_cast<uint8_t>(Players::MaxPlayerCount)) {
			return fail("invalid local slot");
		}
		if (snapshot.Slots[snapshot.LocalSlot].ColorIndex == 0) {
			return fail("host color 0 was not reserved");
		}
		if (!g_MultiplayerMan.RequestLobbyUpdate(true, 7, 0, false, playerName)) {
			return fail("RequestLobbyUpdate failed");
		}
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        const LobbySlotInfo& local = current.Slots[current.LocalSlot];
			        return local.Team == 7 && local.ColorIndex == 1 && local.Ready;
		        },
		        15000)) {
			return fail("client lobby request not confirmed by host");
		}
		// Sending the identical update again is a no-op: host must not bump revision or rebroadcast.
		{
			const uint32_t revisionBefore = g_MultiplayerMan.GetLobbySnapshot().Revision;
			if (!g_MultiplayerMan.RequestLobbyUpdate(true, 7, 1, false, playerName)) {
				return fail("no-op RequestLobbyUpdate failed");
			}
			const auto noopStart = Clock::now();
			while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - noopStart).count() < 400) {
				g_MultiplayerMan.Poll();
				sleepMs(5);
			}
			if (g_MultiplayerMan.GetLobbySnapshot().Revision != revisionBefore) {
				return fail("no-op lobby update changed roster revision");
			}
		}
		const std::string invalidUtf8("\xFF\xFE", 2);
		if (g_MultiplayerMan.SendChat(0, invalidUtf8)) {
			return fail("client invalid UTF-8 chat accepted");
		}
		if (!g_MultiplayerMan.SendChat(0, "client hello")) {
			return fail("client chat send failed");
		}
		if (!g_MultiplayerMan.SendChat(1, "team secret")) {
			return fail("client team chat send failed");
		}
		if (!waitFor(
		        [&]() {
			        for (const NetChatEntry& entry: g_MultiplayerMan.GetChatLog()) {
				        if (entry.Scope == 1 && entry.SenderSlot == g_MultiplayerMan.GetLocalSlot() && entry.Text == "team secret") {
					        return true;
				        }
			        }
			        return false;
		        },
		        15000)) {
			return fail("client team chat not relayed to own team");
		}
		if (!waitFor([&]() { return g_MultiplayerMan.IsMatchRunning(); }, 30000)) {
			return fail("match did not start");
		}
		if (!g_MultiplayerMan.HasRoster()) {
			return fail("roster missing after start");
		}
		if (!runTicks(5, 30000)) {
			return fail("client lockstep ticks failed");
		}
		std::string activityType;
		std::string activityName;
		g_MultiplayerMan.ConsumeStartActivityRequest(activityType, activityName);
		if (!waitForMatchEnded(64, 15000)) {
			return fail("client did not observe applied MatchEnded");
		}
		return pass("ticks=5 end=1");
	}

	if (role == "host-password") {
		LobbyHostConfig config;
		config.Port = s_NetConfig.Port;
		config.MaxPlayers = 4;
		config.HostName = playerName;
		const char* envPassword = std::getenv("CCCP_LOBBY_TEST_PASSWORD");
		if (!envPassword || envPassword[0] == '\0') {
			return fail("CCCP_LOBBY_TEST_PASSWORD not set");
		}
		std::string testPassword(envPassword);
		if (testPassword.size() > RTE::NetCrypto::c_MaxPasswordBytes) {
			RTE::NetCrypto::WipeString(testPassword);
			return fail("CCCP_LOBBY_TEST_PASSWORD too long");
		}
		config.Password = testPassword;
		RTE::NetCrypto::WipeString(testPassword);
		if (!g_MultiplayerMan.StartHostingLobby(config)) {
			RTE::NetCrypto::WipeString(config.Password);
			return fail("StartHostingLobby failed");
		}
		RTE::NetCrypto::WipeString(config.Password);
		const auto startTime = Clock::now();
		bool admitted = false;
		for (;;) {
			g_MultiplayerMan.Poll();
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			for (const LobbySlotInfo& slot: current.Slots) {
				if (slot.Remote && slot.Human) {
					admitted = true;
				}
			}
			if (current.RejectedJoins > 0) {
				// Hold the host briefly so the typed HandshakeReject frame is flushed/read before exit.
				const auto holdStart = Clock::now();
				while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - holdStart).count() < 1500) {
					g_MultiplayerMan.Poll();
					sleepMs(20);
				}
				break;
			}
			if (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count() > 45000) {
				break;
			}
			sleepMs(10);
		}
		const LobbySnapshot finalSnapshot = g_MultiplayerMan.GetLobbySnapshot();
		if (admitted || finalSnapshot.RejectedJoins == 0) {
			return fail("password lobby did not reject the client (rejected=" + std::to_string(finalSnapshot.RejectedJoins) + " admitted=" + std::string(admitted ? "1" : "0") + ")");
		}
		if (finalSnapshot.State != LobbyState::InLobby && finalSnapshot.State != LobbyState::Hosting) {
			return fail("password lobby state changed unexpectedly");
		}
		if (!finalSnapshot.PasswordRequired) {
			return fail("password lobby did not advertise PasswordRequired");
		}
		return pass("locked");
	}

	if (role == "client-expect-password" || role == "client-expect-full" || role == "client-timeout") {
		LobbyJoinConfig config;
		config.Address = s_NetConfig.JoinHostPort;
		config.DefaultPort = s_NetConfig.Port;
		config.PlayerName = playerName;
		config.TimeoutMs = role == "client-timeout" ? s_NetConfig.JoinTimeoutMs : 5000;
		if (role == "client-timeout") {
			config.TimeoutMs = 500;
		}
		if (!g_MultiplayerMan.StartJoiningLobby(config)) {
			// StartJoiningLobby can fail immediately only for malformed input; treat typed failure below.
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			if (role == "client-timeout" && current.State == LobbyState::Error) {
				return pass("typed-error");
			}
			return fail("StartJoiningLobby failed");
		}
		const LobbyFailureReason expected = role == "client-expect-password" ? LobbyFailureReason::PasswordRequired : (role == "client-expect-full" ? LobbyFailureReason::Full : LobbyFailureReason::Timeout);
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        return current.State == LobbyState::Error && current.Failure == expected;
		        },
		        45000)) {
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			return fail("expected typed failure not observed: state=" + std::to_string(static_cast<int>(current.State)) + " failure=" + std::to_string(static_cast<int>(current.Failure)) + " detail=" + current.ErrorDetail);
		}
		return pass("typed-error");
	}

	if (role == "host-full") {
		LobbyHostConfig config;
		config.Port = s_NetConfig.Port;
		config.MaxPlayers = 2;
		config.HostName = playerName;
		if (!g_MultiplayerMan.StartHostingLobby(config)) {
			return fail("StartHostingLobby failed");
		}
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        for (const LobbySlotInfo& slot: current.Slots) {
				        if (slot.Remote && slot.Human) {
					        return true;
				        }
			        }
			        return false;
		        },
		        45000)) {
			return fail("first client did not join");
		}
		const auto startTime = Clock::now();
		bool sawRejected = false;
		for (;;) {
			g_MultiplayerMan.Poll();
			if (g_MultiplayerMan.GetLobbySnapshot().RejectedJoins > 0) {
				sawRejected = true;
				// Keep the host alive long enough for the rejected client to read the typed Full reject
				// and for the holder to observe the close before this process exits (no close race).
				// The holder stays connected until this process closes, so slot 1 is never freed early.
				const auto holdStart = Clock::now();
				while (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - holdStart).count() < 3000) {
					g_MultiplayerMan.Poll();
					sleepMs(20);
				}
				break;
			}
			if (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count() > 45000) {
				break;
			}
			sleepMs(10);
		}
		if (!sawRejected) {
			return fail("full lobby did not reject the extra client");
		}
		return pass("full");
	}

	if (role == "client-hold") {
		LobbyJoinConfig config;
		config.Address = s_NetConfig.JoinHostPort;
		config.DefaultPort = s_NetConfig.Port;
		config.PlayerName = playerName;
		config.TimeoutMs = 5000;
		if (!g_MultiplayerMan.StartJoiningLobby(config)) {
			return fail("StartJoiningLobby failed");
		}
		const auto rosterStartTime = Clock::now();
		for (;;) {
			g_MultiplayerMan.Poll();
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			if (current.LocalSlot < static_cast<uint8_t>(Players::MaxPlayerCount) && current.State == LobbyState::InLobby && !current.Slots[current.LocalSlot].PlayerName.empty()) {
				// Marker used by Tools/net_lobby_test.py to launch the late client only after this holder
				// is admitted (removes the startup race where either client could take the only slot).
				std::cout << "LOBBY_TEST_READY client-hold joined" << std::endl;
				break;
			}
			if (current.State == LobbyState::Error || g_MultiplayerMan.HasFatalError()) {
				// The host closed (e.g. host-full exited after rejecting the extra client) before the holder
				// observed the roster: treat this race as the expected host-closed outcome.
				return pass("host-closed");
			}
			if (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - rosterStartTime).count() > 45000) {
				return fail("lobby roster not received");
			}
			sleepMs(10);
		}
		const auto startTime = Clock::now();
		for (;;) {
			g_MultiplayerMan.Poll();
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			if (current.State == LobbyState::Error || g_MultiplayerMan.HasFatalError()) {
				return pass("host-closed");
			}
			// Hold the only remote slot until the host closes (host-full exits 3 s after it rejects the
			// late client). The late client's cold data load takes 17-24 s before it connects, so a
			// short hold released slot 1 early and admitted the late client instead of rejecting it
			// (P2 `full_late` flake). Keep the holder alive well past the late client's cold-start
			// bound (150 s guard; test teardown kills the holder after the scenario, and the lobby
			// test's 240 s overall budget still applies).
			if (std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count() > 150000) {
				break;
			}
			sleepMs(10);
		}
		return fail("host did not close");
	}

	return fail("unknown role");
}

/// <summary>
/// Headless Phase 8 mod-sync scripted test role (`-net-modsync-test <role>`). Loopback only, isolated by
/// temp settings (CCCP_SETTINGSPATH) and a python-managed temp mod under Mods/.
/// Roles: host (offers sync), host-nosync (default typed ModMismatch reject), client-expect-mismatch,
/// client-expect-manifest-fail (local manifest failure before zero-digest handshake), client-decline,
/// client-accept (no overwrite consent), client-accept-overwrite, client-decline-overwrite.
/// </summary>
static bool RunModSyncHeadlessTest(const std::string& role) {
	using Clock = std::chrono::steady_clock;
	const auto sleepMs = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
	auto waitFor = [&](auto&& predicate, int timeoutMs) -> bool {
		const auto startTime = Clock::now();
		for (;;) {
			g_MultiplayerMan.Poll();
			if (predicate()) {
				return true;
			}
			const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - startTime).count();
			if (elapsed > timeoutMs) {
				return false;
			}
			sleepMs(5);
		}
	};
	auto pass = [&](const std::string& detail) {
		std::cout << "MODSYNC_TEST_PASS " << role << " " << detail << std::endl;
		return true;
	};
	auto fail = [&](const std::string& detail) {
		std::cout << "MODSYNC_TEST_FAIL " << role << " " << detail << std::endl;
		return false;
	};
	const std::string defaultName = role.rfind("client", 0) == 0 ? "Client" : "Host";
	const std::string playerName = s_NetConfig.PlayerName.empty() ? defaultName : s_NetConfig.PlayerName;
	g_MultiplayerMan.SetLocalInputProvider([](uint32_t, int, PlayerInputFrame& outFrame) { outFrame.Reset(); });

	if (role == "host" || role == "host-nosync") {
		LobbyHostConfig config;
		config.Port = s_NetConfig.Port;
		config.MaxPlayers = 2;
		config.HostName = playerName;
		config.ActivityType = s_NetConfig.ActivityType;
		config.ActivityName = s_NetConfig.ActivityName;
		config.ScenarioName = s_NetConfig.ScenarioName;
		config.AllowModSync = role == "host";
		if (!g_MultiplayerMan.StartHostingLobby(config)) {
			return fail("StartHostingLobby failed");
		}
		if (role == "host-nosync") {
			if (!waitFor([&]() { return g_MultiplayerMan.GetLobbySnapshot().ModMismatchCount > 0; }, 45000)) {
				return fail("mismatched client was not rejected");
			}
			return pass("mismatch-rejected");
		}
		if (!waitFor(
		        [&]() {
			        const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
			        if (snapshot.State == ModSyncState::CompletedRestartRequired) {
				        return true;
			        }
			        const LobbySnapshot lobby = g_MultiplayerMan.GetLobbySnapshot();
			        return lobby.ModMismatchDetail.find("mods synced and verified") != std::string::npos || lobby.ModMismatchDetail.find("declined mod sync") != std::string::npos || lobby.ModMismatchDetail.find("mod sync failed") != std::string::npos || lobby.ModMismatchDetail.find("mod sync error") != std::string::npos;
		        },
		        60000)) {
			const LobbySnapshot lobby = g_MultiplayerMan.GetLobbySnapshot();
			return fail("no sync outcome detail=" + lobby.ModMismatchDetail);
		}
		const LobbySnapshot lobby = g_MultiplayerMan.GetLobbySnapshot();
		if (lobby.ModMismatchDetail.find("mods synced and verified") != std::string::npos) {
			return pass("synced digest=" + g_MultiplayerMan.GetLocalManifestDigestHex());
		}
		return pass("outcome=" + lobby.ModMismatchDetail);
	}

	LobbyJoinConfig config;
	config.Address = s_NetConfig.JoinHostPort;
	config.DefaultPort = s_NetConfig.Port;
	config.PlayerName = playerName;
	config.TimeoutMs = 30000;
	if (!g_MultiplayerMan.StartJoiningLobby(config)) {
		if (role == "client-expect-manifest-fail") {
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			if (current.ErrorDetail.find("manifest") != std::string::npos) {
				return pass("manifest-failure");
			}
		}
		return fail("StartJoiningLobby failed");
	}

	if (role == "client-expect-manifest-fail") {
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        return current.State == LobbyState::Error && current.ErrorDetail.find("manifest") != std::string::npos;
		        },
		        15000)) {
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			return fail("expected manifest failure: state=" + std::to_string(static_cast<int>(current.State)) + " detail=" + current.ErrorDetail);
		}
		return pass("manifest-failure");
	}

	if (role == "client-expect-mismatch") {
		if (!waitFor(
		        [&]() {
			        const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			        return current.State == LobbyState::Error && current.Failure == LobbyFailureReason::ModMismatch;
		        },
		        45000)) {
			const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
			return fail("expected ModMismatch failure: state=" + std::to_string(static_cast<int>(current.State)) + " failure=" + std::to_string(static_cast<int>(current.Failure)) + " detail=" + current.ErrorDetail);
		}
		const LobbySnapshot current = g_MultiplayerMan.GetLobbySnapshot();
		if (current.ModMismatchDetail.empty() || current.LocalManifestDigest.empty()) {
			return fail("mismatch summary missing");
		}
		return pass("typed-error");
	}

	if (!waitFor(
	        [&]() {
		        const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		        return snapshot.State == ModSyncState::OfferPending || snapshot.State == ModSyncState::Failed;
	        },
	        45000)) {
		return fail("no sync offer");
	}
	{
		const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (snapshot.State == ModSyncState::Failed) {
			return fail("sync failed before offer: " + snapshot.ErrorDetail);
		}
	}
	if (role == "client-decline") {
		if (!g_MultiplayerMan.DeclineModSync()) {
			return fail("DeclineModSync failed");
		}
		if (!waitFor([&]() { return g_MultiplayerMan.GetModSyncSnapshot().State == ModSyncState::Declined; }, 5000)) {
			return fail("decline not observed");
		}
		return pass("declined");
	}
	if (role == "client-accept" || role == "client-accept-overwrite" || role == "client-decline-overwrite") {
		// Preview gating: host sends bounded pre-consent previews independent of Accept; wait until every
		// offered module's preview file list has arrived before deciding/sending Accept.
		if (!waitFor(
		        [&]() {
			        const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
			        return snapshot.State == ModSyncState::Failed || (snapshot.State == ModSyncState::OfferPending && snapshot.PreviewComplete);
		        },
		        30000)) {
			const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
			return fail("preview file list did not complete: state=" + std::string(MultiplayerMan::ModSyncStateName(snapshot.State)) + " detail=" + snapshot.ErrorDetail);
		}
		const ModSyncSnapshot previewSnapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (previewSnapshot.State == ModSyncState::Failed) {
			return fail("sync failed before preview complete: " + previewSnapshot.ErrorDetail);
		}
		if (previewSnapshot.Modules.empty()) {
			return fail("offer has no modules after preview complete");
		}
		size_t previewFilesSeen = 0;
		for (const ModSyncModuleInfo& module: previewSnapshot.Modules) {
			if (!module.PreviewComplete || module.PreviewFiles.empty() || module.DigestHex.size() != 64) {
				return fail("preview/file list missing for module " + module.Name);
			}
			if (module.PreviewTruncated != (module.FileCount > module.PreviewFiles.size())) {
				return fail("preview truncation flag inconsistent for module " + module.Name);
			}
			previewFilesSeen += module.PreviewFiles.size();
		}
		const bool allowOverwrite = role == "client-accept-overwrite";
		if (!g_MultiplayerMan.AcceptModSync(allowOverwrite)) {
			return fail("AcceptModSync failed");
		}
		if (!waitFor(
		        [&]() {
			        const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
			        return snapshot.State == ModSyncState::CompletedRestartRequired || snapshot.State == ModSyncState::Failed || snapshot.State == ModSyncState::Declined;
		        },
		        60000)) {
			const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
			return fail("sync did not finish: state=" + std::string(MultiplayerMan::ModSyncStateName(snapshot.State)) + " detail=" + snapshot.ErrorDetail);
		}
		const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (role == "client-decline-overwrite") {
			if (snapshot.State != ModSyncState::Declined) {
				return fail("expected decline without overwrite consent: state=" + std::string(MultiplayerMan::ModSyncStateName(snapshot.State)) + " detail=" + snapshot.ErrorDetail);
			}
			return pass("declined-overwrite");
		}
		if (snapshot.State != ModSyncState::CompletedRestartRequired || !snapshot.RestartRequired) {
			return fail("sync result state=" + std::string(MultiplayerMan::ModSyncStateName(snapshot.State)) + " detail=" + snapshot.ErrorDetail);
		}
		if (snapshot.FilesTotal == 0 || snapshot.FilesCompleted != snapshot.FilesTotal) {
			return fail("file count mismatch " + std::to_string(snapshot.FilesCompleted) + "/" + std::to_string(snapshot.FilesTotal));
		}
		return pass("files=" + std::to_string(snapshot.FilesCompleted) + " preview=" + std::to_string(previewFilesSeen) + " bytes=" + std::to_string(snapshot.BytesCompleted) + " digest=" + g_MultiplayerMan.GetLocalManifestDigestHex());
	}

	return fail("unknown role");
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
	InstallTerminationSignalHandlers();

	HandleEarlyMainArgs(argc, argv);

	if (!s_NetLogPath.empty()) {
		RTE::NetLog::Instance().Configure(s_NetLogPath);
	}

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
	RTE::NetCrypto::WipeString(s_NetConfig.Password);

	if (s_NetSelfTest) {
		const bool netSelfTestPassed = NetSelfTest::Run(s_NetSelfTestFuzz, s_NetSelfTestManifest, s_NetSelfTestModSync, s_NetSelfTestSecurity, s_NetSelfTestResync);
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
		DestroyManagers();
		allegro_exit();
		SDL_Quit();
		return selfTestPassed ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	if (!s_LobbyTestRole.empty()) {
		const bool lobbyTestPassed = RunLobbyHeadlessTest(s_LobbyTestRole);
		DestroyManagers();
		allegro_exit();
		SDL_Quit();
		return lobbyTestPassed ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	if (!s_ModSyncTestRole.empty()) {
		const bool modSyncTestPassed = RunModSyncHeadlessTest(s_ModSyncTestRole);
		DestroyManagers();
		allegro_exit();
		SDL_Quit();
		return modSyncTestPassed ? EXIT_SUCCESS : EXIT_FAILURE;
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
				RTE::NetLog::Instance().Log(0, "net_start_error", "reason=" + RTE::NetLog::SanitizeValue(netActivityError, 180));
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
				if (s_DedicatedHostMode) {
					LobbyHostConfig hostConfig;
					hostConfig.Port = s_NetConfig.Port;
					hostConfig.TotalSlots = s_NetConfig.Slots;
					hostConfig.MaxPlayers = s_NetConfig.Humans;
					hostConfig.RequireEncryption = s_NetConfig.RequireEncryption;
					hostConfig.InputLogPath = s_NetConfig.InputLogPath;
					// (Phase 9 password is read from CCCP_NET_PASSWORD below; never from argv/logs.)
					hostConfig.AllowModSync = s_NetConfig.AllowModSync;
					hostConfig.HostName = s_NetConfig.PlayerName.empty() ? "Host" : s_NetConfig.PlayerName;
					hostConfig.ActivityType = s_NetConfig.ActivityType;
					hostConfig.ActivityName = s_NetConfig.ActivityName;
					hostConfig.ScenarioName = s_NetConfig.ScenarioName;
					hostConfig.DedicatedHost = true;
					hostConfig.AutoStart = s_NetConfig.AutoStart;
					std::string envPassword;
					if (const char* envPasswordValue = std::getenv("CCCP_NET_PASSWORD")) {
						if (envPasswordValue[0] != '\0') {
							envPassword.assign(envPasswordValue);
						}
					}
					if (envPassword.size() > RTE::NetCrypto::c_MaxPasswordBytes) {
						RTE::NetCrypto::WipeString(envPassword);
						std::cerr << "NET ERROR: network password from environment exceeds " << RTE::NetCrypto::c_MaxPasswordBytes << " bytes" << std::endl;
						s_NetActivityStartFailed = true;
						System::SetQuit();
					}
					if (hostConfig.AllowModSync && (hostConfig.RequireEncryption || !envPassword.empty())) {
						RTE::NetCrypto::WipeString(envPassword);
						hostConfig.Password.clear();
						std::cerr << "NET ERROR: mod sync cannot be combined with encryption or a password (secure mode)" << std::endl;
						s_NetActivityStartFailed = true;
						System::SetQuit();
					}
					hostConfig.Password = envPassword;
					const bool hasPassword = !envPassword.empty();
					RTE::NetCrypto::WipeString(envPassword);
					if (s_NetActivityStartFailed) {
						RTE::NetCrypto::WipeString(hostConfig.Password);
					} else if (!g_MultiplayerMan.StartHostingLobby(hostConfig)) {
						const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
						const std::string detail = snapshot.ErrorDetail.empty() ? "failed to start dedicated host" : snapshot.ErrorDetail;
						std::cerr << "NET ERROR: " << detail << std::endl;
						RTE::NetLog::Instance().Log(0, "host_start_error", "detail=" + RTE::NetLog::SanitizeValue(detail, 180));
						s_NetActivityStartFailed = true;
						System::SetQuit();
					} else {
						RTE::NetLog::Instance().LogFields(0, "dedicated_host_start", {{"port", std::to_string(s_NetConfig.Port)}, {"slots", std::to_string(static_cast<int>(s_NetConfig.Slots))}, {"maxplayers", std::to_string(static_cast<int>(s_NetConfig.Humans))}, {"autostart", s_NetConfig.AutoStart ? "1" : "0"}, {"login", hasPassword ? "required" : "none"}, {"encryption_required", s_NetConfig.RequireEncryption ? "1" : "0"}, {"activity", s_NetConfig.ActivityType + "/" + s_NetConfig.ActivityName}});
						if (!s_NetConfig.InputLogPath.empty()) {
							g_MultiplayerMan.StartInputLogRecording(s_NetConfig.InputLogPath);
						}
					}
					RTE::NetCrypto::WipeString(hostConfig.Password);
				} else {
					g_MultiplayerMan.Start();
				}
			}
		} else if (!s_NetReplayPath.empty()) {
			std::string replayError;
			if (!g_MultiplayerMan.StartReplay(s_NetReplayPath, replayError)) {
				s_ReplayStartError = replayError.empty() ? "replay start failed" : replayError;
				std::cerr << "NET ERROR: replay failed: " << s_ReplayStartError << std::endl;
				RTE::NetLog::Instance().LogFields(0, "error", {{"kind", "replay_start"}, {"detail", s_ReplayStartError}});
				s_NetActivityStartFailed = true;
				System::SetQuit();
			}
		}

		// Net launch / dedicated host / replay always start their Activity through the network/replay start
		// barrier; never pre-arm a local RestartActivity from -activity/-save flags before that barrier.
		if (!s_NetConfig.Enabled && !s_DedicatedHostMode && s_NetReplayPath.empty()) {
			if (!g_ActivityMan.Initialize()) {
				RunMenuLoop();
			}
		}

		RunGameLoop();

		if (!s_NetReplayPath.empty()) {
			const MultiplayerMan::Status replayStatus = g_MultiplayerMan.GetStatus();
			const uint64_t finalHash = replayStatus.ReplayFinalHash;
			const bool replayFailed = s_NetActivityStartFailed || !g_MultiplayerMan.IsReplayFinished() || g_MultiplayerMan.HasReplayMismatch() || g_MultiplayerMan.HasFatalError();
			if (replayFailed) {
				std::string replayDetail = s_ReplayStartError;
				if (replayDetail.empty()) {
					replayDetail = g_MultiplayerMan.GetReplayError();
				}
				if (replayDetail.empty()) {
					replayDetail = replayStatus.ErrorDetail;
				}
				if (replayDetail.empty()) {
					replayDetail = g_MultiplayerMan.IsReplayFinished() ? "unknown replay failure" : "replay did not reach recorded EndRecord.FinalTick";
				}
				std::cerr << "NET REPLAY FAILED ticks=" << replayStatus.CompletedSimTicks << " hash=" << finalHash << " detail=" << replayDetail << std::endl;
			} else {
				std::cout << "NET REPLAY OK ticks=" << replayStatus.CompletedSimTicks << " finalHash=" << finalHash << std::endl;
			}
		}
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

	// Capture network/replay failure state before DestroyManagers resets manager internals.
	const bool replayFailedBeforeDestroy = !s_NetReplayPath.empty() && (s_NetActivityStartFailed || !g_MultiplayerMan.IsReplayFinished() || g_MultiplayerMan.HasReplayMismatch() || g_MultiplayerMan.HasFatalError());
	const bool netFailed = s_NetActivityStartFailed || replayFailedBeforeDestroy || (g_MultiplayerMan.IsNetRequested() && g_MultiplayerMan.HasFatalError());

	DestroyManagers();
	RTE::NetLog::Instance().Shutdown();

	allegro_exit();
	SDL_Quit();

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
