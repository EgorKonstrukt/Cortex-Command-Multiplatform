#pragma once

#include "Serializable.h"
#include "Singleton.h"
#include "System/DebugDisplay.h"

#include <list>
#include <cmath>
#include <algorithm>
#include <unordered_map>
#include <vector>
#include <string>
#include <cstdint>

#define g_SettingsMan SettingsMan::Instance()

namespace RTE {

	/// The singleton manager over the application and misc settings.
	class SettingsMan : public Singleton<SettingsMan>, public Serializable {

	public:
		SerializableClassNameGetter;
		SerializableOverrideMethods;

#pragma region Creation
		/// Constructor method used to instantiate a SettingsMan object in system memory. Initialize() should be called before using the object.
		SettingsMan() { Clear(); }

		/// Makes the SettingsMan object ready for use.
		/// @return An error return value signaling success or any particular failure. Anything below 0 is an error signal.
		int Initialize();
#pragma endregion

#pragma region Destruction
		/// Resets the entire SettingsMan, including its inherited members, to their default settings or values.
		void Reset() override { Clear(); }
#pragma endregion

#pragma region Settings Manager Operations
		/// Gets whether Settings.ini needs to be overwritten with the complete list of settings or not. Will be true only if Settings.ini was created with default values on first load or after settings delete.
		/// @return Whether Settings.ini needs to be overwritten with the complete list of settings or not.
		bool SettingsNeedOverwrite() const { return m_SettingsNeedOverwrite; }

		/// Sets Settings.ini to be overwritten during the boot sequence for overrides to be applied (e.g. resolution validation).
		void SetSettingsNeedOverwrite() { m_SettingsNeedOverwrite = true; }

		/// Overwrites the settings file to save changes made from within the game.
		void UpdateSettingsFile() const;
#pragma endregion

#pragma region Engine Settings
		/// Returns whether LuaJit is disabled or not.
		/// @return Whether LuaJIT is disabled or not.
		bool DisableLuaJIT() const { return m_DisableLuaJIT; }

		/// Returns whether Lua debugging is disabled or not.
		/// @return Whether Lua debugging is disabled or not.
		bool EnableLuaDebugging() const { return m_EnableLuaDebugging; }

		/// Returns the recommended MOID count. If this amount is exceeded then some units may be removed at the start of the activity.
		/// @return Recommended MOID count.
		int RecommendedMOIDCount() const { return m_RecommendedMOIDCount; }

		/// Gets the Scene background layer auto-scaling mode.
		/// @return The Scene background layer auto-scaling mode. 0 for off, 1 for fit screen dimensions and 2 for always upscaled to x2.
		int GetSceneBackgroundAutoScaleMode() const { return m_SceneBackgroundAutoScaleMode; }

		/// Sets the Scene background layer auto-scaling mode.
		/// @param newMode The new Scene background layer auto-scaling mode. 0 for off, 1 for fit screen dimensions and 2 for always upscaled to x2.
		void SetSceneBackgroundAutoScaleMode(int newMode) { m_SceneBackgroundAutoScaleMode = std::clamp(newMode, 0, 2); }

		/// Gets whether faction BuyMenu theme support is disabled.
		/// @return Whether faction BuyMenu theme support is disabled.
		bool FactionBuyMenuThemesDisabled() const { return m_DisableFactionBuyMenuThemes; }

		/// Sets whether faction BuyMenu theme support is disabled.
		/// @param disable Whether faction BuyMenu theme support is disabled or not.
		void SetFactionBuyMenuThemesDisabled(bool disable) { m_DisableFactionBuyMenuThemes = disable; }

		/// Gets whether custom cursor support in faction BuyMenu themes is disabled.
		/// @return Whether faction BuyMenu theme support is disabled.
		bool FactionBuyMenuThemeCursorsDisabled() const { return m_DisableFactionBuyMenuThemeCursors; }

		/// Sets whether custom cursor support in faction BuyMenu themes is disabled.
		/// @param disable Whether custom cursor support in faction BuyMenu themes is disabled or not.
		void SetFactionBuyMenuThemeCursorsDisabled(bool disable) { m_DisableFactionBuyMenuThemeCursors = disable; }

		/// Gets the PathFinder grid node size.
		/// @return The PathFinder grid node size.
		int GetPathFinderGridNodeSize() const { return m_PathFinderGridNodeSize; }

		/// Sets the PathFinder grid node size.
		/// @param newSize The new grid node size in pixels.
		void SetPathFinderGridNodeSize(int newSize) { m_PathFinderGridNodeSize = newSize; }

		/// Returns whether or not any experimental settings are used.
		/// @return Whether or not any experimental settings are used.
		bool GetAnyExperimentalSettingsEnabled() const { return false; }

		/// Gets the AI update interval.
		/// @return How often Actor's AI is updated, in simulation updates.
		int GetAIUpdateInterval() const { return m_AIUpdateInterval; }

		/// Sets the AI update interval.
		/// @param newAIUpdateInterval How often Actor's AI will now be updated, in simulation updates.
		void SetAIUpdateInterval(int newAIUpdateInterval) { m_AIUpdateInterval = newAIUpdateInterval; }

		/// Gets how many threaded Lua states we'll use. -1 represents no override, which defaults to the maximum number of concurrent hardware threads.
		/// There is always an override while determinism is being checked, because scripted objects get spread out over the Lua states, so how many there are can't be left up to the machine.
		/// @return How many threaded Lua states we'll use.
		int GetNumberOfLuaStatesOverride() const;

