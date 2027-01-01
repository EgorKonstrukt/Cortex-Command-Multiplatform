#include "SettingsMan.h"
#include "ConsoleMan.h"
#include "CameraMan.h"
#include "MovableMan.h"
#include "WindowMan.h"
#include "FrameMan.h"
#include "PostProcessMan.h"
#include "AudioMan.h"
#include "PerformanceMan.h"
#include "UInputMan.h"
#include "System.h"
#include "DeterminismChecker.h"
#include "SimConfig.h"
#include "NetProtocol.h"

#include <cctype>

using namespace RTE;

const std::string SettingsMan::c_ClassName = "SettingsMan";

namespace {
	bool SanitizeFavoriteEntry(const std::string& input, std::string& outValue) {
		outValue.clear();
		if (input.empty() || input.size() > 96) {
			return false;
		}
		for (const char character: input) {
			const unsigned char byte = static_cast<unsigned char>(character);
			if (byte < 0x20 || byte > 0x7E) {
				return false;
			}
		}
		size_t begin = 0;
		while (begin < input.size() && input[begin] == ' ') {
			++begin;
		}
		size_t end = input.size();
		while (end > begin && input[end - 1] == ' ') {
			--end;
		}
		if (end <= begin) {
			return false;
		}
		outValue = input.substr(begin, end - begin);
		return true;
	}
} // namespace

bool SettingsMan::AddMultiplayerFavorite(const std::string& favorite) {
	std::string sanitized;
	if (!SanitizeFavoriteEntry(favorite, sanitized)) {
		return false;
	}
	if (std::find(m_MultiplayerFavorites.begin(), m_MultiplayerFavorites.end(), sanitized) != m_MultiplayerFavorites.end()) {
		return false;
	}
	if (m_MultiplayerFavorites.size() >= 32) {
		return false;
	}
	m_MultiplayerFavorites.push_back(sanitized);
	return true;
}

bool SettingsMan::RemoveMultiplayerFavorite(const std::string& favorite) {
	std::string sanitized;
	if (!SanitizeFavoriteEntry(favorite, sanitized)) {
		return false;
	}
	const auto found = std::find(m_MultiplayerFavorites.begin(), m_MultiplayerFavorites.end(), sanitized);
	if (found == m_MultiplayerFavorites.end()) {
		return false;
	}
	m_MultiplayerFavorites.erase(found);
	return true;
}

void SettingsMan::Clear() {
	m_SettingsPath = System::GetUserdataDirectory() + "Settings.ini";
	m_SettingsNeedOverwrite = false;

	m_FlashOnBrainDamage = true;
	m_BlipOnRevealUnseen = false;
	m_UnheldItemsHUDDisplayRange = 25 * c_PPM;
	m_AlwaysDisplayUnheldItemsInStrategicMode = true;
	m_SubPieMenuHoverOpenDelay = 1000;
	m_EndlessMetaGameMode = false;
	m_EnableCrabBombs = false;
	m_CrabBombThreshold = 42;
	m_ShowEnemyHUD = true;
	m_EnableSmartBuyMenuNavigation = true;
	m_AutomaticGoldDeposit = true;

	m_TouchControlsScale = 1.0F;
	m_TouchControlsOpacity = 0.85F;
	m_TouchAimSensitivity = 1.0F;
	m_TouchStickDeadzone = 0.14F;
	m_TouchAutoFire = true;
	m_TouchLeftHanded = false;
#ifdef __ANDROID__
	m_UIFrostedGlass = false; // Frosted glass is off by default on Android to avoid extra full-screen blur passes on mobile.
#else
	m_UIFrostedGlass = true;
#endif
	m_FrameLimitMode = FrameLimit60;
#ifdef __ANDROID__
	m_HighResHUDEnabled = false;
#else
	m_HighResHUDEnabled = true;
#endif
	m_GraphicsQuality = GraphicsQualityPreset::Balanced;
	m_GraphicsQualityPropertyLoaded = false;
#ifdef __ANDROID__
	m_RenderScale = 1.5F;
#else
	m_RenderScale = 0.0F;
#endif
	m_UIMenuScale = 1.0F;
	m_UIMenuScaleChanged = false;
	m_ReopenSettingsAfterUIReload = false;

	m_NetworkServerAddress = "127.0.0.1:8000";
	m_PlayerNetworkName = "Dummy";
	m_NATServiceAddress = "127.0.0.1:61111";
	m_NATServerName = "DefaultServerName";
	m_NATServerPassword = "DefaultServerPassword";
	m_UseExperimentalMultiplayerSpeedBoosts = true;
	m_MultiplayerPort = 47600;
	m_MultiplayerFavorites.clear();
	m_EnableUPnP = false;

	m_AllowSavingToBase = false;
	m_ShowForeignItems = true;
	m_ShowMetaScenes = false;

	m_DisableLuaJIT = false;
	m_EnableLuaDebugging = false;
	m_RecommendedMOIDCount = 512;
	m_SceneBackgroundAutoScaleMode = 1;
	m_DisableFactionBuyMenuThemes = false;
	m_DisableFactionBuyMenuThemeCursors = false;
	m_PathFinderGridNodeSize = SCENEGRIDSIZE;
	m_AIUpdateInterval = 2;
	m_NumberOfLuaStatesOverride = -1;
	m_ForceImmediatePathingRequestCompletion = false;

#ifdef __ANDROID__
	m_SkipIntro = true; // The 90 second cinematic intro is skipped by default on mobile; can be re-enabled in settings.
#else
	m_SkipIntro = false;
#endif
	m_ShowToolTips = true;
	m_DisableLoadingScreenProgressReport = true;
	m_LoadingScreenProgressReportPrecision = 100;
	m_MenuTransitionDurationMultiplier = 1.0F;
	m_UIFont = "Inter";

	m_DrawAtomGroupVisualizations = false;
	m_DrawHandAndFootGroupVisualizations = false;
	m_DrawLimbPathVisualizations = false;
	m_PrintDebugInfo = false;
	m_MeasureModuleLoadTime = false;

	m_DisabledMods.clear();
	m_EnabledGlobalScripts.clear();
}