		/// Gets the raw stored NumberOfLuaStatesOverride setting without determinism-derived defaults.
		/// @return The raw stored override (-1 for no override).
		int GetStoredNumberOfLuaStatesOverride() const { return m_NumberOfLuaStatesOverride; }

		/// Sets how many threaded Lua states we'll use. -1 represents no override.
		/// @param newCount The number of Lua states, or -1 for no override.
		void SetNumberOfLuaStatesOverride(int newCount) { m_NumberOfLuaStatesOverride = newCount; }

		/// Gets whether pathing requests will be forced to immediately complete for the next frame, or if they can take multiple frames to calculate.
		/// @return Whether pathing requests will be forced to immediately complete for the next frame
		bool GetForceImmediatePathingRequestCompletion() const { return m_ForceImmediatePathingRequestCompletion; }

		/// Sets whether pathing requests will be forced to immediately complete for the next frame.
		/// @param force Whether to force immediate pathing request completion.
		void SetForceImmediatePathingRequestCompletion(bool force) { m_ForceImmediatePathingRequestCompletion = force; }
#pragma endregion

#pragma region Gameplay Settings
		/// Returns true if endless MetaGame mode is enabled.
		/// @return Whether endless mode is enabled via settings.
		bool EndlessMetaGameMode() const { return m_EndlessMetaGameMode; }

		/// Sets whether endless MetaGame mode is enabled or not.
		/// @param enable Whether endless MetaGame mode is enabled or not.
		void SetEndlessMetaGameMode(bool enable) { m_EndlessMetaGameMode = enable; }

		/// Whether we need to play blips when unseen layer is revealed.
		/// @return Whether we need to play blips when unseen layer is revealed.
		bool BlipOnRevealUnseen() const { return m_BlipOnRevealUnseen; }

		/// Sets whether we need to play blips when unseen layer is revealed.
		/// @param newValue New value for Blip on reveal unseen option.
		void SetBlipOnRevealUnseen(bool newValue) { m_BlipOnRevealUnseen = newValue; }

		/// Gets the range in which devices on Scene will show the pick-up HUD.
		/// @return The range in which devices on Scene will show the pick-up HUD, in pixels. 0 means HUDs are hidden, -1 means unlimited range.
		float GetUnheldItemsHUDDisplayRange() const { return m_UnheldItemsHUDDisplayRange; }

		/// Sets the range in which devices on Scene will show the pick-up HUD.
		/// @param newRadius The new range in which devices on Scene will show the pick-up HUD, in pixels. 0 means HUDs are hidden, -1 means unlimited range.
		void SetUnheldItemsHUDDisplayRange(float newRadius) { m_UnheldItemsHUDDisplayRange = std::floor(newRadius); }

		/// Gets whether or not devices on Scene should always show their pick-up HUD when the player is in strategic mode.
		/// @return Whether or not devices on Scene should always show their pick-up HUD when the player is in strategic mode.
		bool AlwaysDisplayUnheldItemsInStrategicMode() const { return m_AlwaysDisplayUnheldItemsInStrategicMode; }

		/// Sets whether or not devices on Scene should always show their pick-up HUD when the player is in strategic mode.
		/// @param shouldShowUnheldItemsInStrategicMode Whether or not devices on Scene should always show their pick-up HUD when the player is in strategic mode.
		void SetAlwaysDisplayUnheldItemsInStrategicMode(bool shouldShowUnheldItemsInStrategicMode) { m_AlwaysDisplayUnheldItemsInStrategicMode = shouldShowUnheldItemsInStrategicMode; }

		/// Gets the number of MS a PieSlice with a sub-PieMenu needs to be hovered over for the sub-PieMenu to open.
		/// @return The number of MS a PieSlice with a sub-PieMenu needs to be hovered over for the sub-PieMenu to open.
		int GetSubPieMenuHoverOpenDelay() const { return m_SubPieMenuHoverOpenDelay; }

		/// Sets the number of MS a PieSlice with a sub-PieMenu needs to be hovered over for the sub-PieMenu to open.
		/// @param newSubPieMenuHoverOpenDelay The number of MS a PieSlice with a sb-PieMenu needs to be hovered over for the sub-PieMenu to open.
		void SetSubPieMenuHoverOpenDelay(int newSubPieMenuHoverOpenDelay) { m_SubPieMenuHoverOpenDelay = newSubPieMenuHoverOpenDelay; }

		/// Whether red and white flashes appear when brain is damaged.
		/// @return Whether red and white flashes appear when brain is damaged.
		bool FlashOnBrainDamage() const { return m_FlashOnBrainDamage; }

		/// Sets whether red and white flashes appear when brain is damaged.
		/// @param newValue New value for Flash on brain damage setting.
		void SetFlashOnBrainDamage(bool newValue) { m_FlashOnBrainDamage = newValue; }

		/// Whether we need to show items from other factions in buy menu GUI.
		/// @return True if we need to show foreign items.
		bool ShowForeignItems() const { return m_ShowForeignItems; }

		/// Set whether we need to show items from other factions in buy menu GUI.
		/// @param newValue If we need to show foreign items.
		void SetShowForeignItems(bool newValue) { m_ShowForeignItems = newValue; }

		/// Gets whether the crab bomb effect is enabled or not.
		/// @return Whether the crab bomb effect is enabled or not. False means releasing whatever number of crabs will do nothing except release whatever number of crabs.
		bool CrabBombsEnabled() const { return m_EnableCrabBombs; }

		/// Sets whether the crab bomb effect is enabled or not.
		/// @param enable Enable the crab bomb effect or not. False means releasing whatever number of crabs will do nothing except release whatever number of crabs.
		void SetCrabBombsEnabled(bool enable) { m_EnableCrabBombs = enable; }

		/// Gets the number of crabs needed to be released at once to trigger the crab bomb effect.
		/// @return The number of crabs needed to be released at once to trigger the crab bomb effect.
		int GetCrabBombThreshold() const { return m_CrabBombThreshold; }

		/// Sets the number of crabs needed to be released at once to trigger the crab bomb effect.
		/// @param newThreshold The new number of crabs needed to be released at once to trigger the crab bomb effect.
		void SetCrabBombThreshold(int newThreshold) { m_CrabBombThreshold = newThreshold; }

		/// Gets whether the HUD of enemy Actors is set to be visible to the player or not.
		/// @return Whether the HUD of enemy Actors is visible to the player.
		bool ShowEnemyHUD() const { return m_ShowEnemyHUD; }

		/// Sets whether the HUD of enemy Actors should to be visible to the player or not.
		/// @param showHUD Whether the HUD of enemy Actors should be visible to the player or not.
		void SetShowEnemyHUD(bool showHUD) { m_ShowEnemyHUD = showHUD; }

		/// Gets whether smart BuyMenu navigation is enabled, meaning swapping to equipment mode and back will change active tabs in the BuyMenu.
		/// @return Whether smart BuyMenu navigation is enabled or not.
		bool SmartBuyMenuNavigationEnabled() const { return m_EnableSmartBuyMenuNavigation; }

		/// Sets whether smart BuyMenu navigation is enabled, meaning swapping to equipment mode and back will change active tabs in the BuyMenu.
		/// @param enable Whether to enable smart BuyMenu navigation or not.
		void SetSmartBuyMenuNavigation(bool enable) { m_EnableSmartBuyMenuNavigation = enable; }

		/// Gets whether gold gathered by Actors is automatically added into team funds.
		/// @return Whether gold gathered by Actors is automatically added into team funds.
		bool GetAutomaticGoldDeposit() const { return m_AutomaticGoldDeposit; }
#pragma endregion

#pragma region Network Settings
		/// Gets the player name that is used in network multiplayer matches.
		/// @return String with the network player name.
		const std::string& GetPlayerNetworkName() const { return m_PlayerNetworkName; }

		/// Sets the player name that will be used in network multiplayer matches.
		/// Normalizes/sanitizes the name (control stripping, valid UTF-8, <=24 bytes); invalid/empty falls back to "Dummy".
		void SetPlayerNetworkName(const std::string& newName);

		/// Gets the LAN server address to connect to.
		/// @return The current LAN server address to connect to.
		const std::string& GetNetworkServerAddress() const { return m_NetworkServerAddress; }

		/// Sets the LAN server address to connect to.
		/// @param newName New LAN server address to connect to.
		void SetNetworkServerAddress(const std::string& newAddress) { m_NetworkServerAddress = newAddress.empty() ? "127.0.0.1:8000" : newAddress; }

		/// Gets the NAT punch-through server address.
		/// @return The current NAT punch-through server address to connect to.
		const std::string& GetNATServiceAddress() { return m_NATServiceAddress; }

		/// Sets the NAT punch-through server address.
		/// @param newValue New NAT punch-through server address to connect to.
		void SetNATServiceAddress(const std::string& newAddress) { m_NATServiceAddress = newAddress.empty() ? "127.0.0.1:61111" : newAddress; }

		/// Gets the server name used when connecting via NAT punch-through service.
		/// @return Name of the NAT punch-through server.
		const std::string& GetNATServerName() { return m_NATServerName; }

		/// Sets the server name to use when connecting via NAT punch-through service.
		/// @param newValue New NAT punch-through server name.
		void SetNATServerName(const std::string& newName) { m_NATServerName = newName.empty() ? "DefaultServerName" : newName; }

		/// Gets the server password to use when connecting via NAT punch-through service.
		/// @return The server password to use when connecting via NAT punch-through service.
		const std::string& GetNATServerPassword() { return m_NATServerPassword; }

		/// Sets the server password to use when connecting via NAT punch-through service.
		/// @param newValue New password to use when connecting via NAT punch-through service.
		void SetNATServerPassword(const std::string& newValue) { m_NATServerPassword = newValue.empty() ? "DefaultServerPassword" : newValue; }

		/// Gets whether or not experimental multiplayer speedboosts should be used.
		/// @return Whether or not experimental multiplayer speedboosts should be used.
		bool UseExperimentalMultiplayerSpeedBoosts() const { return m_UseExperimentalMultiplayerSpeedBoosts; }

		/// Sets whether or not experimental multiplayer speedboosts should be used.
		/// @param newValue Whether or not experimental multiplayer speedboosts should be used.
		void SetUseExperimentalMultiplayerSpeedBoosts(bool newValue) { m_UseExperimentalMultiplayerSpeedBoosts = newValue; }

		/// Gets the Phase 6 multiplayer TCP/UDP port (default 47600, valid 1..65535).
		uint16_t GetMultiplayerPort() const { return m_MultiplayerPort; }

		/// Sets the multiplayer port; 0 or out-of-range values reset to the default 47600.
		void SetMultiplayerPort(uint16_t newPort) { m_MultiplayerPort = (newPort >= 1 && newPort <= 65535) ? newPort : 47600; }

		/// Gets the persisted multiplayer favorite host:port entries (bounded, sanitized).
		const std::vector<std::string>& GetMultiplayerFavorites() const { return m_MultiplayerFavorites; }