int SettingsMan::Initialize() {
	if (const char* settingsTempPath = std::getenv("CCCP_SETTINGSPATH")) {
		m_SettingsPath = std::string(settingsTempPath);
	}

	m_GraphicsQualityPropertyLoaded = false;
	Reader settingsReader(m_SettingsPath, false, nullptr, true, true);

	if (!settingsReader.ReaderOK()) {
		Writer settingsWriter(m_SettingsPath);
		RTEAssert(settingsWriter.WriterOK(), "After failing to open the " + m_SettingsPath + ", could not then even create a new one to save settings to!\nAre you trying to run the game from a read-only disk?\nYou need to install the game to a writable area before running it!");

		// Settings file doesn't need to be populated with anything right now besides this manager's ClassName for serialization. It will be overwritten with the full list of settings with default values from all the managers before modules start loading.
		settingsWriter.ObjectStart(GetClassName());
		settingsWriter.EndWrite();

		m_SettingsNeedOverwrite = true;

		Reader newSettingsReader(m_SettingsPath, false, nullptr, false, true);
		return Serializable::Create(newSettingsReader);
	}

	int failureCode = Serializable::Create(settingsReader);

	// Settings files created before the GraphicsQuality key existed keep their existing glass/HUD/frame/resolution choices
	// instead of being forced into a preset. A missing RenderScale key keeps the platform default (Auto on desktop, 1.5x on Android);
	// explicit RenderScale values are normalized to the supported scales by SetRenderScale.
	if (!m_GraphicsQualityPropertyLoaded) {
		m_GraphicsQuality = GraphicsQualityPreset::Custom;
	}

	if (GetAnyExperimentalSettingsEnabled()) {
		// Show a message box to annoy people as much as possible while they're using experimental settings, so they can't leave it on accidentally
		RTEError::ShowMessageBox("Experimental settings are enabled!\nThis may break mods, crash the game, corrupt saves or worse.\nUse at your own risk.");
	}

	return failureCode;
}

void SettingsMan::SetPlayerNetworkName(const std::string& newName) {
	std::string normalized;
	if (!NetProtocol::NormalizePlayerName(newName, normalized) || normalized.empty()) {
		m_PlayerNetworkName = "Dummy";
		return;
	}
	m_PlayerNetworkName = normalized;
}

void SettingsMan::UpdateSettingsFile() const {
	// Never persist frozen match/deterministic SimConfig values into the user's Settings.ini.
	SimConfig::PersistenceGuard persistenceGuard;
	Writer settingsWriter(m_SettingsPath);
	g_SettingsMan.Save(settingsWriter);
}

std::string SettingsMan::FrameLimitModeToString(FrameLimitMode mode) {
	switch (mode) {
		case FrameLimitDisplay:
			return "Display";
		case FrameLimitUnlimited:
			return "Unlimited";
		case FrameLimit60:
		default:
			return "60";
	}
}

std::string SettingsMan::GraphicsQualityToString(GraphicsQualityPreset preset) {
	switch (preset) {
		case GraphicsQualityPreset::Performance:
			return "Performance";
		case GraphicsQualityPreset::High:
			return "High";
		case GraphicsQualityPreset::Custom:
			return "Custom";
		case GraphicsQualityPreset::Balanced:
		default:
			return "Balanced";
	}
}