		/// Adds a favorite host:port entry (sanitized, bounded to 32 entries, deduplicated).
		bool AddMultiplayerFavorite(const std::string& favorite);

		/// Removes a favorite host:port entry.
		bool RemoveMultiplayerFavorite(const std::string& favorite);

		/// Clears all favorite host:port entries.
		void ClearMultiplayerFavorites() { m_MultiplayerFavorites.clear(); }

		/// Gets whether best-effort UPnP/NAT-PMP port mapping is enabled for hosting (Phase 9, default false).
		bool GetEnableUPnP() const { return m_EnableUPnP; }

		/// Sets whether best-effort UPnP/NAT-PMP port mapping is enabled for hosting (Phase 9).
		void SetEnableUPnP(bool enable) { m_EnableUPnP = enable; }
#pragma endregion

#pragma region Editor Settings
		/// Returns the list of visible assembly groups.
		/// @return List of visible assembly groups.
		const std::list<std::string>& GetVisibleAssemblyGroupsList() const { return m_VisibleAssemblyGroupsList; }

		/// Whether editors will allow to select Base.rte as a module to save in
		/// @return True of editors are allowed to select Base.rte as a module to save in.
		bool AllowSavingToBase() const { return m_AllowSavingToBase; }

		/// Whether we need to show MetaScenes in editors and scenario UI.
		/// @return True if we need to show MetaScenes.
		bool ShowMetascenes() const { return m_ShowMetaScenes; }
#pragma endregion

#pragma region Mod and Script Management
		/// Gets the map of mods which are disabled.
		/// @return Map of mods which are disabled.
		std::unordered_map<std::string, bool>& GetDisabledModsMap() { return m_DisabledMods; }

		/// Gets whether the specified mod is disabled in the settings.
		/// @param modModule Mod to check.
		/// @return Whether the mod is disabled via settings.
		bool IsModDisabled(const std::string& modModule) const {
			const auto exact = m_DisabledMods.find(modModule);
			if (exact != m_DisabledMods.end()) {
				return exact->second;
			}
			for (const auto& [entryName, disabled]: m_DisabledMods) {
				if (entryName.size() == modModule.size()) {
					bool same = true;
					for (size_t index = 0; index < entryName.size(); ++index) {
						unsigned char left = static_cast<unsigned char>(entryName[index]);
						unsigned char right = static_cast<unsigned char>(modModule[index]);
						if (left >= 'A' && left <= 'Z')
							left = static_cast<unsigned char>(left - 'A' + 'a');
						if (right >= 'A' && right <= 'Z')
							right = static_cast<unsigned char>(right - 'A' + 'a');
						if (left != right) {
							same = false;
							break;
						}
					}
					if (same) {
						return disabled;
					}
				}
			}
			return false;
		}

		/// Enables a mod in the disabled-mods map (Phase 8 verified sync enables installed mods; persisted on UpdateSettingsFile).
		/// Matching is case-insensitive on ASCII module names (Windows/Android case-insensitive filesystems).
		/// @param modModule Module name, e.g. "MyMod.rte".
		void EnableMod(const std::string& modModule) {
			for (auto& [entryName, disabled]: m_DisabledMods) {
				if (entryName.size() == modModule.size()) {
					bool same = true;
					for (size_t index = 0; index < entryName.size(); ++index) {
						unsigned char left = static_cast<unsigned char>(entryName[index]);
						unsigned char right = static_cast<unsigned char>(modModule[index]);
						if (left >= 'A' && left <= 'Z')
							left = static_cast<unsigned char>(left - 'A' + 'a');
						if (right >= 'A' && right <= 'Z')
							right = static_cast<unsigned char>(right - 'A' + 'a');
						if (left != right) {
							same = false;
							break;
						}
					}
					if (same) {
						disabled = false;
					}
				}
			}
			m_DisabledMods[modModule] = false;
		}

		/// Gets the map of global scripts which are enabled.
		/// @return Map of global scripts which are enabled.
		std::unordered_map<std::string, bool>& GetEnabledGlobalScriptMap() { return m_EnabledGlobalScripts; }

		/// Gets whether the specified global script is enabled in the settings.
		/// @param scriptName Global script to check.
		/// @return Whether the global script is enabled via settings.
		bool IsGlobalScriptEnabled(const std::string& scriptName) const { return (m_EnabledGlobalScripts.find(scriptName) != m_EnabledGlobalScripts.end()) ? m_EnabledGlobalScripts.at(scriptName) : false; }
#pragma endregion

#pragma region Touch Controls Settings
		/// Gets the scale multiplier for the on-screen touch controls.
		float GetTouchControlsScale() const { return m_TouchControlsScale; }

		/// Sets the scale multiplier for the on-screen touch controls.
		void SetTouchControlsScale(float scale) { m_TouchControlsScale = std::clamp(scale, 0.7F, 1.4F); }

		/// Gets the opacity of the on-screen touch controls.
		float GetTouchControlsOpacity() const { return m_TouchControlsOpacity; }

		/// Sets the opacity of the on-screen touch controls.
		void SetTouchControlsOpacity(float opacity) { m_TouchControlsOpacity = std::clamp(opacity, 0.3F, 1.0F); }

		/// Gets the aim stick sensitivity multiplier.
		float GetTouchAimSensitivity() const { return m_TouchAimSensitivity; }

		/// Sets the aim stick sensitivity multiplier.
		void SetTouchAimSensitivity(float sensitivity) { m_TouchAimSensitivity = std::clamp(sensitivity, 0.5F, 1.6F); }

		/// Gets the dead zone applied to the virtual sticks.
		float GetTouchStickDeadzone() const { return m_TouchStickDeadzone; }