SettingsMan::GraphicsQualityPreset SettingsMan::GraphicsQualityFromString(const std::string& value) {
	std::string lower = value;
	std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	if (lower == "performance") {
		return GraphicsQualityPreset::Performance;
	}
	if (lower == "high") {
		return GraphicsQualityPreset::High;
	}
	if (lower == "custom") {
		return GraphicsQualityPreset::Custom;
	}
	return GraphicsQualityPreset::Balanced;
}

int SettingsMan::GetNumberOfLuaStatesOverride() const {
	constexpr int luaStatesWhenCheckingDeterminism = 4;
	if (m_NumberOfLuaStatesOverride == -1 && DeterminismChecker::IsActive()) {
		return luaStatesWhenCheckingDeterminism;
	}
	return m_NumberOfLuaStatesOverride;
}

int SettingsMan::ReadProperty(const std::string_view& propName, Reader& reader) {
	StartPropertyList(return Serializable::ReadProperty(propName, reader));

	MatchProperty("PaletteFile", { reader >> g_FrameMan.m_PaletteFile; });
	MatchProperty("ResolutionX", { reader >> g_WindowMan.m_ResX; });
	MatchProperty("ResolutionY", { reader >> g_WindowMan.m_ResY; });
	MatchProperty("ResolutionMultiplier", { reader >> g_WindowMan.m_ResMultiplier; });
	MatchProperty("EnableVSync", { reader >> g_WindowMan.m_EnableVSync; });
	MatchProperty("FrameLimit", {
		// Accept canonical strings ("60", "Display", "Unlimited"), case-insensitive aliases, and numeric values matching the FrameLimitMode enum (0 = 60, 1 = Display, 2 = Unlimited).
		std::string value = reader.ReadPropValue();
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (value == "display" || value == "vsync" || value == "1") {
			m_FrameLimitMode = FrameLimitDisplay;
		} else if (value == "unlimited" || value == "off" || value == "2") {
			m_FrameLimitMode = FrameLimitUnlimited;
		} else {
			// Covers "60" and "0", plus any unknown value, mapped to the default 60 FPS limiter.
			m_FrameLimitMode = FrameLimit60;
		}
	});
	MatchProperty("HighResHUDEnabled", { reader >> m_HighResHUDEnabled; });
	MatchProperty("GraphicsQuality", {
		m_GraphicsQuality = GraphicsQualityFromString(reader.ReadPropValue());
		m_GraphicsQualityPropertyLoaded = true;
	});
	MatchProperty("RenderScale", {
		// Accept numeric values such as "0", "1", "1.5", "2", "3", "4"; unsupported explicit values snap to the nearest supported scale
		// (1, 1.5, 2, 3, 4), and unknown/invalid text, non-positive or NaN values fall back to Auto.
		float value = 0.0F;
		try {
			value = std::stof(reader.ReadPropValue());
		} catch (...) {
			value = 0.0F;
		}
		SetRenderScale(value);
	});
	MatchProperty("ScreenScalingFilter", { reader >> g_WindowMan.m_ScreenScalingFilter; });
	MatchProperty("Fullscreen", { reader >> g_WindowMan.m_Fullscreen; });
	MatchProperty("UseMultiDisplays", { reader >> g_WindowMan.m_UseMultiDisplays; });
	MatchProperty("LaunchMinimised", { reader >> g_WindowMan.m_LaunchMinimised; });
	MatchProperty("TwoPlayerSplitscreenVertSplit", { reader >> g_FrameMan.m_TwoPlayerVSplit; });
	MatchProperty("MasterVolume", { g_AudioMan.SetMasterVolume(std::stof(reader.ReadPropValue()) / 100.0F); });
	MatchProperty("MuteMaster", { reader >> g_AudioMan.m_MuteMaster; });
	MatchProperty("MusicVolume", { g_AudioMan.SetMusicVolume(std::stof(reader.ReadPropValue()) / 100.0F); });
	MatchProperty("MuteMusic", { reader >> g_AudioMan.m_MuteMusic; });
	MatchProperty("SoundVolume", { g_AudioMan.SetSoundsVolume(std::stof(reader.ReadPropValue()) / 100.0F); });
	MatchProperty("MuteSounds", { reader >> g_AudioMan.m_MuteSounds; });
	MatchProperty("MuteAudioOnFocusLoss", { reader >> g_AudioMan.m_MuteAudioOnFocusLoss; });
	MatchProperty("SoundPanningEffectStrength", {
		reader >> g_AudioMan.m_SoundPanningEffectStrength;

		//////////////////////////////////////////////////
		// TODO These need to be removed when our soundscape is sorted out. They're only here temporarily to allow for easier tweaking by pawnis.
	});
	MatchProperty("ListenerZOffset", { reader >> g_AudioMan.m_ListenerZOffset; });
	MatchProperty("MinimumDistanceForPanning", {
		reader >> g_AudioMan.m_MinimumDistanceForPanning;
		//////////////////////////////////////////////////
	});
	MatchProperty("ShowForeignItems", { reader >> m_ShowForeignItems; });
	MatchProperty("FlashOnBrainDamage", { reader >> m_FlashOnBrainDamage; });
	MatchProperty("BlipOnRevealUnseen", { reader >> m_BlipOnRevealUnseen; });
	MatchProperty("MaxUnheldItems", { reader >> g_MovableMan.m_MaxDroppedItems; });
	MatchProperty("UnheldItemsHUDDisplayRange", { SetUnheldItemsHUDDisplayRange(std::stof(reader.ReadPropValue())); });
	MatchProperty("AlwaysDisplayUnheldItemsInStrategicMode", { reader >> m_AlwaysDisplayUnheldItemsInStrategicMode; });
	MatchProperty("SubPieMenuHoverOpenDelay", { reader >> m_SubPieMenuHoverOpenDelay; });
	MatchProperty("EndlessMode", { reader >> m_EndlessMetaGameMode; });
	MatchProperty("EnableCrabBombs", { reader >> m_EnableCrabBombs; });
	MatchProperty("CrabBombThreshold", { reader >> m_CrabBombThreshold; });
	MatchProperty("ShowEnemyHUD", { reader >> m_ShowEnemyHUD; });
	MatchProperty("SmartBuyMenuNavigation", { reader >> m_EnableSmartBuyMenuNavigation; });
	MatchProperty("ScrapCompactingHeight", { reader >> g_SceneMan.m_ScrapCompactingHeight; });
	MatchProperty("AutomaticGoldDeposit", { reader >> m_AutomaticGoldDeposit; });
	MatchProperty("TouchControlsScale", { reader >> m_TouchControlsScale; SetTouchControlsScale(m_TouchControlsScale); });
	MatchProperty("TouchControlsOpacity", { reader >> m_TouchControlsOpacity; SetTouchControlsOpacity(m_TouchControlsOpacity); });
	MatchProperty("TouchAimSensitivity", { reader >> m_TouchAimSensitivity; SetTouchAimSensitivity(m_TouchAimSensitivity); });
	MatchProperty("TouchStickDeadzone", { reader >> m_TouchStickDeadzone; SetTouchStickDeadzone(m_TouchStickDeadzone); });
	MatchProperty("TouchAutoFire", { reader >> m_TouchAutoFire; });
	MatchProperty("TouchLeftHanded", { reader >> m_TouchLeftHanded; });
	MatchProperty("UIFrostedGlass", { reader >> m_UIFrostedGlass; });
	MatchProperty("UIMenuScale", { reader >> m_UIMenuScale; SetUIMenuScale(m_UIMenuScale); m_UIMenuScaleChanged = false; });
	MatchProperty("ScreenShakeStrength", { reader >> g_CameraMan.m_ScreenShakeStrength; });
	MatchProperty("ScreenShakeDecay", { reader >> g_CameraMan.m_ScreenShakeDecay; });
	MatchProperty("MaxScreenShakeTime", { reader >> g_CameraMan.m_MaxScreenShakeTime; });
	MatchProperty("DefaultShakePerUnitOfGibEnergy", { reader >> g_CameraMan.m_DefaultShakePerUnitOfGibEnergy; });
	MatchProperty("DefaultShakePerUnitOfRecoilEnergy", { reader >> g_CameraMan.m_DefaultShakePerUnitOfRecoilEnergy; });
	MatchProperty("DefaultShakeFromRecoilMaximum", { reader >> g_CameraMan.m_DefaultShakeFromRecoilMaximum; });
	MatchProperty("LaunchIntoActivity", { reader >> g_ActivityMan.m_LaunchIntoActivity; });
	MatchProperty("DefaultActivityType", {
		reader >> g_ActivityMan.m_DefaultActivityType;
		// The tutorial was its own Activity type before it became a GAScripted.
		if (g_ActivityMan.m_DefaultActivityType == "GATutorial") {
			g_ActivityMan.m_DefaultActivityType = "GAScripted";
		}
	});
	MatchProperty("DefaultActivityName", { reader >> g_ActivityMan.m_DefaultActivityName; });
	MatchProperty("DefaultSceneName", { reader >> g_SceneMan.m_DefaultSceneName; });
	MatchProperty("DisableLuaJIT", { reader >> m_DisableLuaJIT; });
	MatchProperty("EnableLuaDebugging", { reader >> m_EnableLuaDebugging; });
	MatchProperty("DisableCrashDialogs", { reader >> RTEError::s_DisableCrashDialogs; });
	MatchProperty("RecommendedMOIDCount", { reader >> m_RecommendedMOIDCount; });
	MatchProperty("SceneBackgroundAutoScaleMode", { SetSceneBackgroundAutoScaleMode(std::stoi(reader.ReadPropValue())); });
	MatchProperty("DisableFactionBuyMenuThemes", { reader >> m_DisableFactionBuyMenuThemes; });
	MatchProperty("DisableFactionBuyMenuThemeCursors", { reader >> m_DisableFactionBuyMenuThemeCursors; });
	MatchProperty("PathFinderGridNodeSize", { reader >> m_PathFinderGridNodeSize; });
	MatchProperty("AIUpdateInterval", { reader >> m_AIUpdateInterval; });
	MatchProperty("NumberOfLuaStatesOverride", { reader >> m_NumberOfLuaStatesOverride; });
	MatchProperty("ForceImmediatePathingRequestCompletion", { reader >> m_ForceImmediatePathingRequestCompletion; });
	MatchProperty("EnableParticleSettling", { reader >> g_MovableMan.m_SettlingEnabled; });
	MatchProperty("EnableMOSubtraction", { reader >> g_MovableMan.m_MOSubtractionEnabled; });
	MatchProperty("DeltaTime", { g_TimerMan.SetDeltaTimeSecs(std::stof(reader.ReadPropValue())); });
	MatchProperty("AllowSavingToBase", { reader >> m_AllowSavingToBase; });
	MatchProperty("ShowMetaScenes", { reader >> m_ShowMetaScenes; });
	MatchProperty("SkipIntro", { reader >> m_SkipIntro; });
	MatchProperty("ShowToolTips", { reader >> m_ShowToolTips; });
	MatchProperty("UIFont", { reader >> m_UIFont; if (m_UIFont.empty()) { m_UIFont = "Inter"; } });
	MatchProperty("CaseSensitiveFilePaths", { System::EnableFilePathCaseSensitivity(std::stoi(reader.ReadPropValue())); });
	MatchProperty("DisableLoadingScreenProgressReport", { reader >> m_DisableLoadingScreenProgressReport; });
	MatchProperty("LoadingScreenProgressReportPrecision", { reader >> m_LoadingScreenProgressReportPrecision; });
	MatchProperty("ConsoleScreenRatio", { g_ConsoleMan.SetConsoleScreenSize(std::stof(reader.ReadPropValue())); });
	MatchProperty("ConsoleUseMonospaceFont", { reader >> g_ConsoleMan.m_ConsoleUseMonospaceFont; });
	MatchProperty("AdvancedPerformanceStats", { reader >> g_PerformanceMan.m_AdvancedPerfStats; });
	MatchProperty("MenuTransitionDurationMultiplier", { SetMenuTransitionDurationMultiplier(std::stof(reader.ReadPropValue())); });
	MatchProperty("DrawAtomGroupVisualizations", { reader >> m_DrawAtomGroupVisualizations; });
	MatchProperty("DrawHandAndFootGroupVisualizations", { reader >> m_DrawHandAndFootGroupVisualizations; });
	MatchProperty("DrawLimbPathVisualizations", { reader >> m_DrawLimbPathVisualizations; });
	MatchProperty("DrawRaycastVisualizations", { reader >> g_SceneMan.m_DrawRayCastVisualizations; });
	MatchProperty("DrawPixelCheckVisualizations", { reader >> g_SceneMan.m_DrawPixelCheckVisualizations; });
	MatchProperty("PrintDebugInfo", { reader >> m_PrintDebugInfo; });
	MatchProperty("MeasureModuleLoadTime", { reader >> m_MeasureModuleLoadTime; });
	MatchProperty("VisibleAssemblyGroup", { m_VisibleAssemblyGroupsList.push_back(reader.ReadPropValue()); });
	MatchProperty("DisableMod", { m_DisabledMods.try_emplace(reader.ReadPropValue(), true); });
	MatchProperty("EnableGlobalScript", { m_EnabledGlobalScripts.try_emplace(reader.ReadPropValue(), true); });
	MatchProperty("PlayerNetworkName", {
		std::string loadedName = reader.ReadPropValue();
		std::string normalizedName;
		if (!NetProtocol::NormalizePlayerName(loadedName, normalizedName) || normalizedName.empty()) {
			normalizedName = "Dummy";
		}
		m_PlayerNetworkName = normalizedName;
	});
	MatchProperty("MultiplayerPort", {
		const std::string portText = reader.ReadPropValue();
		long portValue = 0;
		try {
			portValue = std::stol(portText);
		} catch (...) {
			portValue = 47600;
		}
		m_MultiplayerPort = (portValue >= 1 && portValue <= 65535) ? static_cast<uint16_t>(portValue) : 47600;
	});
	MatchProperty("EnableUPnP", { reader >> m_EnableUPnP; });
	MatchProperty("MultiplayerFavorite", { AddMultiplayerFavorite(reader.ReadPropValue()); });
	MatchProperty("ForceDisableMultimouse", { reader >> g_UInputMan.m_ForceDisableMultiMouseKeyboard; });
	MatchProperty("MouseSensitivity", { reader >> g_UInputMan.m_MouseSensitivity; });
	MatchForwards("Player1Scheme") MatchForwards("Player2Scheme") MatchForwards("Player3Scheme") MatchProperty("Player4Scheme", {
		// Offline input schemes are capped at the 4 local screens; logical slots 5-16 are remote/lockstep driven.
		for (int player = Players::PlayerOne; player < c_MaxLocalPlayerCount; player++) {
			std::string playerNum = std::to_string(player + 1);
			if (propName == "Player" + playerNum + "Scheme") {
				g_UInputMan.m_ControlScheme[player].Reset();
				reader >> g_UInputMan.m_ControlScheme[player];
				break;
			}
		}
	});

	EndPropertyList;
}

int SettingsMan::Save(Writer& writer) const {
	Serializable::Save(writer);

	writer.NewDivider(false);
	writer.NewLineString("// Display Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("PaletteFile", g_FrameMan.m_PaletteFile);
	writer.NewPropertyWithValue("ResolutionX", g_WindowMan.m_ResX);
	writer.NewPropertyWithValue("ResolutionY", g_WindowMan.m_ResY);
	writer.NewPropertyWithValue("ResolutionMultiplier", g_WindowMan.m_ResMultiplier);
	writer.NewPropertyWithValue("Fullscreen", g_WindowMan.m_Fullscreen);
	writer.NewPropertyWithValue("EnableVSync", g_WindowMan.m_EnableVSync);
	writer.NewPropertyWithValue("FrameLimit", FrameLimitModeToString(m_FrameLimitMode));
	writer.NewPropertyWithValue("HighResHUDEnabled", m_HighResHUDEnabled);
	writer.NewPropertyWithValue("GraphicsQuality", GraphicsQualityToString(m_GraphicsQuality));
	writer.NewPropertyWithValue("RenderScale", m_RenderScale);
	writer.NewPropertyWithValue("ScreenScalingFilter", g_WindowMan.m_ScreenScalingFilter);
	writer.NewPropertyWithValue("UseMultiDisplays", g_WindowMan.m_UseMultiDisplays);
	writer.NewPropertyWithValue("LaunchMinimised", g_WindowMan.m_LaunchMinimised);
	writer.NewPropertyWithValue("TwoPlayerSplitscreenVertSplit", g_FrameMan.m_TwoPlayerVSplit);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Audio Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("MasterVolume", g_AudioMan.m_MasterVolume * 100);
	writer.NewPropertyWithValue("MuteMaster", g_AudioMan.m_MuteMaster);
	writer.NewPropertyWithValue("MusicVolume", g_AudioMan.m_MusicVolume * 100);
	writer.NewPropertyWithValue("MuteMusic", g_AudioMan.m_MuteMusic);
	writer.NewPropertyWithValue("SoundVolume", g_AudioMan.m_SoundsVolume * 100);
	writer.NewPropertyWithValue("MuteSounds", g_AudioMan.m_MuteSounds);
	writer.NewPropertyWithValue("MuteAudioOnFocusLoss", g_AudioMan.m_MuteAudioOnFocusLoss);
	writer.NewPropertyWithValue("SoundPanningEffectStrength", g_AudioMan.m_SoundPanningEffectStrength);

	//////////////////////////////////////////////////
	// TODO These need to be removed when our soundscape is sorted out. They're only here temporarily to allow for easier tweaking.
	writer.NewPropertyWithValue("ListenerZOffset", g_AudioMan.m_ListenerZOffset);
	writer.NewPropertyWithValue("MinimumDistanceForPanning", g_AudioMan.m_MinimumDistanceForPanning);
	//////////////////////////////////////////////////

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Network Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("PlayerNetworkName", m_PlayerNetworkName);
	writer.NewPropertyWithValue("MultiplayerPort", static_cast<int>(m_MultiplayerPort));
	writer.NewPropertyWithValue("EnableUPnP", m_EnableUPnP);
	for (const std::string& favorite: m_MultiplayerFavorites) {
		writer.NewPropertyWithValue("MultiplayerFavorite", favorite);
	}

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Gameplay Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("ShowForeignItems", m_ShowForeignItems);
	writer.NewPropertyWithValue("FlashOnBrainDamage", m_FlashOnBrainDamage);
	writer.NewPropertyWithValue("BlipOnRevealUnseen", m_BlipOnRevealUnseen);
	writer.NewPropertyWithValue("MaxUnheldItems", g_MovableMan.m_MaxDroppedItems);
	writer.NewPropertyWithValue("UnheldItemsHUDDisplayRange", m_UnheldItemsHUDDisplayRange);
	writer.NewPropertyWithValue("AlwaysDisplayUnheldItemsInStrategicMode", m_AlwaysDisplayUnheldItemsInStrategicMode);
	writer.NewPropertyWithValue("SubPieMenuHoverOpenDelay", m_SubPieMenuHoverOpenDelay);
	writer.NewPropertyWithValue("EndlessMetaGameMode", m_EndlessMetaGameMode);
	writer.NewPropertyWithValue("EnableCrabBombs", m_EnableCrabBombs);
	writer.NewPropertyWithValue("CrabBombThreshold", m_CrabBombThreshold);
	writer.NewPropertyWithValue("ShowEnemyHUD", m_ShowEnemyHUD);
	writer.NewPropertyWithValue("SmartBuyMenuNavigation", m_EnableSmartBuyMenuNavigation);
	writer.NewPropertyWithValue("ScrapCompactingHeight", g_SceneMan.m_ScrapCompactingHeight);
	writer.NewPropertyWithValue("AutomaticGoldDeposit", m_AutomaticGoldDeposit);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Touch Controls Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("TouchControlsScale", m_TouchControlsScale);
	writer.NewPropertyWithValue("TouchControlsOpacity", m_TouchControlsOpacity);
	writer.NewPropertyWithValue("TouchAimSensitivity", m_TouchAimSensitivity);
	writer.NewPropertyWithValue("TouchStickDeadzone", m_TouchStickDeadzone);
	writer.NewPropertyWithValue("TouchAutoFire", m_TouchAutoFire);
	writer.NewPropertyWithValue("TouchLeftHanded", m_TouchLeftHanded);
	writer.NewPropertyWithValue("UIFrostedGlass", m_UIFrostedGlass);
	writer.NewPropertyWithValue("UIMenuScale", m_UIMenuScale);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Screen Shake Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("ScreenShakeStrength", g_CameraMan.m_ScreenShakeStrength);
	writer.NewPropertyWithValue("ScreenShakeDecay", g_CameraMan.m_ScreenShakeDecay);
	writer.NewPropertyWithValue("MaxScreenShakeTime", g_CameraMan.m_MaxScreenShakeTime);
	writer.NewPropertyWithValue("DefaultShakePerUnitOfGibEnergy", g_CameraMan.m_DefaultShakePerUnitOfGibEnergy);
	writer.NewPropertyWithValue("DefaultShakePerUnitOfRecoilEnergy", g_CameraMan.m_DefaultShakePerUnitOfRecoilEnergy);
	writer.NewPropertyWithValue("DefaultShakeFromRecoilMaximum", g_CameraMan.m_DefaultShakeFromRecoilMaximum);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Default Activity Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("LaunchIntoActivity", g_ActivityMan.m_LaunchIntoActivity);
	writer.NewPropertyWithValue("DefaultActivityType", g_ActivityMan.m_DefaultActivityType);
	writer.NewPropertyWithValue("DefaultActivityName", g_ActivityMan.m_DefaultActivityName);
	writer.NewPropertyWithValue("DefaultSceneName", g_SceneMan.m_DefaultSceneName);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Engine Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("DisableLuaJIT", m_DisableLuaJIT);
	writer.NewPropertyWithValue("EnableLuaDebugging", m_EnableLuaDebugging);
	writer.NewPropertyWithValue("DisableCrashDialogs", RTEError::s_DisableCrashDialogs);
	writer.NewPropertyWithValue("RecommendedMOIDCount", m_RecommendedMOIDCount);
	writer.NewPropertyWithValue("SceneBackgroundAutoScaleMode", m_SceneBackgroundAutoScaleMode);
	writer.NewPropertyWithValue("DisableFactionBuyMenuThemes", m_DisableFactionBuyMenuThemes);
	writer.NewPropertyWithValue("DisableFactionBuyMenuThemeCursors", m_DisableFactionBuyMenuThemeCursors);
	writer.NewPropertyWithValue("PathFinderGridNodeSize", m_PathFinderGridNodeSize);
	writer.NewPropertyWithValue("AIUpdateInterval", m_AIUpdateInterval);
	writer.NewPropertyWithValue("NumberOfLuaStatesOverride", m_NumberOfLuaStatesOverride);
	writer.NewPropertyWithValue("ForceImmediatePathingRequestCompletion", m_ForceImmediatePathingRequestCompletion);
	writer.NewPropertyWithValue("EnableParticleSettling", g_MovableMan.m_SettlingEnabled);
	writer.NewPropertyWithValue("EnableMOSubtraction", g_MovableMan.m_MOSubtractionEnabled);
	writer.NewPropertyWithValue("DeltaTime", g_TimerMan.GetDeltaTimeSecs());

	// No experimental settings right now :)
	// writer.NewLine(false, 2);
	// writer.NewDivider(false);
	// writer.NewLineString("// Engine Settings - EXPERIMENTAL", false);
	// writer.NewLineString("// These settings are experimental! They may break mods, crash the game, corrupt saves or worse. Use at your own risk.", false);
	// writer.NewLine(false);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Editor Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("AllowSavingToBase", m_AllowSavingToBase);
	writer.NewPropertyWithValue("ShowMetaScenes", m_ShowMetaScenes);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Misc Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("SkipIntro", m_SkipIntro);
	writer.NewPropertyWithValue("ShowToolTips", m_ShowToolTips);
	writer.NewPropertyWithValue("UIFont", m_UIFont);
	writer.NewPropertyWithValue("CaseSensitiveFilePaths", System::FilePathsCaseSensitive());
	writer.NewPropertyWithValue("DisableLoadingScreenProgressReport", m_DisableLoadingScreenProgressReport);
	writer.NewPropertyWithValue("LoadingScreenProgressReportPrecision", m_LoadingScreenProgressReportPrecision);
	writer.NewPropertyWithValue("ConsoleScreenRatio", g_ConsoleMan.m_ConsoleScreenRatio);
	writer.NewPropertyWithValue("ConsoleUseMonospaceFont", g_ConsoleMan.m_ConsoleUseMonospaceFont);
	writer.NewPropertyWithValue("AdvancedPerformanceStats", g_PerformanceMan.m_AdvancedPerfStats);
	writer.NewPropertyWithValue("MenuTransitionDurationMultiplier", m_MenuTransitionDurationMultiplier);

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Modder Debug Settings", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("DrawAtomGroupVisualizations", m_DrawAtomGroupVisualizations);
	writer.NewPropertyWithValue("DrawHandAndFootGroupVisualizations", m_DrawHandAndFootGroupVisualizations);
	writer.NewPropertyWithValue("DrawLimbPathVisualizations", m_DrawLimbPathVisualizations);
	writer.NewPropertyWithValue("DrawRaycastVisualizations", g_SceneMan.m_DrawRayCastVisualizations);
	writer.NewPropertyWithValue("DrawPixelCheckVisualizations", g_SceneMan.m_DrawPixelCheckVisualizations);
	writer.NewPropertyWithValue("PrintDebugInfo", m_PrintDebugInfo);
	writer.NewPropertyWithValue("MeasureModuleLoadTime", m_MeasureModuleLoadTime);

	if (!m_VisibleAssemblyGroupsList.empty()) {
		writer.NewLine(false, 2);
		writer.NewDivider(false);
		writer.NewLineString("// Enabled Bunker Assembly Groups", false);
		writer.NewLine(false);
		for (const std::string& visibleAssembly: m_VisibleAssemblyGroupsList) {
			writer.NewPropertyWithValue("VisibleAssemblyGroup", visibleAssembly);
		}
	}

	if (!m_DisabledMods.empty()) {
		writer.NewLine(false, 2);
		writer.NewDivider(false);
		writer.NewLineString("// Disabled Mods", false);
		writer.NewLine(false);
		for (const auto& [modPath, modDisabled]: m_DisabledMods) {
			if (modDisabled) {
				writer.NewPropertyWithValue("DisableMod", modPath);
			}
		}
	}

	if (!m_EnabledGlobalScripts.empty()) {
		writer.NewLine(false, 2);
		writer.NewDivider(false);
		writer.NewLineString("// Enabled Global Scripts", false);
		writer.NewLine(false);
		for (const auto& [scriptPresetName, scriptEnabled]: m_EnabledGlobalScripts) {
			if (scriptEnabled) {
				writer.NewPropertyWithValue("EnableGlobalScript", scriptPresetName);
			}
		}
	}

	writer.NewLine(false, 2);
	writer.NewDivider(false);
	writer.NewLineString("// Input Mapping", false);
	writer.NewLine(false);
	writer.NewPropertyWithValue("ForceDisableMultimouse", g_UInputMan.m_ForceDisableMultiMouseKeyboard);
	writer.NewPropertyWithValue("MouseSensitivity", g_UInputMan.m_MouseSensitivity);

	writer.NewLine(false);
	writer.NewLineString("// Input Devices:  0 = Keyboard Only, 1 = Mouse + Keyboard, 2 = Gamepad One, 3 = Gamepad Two, , 4 = Gamepad Three, 5 = Gamepad Four");
	writer.NewLineString("// Scheme Presets: 0 = No Preset, 1 = Arrow Keys, 2 = WASD Keys, 3 = Mouse + WASD Keys, 4 = Generic DPad, 5 = Generic Dual Analog, 6 = SNES, 7 = DualShock 4, 8 = XBox 360");

	for (int player = Players::PlayerOne; player < c_MaxLocalPlayerCount; player++) {
		std::string playerNum = std::to_string(player + 1);
		writer.NewLine(false, 2);
		writer.NewDivider(false);
		writer.NewLineString("// Player " + playerNum, false);
		writer.NewLine(false);
		writer.NewPropertyWithValue("Player" + playerNum + "Scheme", g_UInputMan.m_ControlScheme[player]);
	}

	writer.ObjectEnd();

	return 0;
}