		/// Sets the dead zone applied to the virtual sticks.
		void SetTouchStickDeadzone(float deadzone) { m_TouchStickDeadzone = std::clamp(deadzone, 0.03F, 0.3F); }

		/// Gets whether pushing the aim stick past the threshold fires automatically.
		bool TouchAutoFireEnabled() const { return m_TouchAutoFire; }

		/// Sets whether pushing the aim stick past the threshold fires automatically.
		void SetTouchAutoFireEnabled(bool enable) { m_TouchAutoFire = enable; }

		/// Gets whether the touch layout is mirrored for left-handed play.
		bool TouchControlsLeftHanded() const { return m_TouchLeftHanded; }

		/// Sets whether the touch layout is mirrored for left-handed play.
		void SetTouchControlsLeftHanded(bool leftHanded) { m_TouchLeftHanded = leftHanded; }

		/// Gets whether menus use the frosted glass blur effect (enabled by default on desktop, disabled by default on Android).
		bool GetUIFrostedGlassEnabled() const { return m_UIFrostedGlass; }

		/// Sets whether menus use the frosted glass blur effect.
		void SetUIFrostedGlassEnabled(bool enabled) { m_UIFrostedGlass = enabled; }

		/// Render pacing mode. FrameLimit is authoritative for pacing; the legacy EnableVSync setting is kept read/written only for Settings.ini compatibility.
		enum FrameLimitMode {
			FrameLimit60 = 0, //!< Sleep-based 60 FPS frame limiter in the render loops, swap interval 0.
			FrameLimitDisplay = 1, //!< VSync (swap interval 1), no CPU limiter.
			FrameLimitUnlimited = 2 //!< Swap interval 0 with no limiter.
		};

		/// Gets the render frame pacing mode.
		/// @return The active frame limit mode.
		FrameLimitMode GetFrameLimitMode() const { return m_FrameLimitMode; }

		/// Sets the render frame pacing mode, clamping invalid values to 60 FPS.
		/// @param mode The new frame limit mode.
		void SetFrameLimitMode(FrameLimitMode mode) { m_FrameLimitMode = (mode == FrameLimit60 || mode == FrameLimitDisplay || mode == FrameLimitUnlimited) ? mode : FrameLimit60; }

		/// Gets the canonical Settings.ini string for a frame limit mode ("60", "Display", or "Unlimited").
		/// @param mode The frame limit mode to format.
		/// @return The canonical settings string.
		static std::string FrameLimitModeToString(FrameLimitMode mode);

		/// Gets whether the high resolution 32bpp HUD overlay is enabled. When disabled the HUD is drawn at the logical game resolution only.
		/// @return Whether the high resolution HUD overlay is enabled.
		bool GetHighResHUDEnabled() const { return m_HighResHUDEnabled; }

		/// Sets whether the high resolution 32bpp HUD overlay is enabled. Takes effect at the next safe render boundary, never mid-frame.
		/// @param enabled Whether the high resolution HUD overlay should be enabled.
		void SetHighResHUDEnabled(bool enabled) { m_HighResHUDEnabled = enabled; }

		/// Graphics quality presets in the unified display settings. Changing render scale, frame limit, frosted glass, or high-res HUD switches to Custom; resolution and menu UI scale changes leave the preset unchanged.
		enum class GraphicsQualityPreset {
			Performance = 0, //!< 1x render scale, no frosted glass, no high-res HUD, 60 FPS frame limit.
			Balanced = 1, //!< Platform default: desktop Auto render scale with glass/HUD on, Android 1.5x logical render scale with glass/HUD off; 60 FPS frame limit.
			High = 2, //!< 2x render scale, frosted glass and high-res HUD on, Display (VSync) frame limit.
			Custom = 3 //!< User-adjusted values; selecting it leaves all current values unchanged.
		};

		/// Gets the selected graphics quality preset.
		/// @return The active graphics quality preset.
		GraphicsQualityPreset GetGraphicsQuality() const { return m_GraphicsQuality; }

		/// Sets the graphics quality preset without applying any related settings.
		/// @param preset The graphics quality preset.
		void SetGraphicsQuality(GraphicsQualityPreset preset) {
			m_GraphicsQuality = (preset == GraphicsQualityPreset::Performance || preset == GraphicsQualityPreset::Balanced || preset == GraphicsQualityPreset::High || preset == GraphicsQualityPreset::Custom) ? preset : GraphicsQualityPreset::Balanced;
		}

		/// Gets the canonical Settings.ini string for a graphics quality preset ("Performance", "Balanced", "High", "Custom").
		/// @param preset The preset to format.
		/// @return The canonical settings string.
		static std::string GraphicsQualityToString(GraphicsQualityPreset preset);

		/// Parses a Settings.ini graphics quality string case-insensitively; unknown values map to Balanced.
		/// @param value The settings value to parse.
		/// @return The parsed preset.
		static GraphicsQualityPreset GraphicsQualityFromString(const std::string& value);

		/// Gets the render scale setting (0 = Auto, follows the presentation fit up to 2x; otherwise explicit 1, 1.5, 2, 3, or 4).
		/// Render scale changes must be applied through WindowMan::ApplyRenderScale so render targets are rebuilt safely.
		/// @return The render scale setting.
		float GetRenderScale() const { return m_RenderScale; }

		/// Snaps a render scale setting to the supported values: 0 (Auto), 1, 1.5, 2, 3, or 4.
		/// Non-positive and NaN values map to Auto (0); positive values clamp to 1..4 and snap to the nearest supported explicit scale
		/// (ties go to the lower scale).
		/// @param scale The raw render scale setting.
		/// @return The normalized render scale setting.
		static float NormalizeRenderScale(float scale) {
			if (!(scale > 0.0F)) {
				return 0.0F;
			}
			if (scale >= 4.0F) {
				return 4.0F;
			}
			if (scale <= 1.0F) {
				return 1.0F;
			}
			constexpr float supportedScales[] = {1.0F, 1.5F, 2.0F, 3.0F, 4.0F};
			float nearestScale = supportedScales[0];
			float nearestDifference = std::fabs(scale - nearestScale);
			for (const float candidate: supportedScales) {
				const float difference = std::fabs(scale - candidate);
				if (difference < nearestDifference) {
					nearestDifference = difference;
					nearestScale = candidate;
				}
			}
			return nearestScale;
		}

		/// Sets the render scale setting. Non-positive and NaN values mean Auto (0); explicit values snap to the nearest supported scale (1, 1.5, 2, 3, or 4).
		/// @param scale The new render scale setting.
		void SetRenderScale(float scale) { m_RenderScale = NormalizeRenderScale(scale); }

		/// Gets the desktop menu UI scale multiplier (0.65..1.25).
		float GetUIMenuScale() const { return m_UIMenuScale; }

		/// Sets the desktop menu UI scale multiplier and flags the menu UI for a layout refresh.
		void SetUIMenuScale(float scale) {
			const float clamped = std::clamp(scale, 0.65F, 1.25F);
			if (std::fabs(clamped - m_UIMenuScale) > 0.005F) {
				m_UIMenuScale = clamped;
				m_UIMenuScaleChanged = true;
			}
		}

		/// Returns whether the UI scale changed since the last menu reinitialization and resets the flag.
		bool ConsumeUIMenuScaleChanged() {
			const bool changed = m_UIMenuScaleChanged;
			m_UIMenuScaleChanged = false;
			return changed;
		}

		/// Marks that the rebuilt menu UI should reopen on the Settings screen after a UI scale change.
		void SetReopenSettingsAfterUIReload(bool reopen) { m_ReopenSettingsAfterUIReload = reopen; }

		/// Returns whether the rebuilt menu UI should reopen on the Settings screen and resets the flag.
		bool ConsumeReopenSettingsAfterUIReload() {
			const bool reopen = m_ReopenSettingsAfterUIReload;
			m_ReopenSettingsAfterUIReload = false;
			return reopen;
		}
#pragma endregion

#pragma region Misc Settings
		/// Gets the font selected for the game UI. Either "Classic", "Inter", or a "System:<path>" entry.
		/// @return The selected UI font setting value.
		const std::string& GetUIFontName() const { return m_UIFont; }

		/// Sets the font used for the game UI.
		/// @param fontName The new font setting value.
		void SetUIFontName(const std::string& fontName) { m_UIFont = fontName.empty() ? "Inter" : fontName; }

		/// Gets whether the game intro is set to be skipped on game startup or not.
		/// @return Whether intro is set to be skipped or not.
		bool SkipIntro() const { return m_SkipIntro; }

		/// Sets whether the game intro should be skipped on game startup or not.
		/// @param play Whether to skip game intro or not.
		void SetSkipIntro(bool play) { m_SkipIntro = play; }

		/// Gets whether tooltip display on certain UI elements is enabled or not.
		/// @return Whether tooltips are displayed or not.
		bool ShowToolTips() const { return m_ShowToolTips; }

		/// Sets whether to display tooltips on certain UI elements or not.
		/// @param showToolTips Whether to display tooltips or not.
		void SetShowToolTips(bool showToolTips) { m_ShowToolTips = showToolTips; }

		/// Gets whether to draw AtomGroup visualizations or not.
		/// @return Whether to draw AtomGroup visualizations or not.
		bool DrawAtomGroupVisualizations() const { return m_DrawAtomGroupVisualizations; }

		/// Sets whether to draw AtomGroup visualizations or not.
		/// @param drawAtomGroupVisualizations Whether to draw AtomGroup visualizations or not.
		void SetDrawAtomGroupVisualizations(bool drawAtomGroupVisualizations) { m_DrawAtomGroupVisualizations = drawAtomGroupVisualizations; }

		/// Gets whether to draw HandGroup and FootGroup visualizations or not.
		/// @return Whether to draw HandGroup and FootGroup visualizations or not.
		bool DrawHandAndFootGroupVisualizations() const { return m_DrawHandAndFootGroupVisualizations; }

		/// Sets whether to draw HandGroup and FootGroup visualizations or not.
		/// @param drawHandAndFootGroupVisualizations Whether to draw HandGroup and FootGroup visualizations or not.
		void SetDrawHandAndFootGroupVisualizations(bool drawHandAndFootGroupVisualizations) { m_DrawHandAndFootGroupVisualizations = drawHandAndFootGroupVisualizations; }

		/// Gets whether to draw LimbPath visualizations or not.
		/// @return Whether to draw LimbPath visualizations or not.
		bool DrawLimbPathVisualizations() const { return m_DrawLimbPathVisualizations; }

		/// Sets whether to draw LimbPath visualizations or not.
		/// @param drawAtomGroupVisualizations Whether to draw AtomGroup visualizations or not.
		void SetDrawLimbPathVisualizations(bool drawLimbPathVisualizations) { m_DrawLimbPathVisualizations = drawLimbPathVisualizations; }

		/// Gets whether debug print mode is enabled or not.
		/// @return Whether debug print mode is enabled or not.
		bool PrintDebugInfo() const { return m_PrintDebugInfo; }

		/// Sets print debug info mode.
		/// @param printDebugInfo New debug print mode value.
		void SetPrintDebugInfo(bool printDebugInfo) { m_PrintDebugInfo = printDebugInfo; }

		/// Gets whether the detailed pathfinding debug view is enabled.
		bool IsPathfindingDebugEnabled() const { return DebugDisplay::ShowPathfinding; }

		/// Sets whether the detailed pathfinding debug view is enabled.
		void SetPathfindingDebugEnabled(bool enabled) { DebugDisplay::ShowPathfinding = enabled; }

		/// Gets whether the AI debug view is enabled.
		bool IsAIDebugEnabled() const { return DebugDisplay::ShowAI; }

		/// Sets whether the AI debug view is enabled.
		void SetAIDebugEnabled(bool enabled) { DebugDisplay::ShowAI = enabled; }

		/// Gets whether the detailed performance debug view is enabled.
		bool IsPerformanceDebugEnabled() const { return DebugDisplay::ShowPerformance; }

		/// Sets whether the detailed performance debug view is enabled.
		void SetPerformanceDebugEnabled(bool enabled) { DebugDisplay::ShowPerformance = enabled; }

		/// Gets whether displaying the reader progress report during module loading is disabled or not.
		/// @return Whether the reader progress report is being displayed during module loading or not.
		bool GetLoadingScreenProgressReportDisabled() const { return m_DisableLoadingScreenProgressReport; }

		/// Sets whether the reader progress report should be displayed during module loading or not.
		/// @param disable Whether to display the reader progress report during module loading or not.
		void SetLoadingScreenProgressReportDisabled(bool disable) { m_DisableLoadingScreenProgressReport = disable; }

		/// Gets how accurately the reader progress report tells what line it's reading during module loading.
		/// @return How accurately the reader progress report tells what line it's reading during module loading.
		int LoadingScreenProgressReportPrecision() const { return m_LoadingScreenProgressReportPrecision; }

		/// Gets the multiplier value for the transition durations between different menus.
		/// @return The multiplier value for the transition durations between different menus. Lower values equal faster transitions.
		float GetMenuTransitionDurationMultiplier() const { return m_MenuTransitionDurationMultiplier; }

		/// Sets the multiplier value for the transition durations between different menus.
		/// @param newSpeed New multiplier value for the transition durations between different menus. Lower values equal faster transitions.
		void SetMenuTransitionDurationMultiplier(float newSpeed) { m_MenuTransitionDurationMultiplier = std::max(0.0F, newSpeed); }

		/// Gets whether the duration of module loading (extraction included) is being measured or not. For benchmarking purposes.
		/// @return Whether duration is being measured or not.
		bool IsMeasuringModuleLoadTime() const { return m_MeasureModuleLoadTime; }

		/// Sets whether the duration of module loading (extraction included) should be measured or not. For benchmarking purposes.
		/// @param measure Whether duration should be measured or not.
		void MeasureModuleLoadTime(bool measure) { m_MeasureModuleLoadTime = measure; }
#pragma endregion

	protected:
		bool m_SettingsNeedOverwrite; //!< Whether the settings file was generated with minimal defaults and needs to be overwritten to be fully populated.

		bool m_ShowForeignItems; //!< Do not show foreign items in buy menu.
		bool m_FlashOnBrainDamage; //!< Whether red flashes on brain damage are on or off.
		bool m_BlipOnRevealUnseen; //!< Blip if unseen is revealed.
		float m_UnheldItemsHUDDisplayRange; //!< Range in which devices on Scene will show the pick-up HUD, in pixels. 0 means HUDs are hidden, -1 means unlimited range.
		bool m_AlwaysDisplayUnheldItemsInStrategicMode; //!< Whether or not devices on Scene should always show their pick-up HUD when when the player is in strategic mode.
		int m_SubPieMenuHoverOpenDelay; //!< The number of MS a PieSlice with a sub-PieMenu needs to be hovered over for the sub-PieMenu to open.
		bool m_EndlessMetaGameMode; //!< Endless MetaGame mode.
		bool m_EnableCrabBombs; //!< Whether all actors (except Brains and Doors) should be annihilated if a number exceeding the crab bomb threshold is released at once.
		int m_CrabBombThreshold; //!< The number of crabs needed to be released at once to trigger the crab bomb effect.
		bool m_ShowEnemyHUD; //!< Whether the HUD of enemy actors should be visible to the player.
		bool m_EnableSmartBuyMenuNavigation; //!< Whether swapping to equipment mode and back should change active tabs in the BuyMenu.
		bool m_AutomaticGoldDeposit; //!< Whether gold gathered by Actors is automatically added into team funds. False means that gold needs to be manually transported into orbit via Craft.

		float m_TouchControlsScale; //!< Scale multiplier for the on-screen touch controls.
		float m_TouchControlsOpacity; //!< Opacity of the on-screen touch controls.
		float m_TouchAimSensitivity; //!< Aim stick sensitivity multiplier.
		float m_TouchStickDeadzone; //!< Dead zone applied to the virtual sticks.
		bool m_TouchAutoFire; //!< Whether pushing the aim stick fires automatically.
		bool m_TouchLeftHanded; //!< Whether the touch layout is mirrored for left-handed play.
		bool m_UIFrostedGlass; //!< Whether menus use the frosted glass blur effect.
		FrameLimitMode m_FrameLimitMode; //!< Render pacing mode (authoritative over legacy m_EnableVSync).
		bool m_HighResHUDEnabled; //!< Whether the high resolution 32bpp HUD overlay is enabled (desktop default on, Android default off).
		GraphicsQualityPreset m_GraphicsQuality; //!< Selected graphics quality preset (default Balanced).
		bool m_GraphicsQualityPropertyLoaded{false}; //!< Whether the GraphicsQuality property was present in the loaded Settings.ini (missing key migrates to Custom).
		float m_RenderScale; //!< Render scale setting: 0 = Auto (desktop default), otherwise one of 1, 1.5, 2, 3, 4 (Android default 1.5).
		float m_UIMenuScale; //!< Desktop unified menu UI scale multiplier.
		bool m_UIMenuScaleChanged; //!< Whether the UI scale changed and menus need to be rebuilt.
		bool m_ReopenSettingsAfterUIReload{false}; //!< Whether the rebuilt menu UI should reopen the Settings screen.

		std::string m_PlayerNetworkName; //!< Player name used in network multiplayer matches.
		std::string m_NetworkServerAddress; //!< LAN server address to connect to.
		std::string m_NATServiceAddress; //!< NAT punch-through server address.
		std::string m_NATServerName; //!< Server name to use when connecting via NAT punch-through service.
		std::string m_NATServerPassword; //!< Server password to use when connecting via NAT punch-through service.
		bool m_UseExperimentalMultiplayerSpeedBoosts; //!< Turns on/off code changes from topkek that may speed up multiplayer.
		uint16_t m_MultiplayerPort; //!< Phase 6 multiplayer TCP/UDP port (default 47600).
		std::vector<std::string> m_MultiplayerFavorites; //!< Persisted favorite host:port entries.
		bool m_EnableUPnP; //!< Phase 9: best-effort UPnP/NAT-PMP enabled (default false, persisted as EnableUPnP).
		std::string m_UIFont; //!< Font used for the game UI. Either "Classic", "Inter", or a "System:<path>" entry.

		bool m_AllowSavingToBase; //!< Whether editors will allow to select Base.rte as a module to save in.
		bool m_ShowMetaScenes; //!< Show MetaScenes in editors and activities.

		bool m_DisableLuaJIT; //!< Whether to disable LuaJIT or not. Disabling will skip loading the JIT library entirely as just setting 'jit.off()' seems to have no visible effect.
		bool m_EnableLuaDebugging; //!< Whether the Lua debugger mode is enabled or not. This will disable MT and attempt to connect to a debugger on launch.
		int m_RecommendedMOIDCount; //!< Recommended max MOID's before removing actors from scenes.
		int m_SceneBackgroundAutoScaleMode; //!< Scene background layer auto-scaling mode. 0 for off, 1 for fit screen dimensions and 2 for always upscaled to x2.
		bool m_DisableFactionBuyMenuThemes; //!< Whether faction BuyMenu theme support is disabled.
		bool m_DisableFactionBuyMenuThemeCursors; //!< Whether custom cursor support in faction BuyMenu themes is disabled.
		int m_PathFinderGridNodeSize; //!< The grid size used by the PathFinder, in pixels.
		int m_AIUpdateInterval; //!< How often actor's AI should be updated, i.e. every n simulation updates.
		int m_NumberOfLuaStatesOverride; //!< Overrides how many threaded Lua states we'll use. -1 for no override, which defaults to the maximum number of concurrent hardware threads.
		bool m_ForceImmediatePathingRequestCompletion; //!< Whether pathing requests will be forced to immediately complete for the next frame, or if they can take multiple frames to calculate.

		bool m_SkipIntro; //!< Whether to play the intro of the game or skip directly to the main menu.
		bool m_ShowToolTips; //!< Whether ToolTips are enabled or not.
		bool m_DisableLoadingScreenProgressReport; //!< Whether to display the reader progress report during module loading or not. Greatly increases loading speeds when disabled.
		int m_LoadingScreenProgressReportPrecision; //!< How accurately the reader progress report tells what line it's reading during module loading. Lower values equal more precision at the cost of loading speed.
		float m_MenuTransitionDurationMultiplier; //!< Multiplier value for the transition durations between different menus. Lower values equal faster transitions.

		bool m_DrawAtomGroupVisualizations; //!< Whether to draw MOSRotating AtomGroups to the Scene MO color Bitmap.
		bool m_DrawHandAndFootGroupVisualizations; //!< Whether to draw Actor HandGroups and FootGroups to the Scene MO color Bitmap.
		bool m_DrawLimbPathVisualizations; //!< Whether to draw Actor LimbPaths to the Scene MO color Bitmap.
		bool m_PrintDebugInfo; //!< Print some debug info in console.
		bool m_MeasureModuleLoadTime; //!< Whether to measure the duration of data module loading (extraction included). For benchmarking purposes.

		std::list<std::string> m_VisibleAssemblyGroupsList; //!< List of assemblies groups always shown in editors.
		std::unordered_map<std::string, bool> m_DisabledMods; //!< Map of the module names we disabled.
		std::unordered_map<std::string, bool> m_EnabledGlobalScripts; //!< Map of the global script names we enabled.

	private:
		static const std::string c_ClassName; //!< A string with the friendly-formatted type name of this.

		std::string m_SettingsPath; //!< String containing the Path to the Settings.ini file.

		/// Clears all the member variables of this SettingsMan, effectively resetting the members of this abstraction level only.
		void Clear();

		// Disallow the use of some implicit methods.
		SettingsMan(const SettingsMan& reference) = delete;
		SettingsMan& operator=(const SettingsMan& rhs) = delete;
	};
} // namespace RTE
