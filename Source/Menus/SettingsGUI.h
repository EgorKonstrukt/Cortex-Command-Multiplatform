#pragma once

#include "SettingsVideoGUI.h"
#include "SettingsAudioGUI.h"
#include "SettingsInputGUI.h"
#include "SettingsGameplayGUI.h"
#include "SettingsMiscGUI.h"
#include "SettingsMan.h"
#include "UIGroupAnimation.h"

#include <array>
#include <memory>
#include <vector>

namespace RTE {

	class AllegroScreen;
	class GUIInputWrapper;
	class GUIControlManager;
	class GUIButton;
	class GUITab;
	class GUICollectionBox;
	class GUIComboBox;
	class GUICheckbox;
	class GUISlider;
	class GUILabel;
	struct GUIEvent;

	/// Handling for the settings menu screen composition and sub-menu interaction.
	class SettingsGUI {

	public:
#pragma region Creation
		/// Constructor method used to instantiate a SettingsGUI object in system memory and make it ready for use.
		/// @param guiScreen Pointer to a GUIScreen interface that will be used by this SettingsGUI's GUIControlManager. Ownership is NOT transferred!
		/// @param guiInput Pointer to a GUIInput interface that will be used by this SettingsGUI's GUIControlManager. Ownership is NOT transferred!
		/// @param createForPauseMenu Whether this SettingsGUI is part of PauseMenuGUI and should have a slightly different layout.
		SettingsGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput, bool createForPauseMenu = false);
#pragma endregion

#pragma region Getters
		/// Gets the currently active GUICollectionBox of this SettingsGUI or any of its sub-menus that acts as a dialog box and requires disabling navigation and drawing an overlay.
		/// @return Pointer to the GUICollectionBox that is the currently active dialog box. Ownership is NOT transferred!
		GUICollectionBox* GetActiveDialogBox() const;
#pragma endregion

#pragma region Concrete Methods
		/// Closes the currently active GUICollectionBox that acts as a dialog box by hiding it. If the active dialog box is a sub-menu, disables it.
		void CloseActiveDialogBox() const;

		/// Sets the currently active settings menu screen again to refresh it. This is used in case textboxes were left empty or focused on settings screen exit via back button or esc.
		void RefreshActiveSettingsMenuScreen();

		/// Handles the player interaction with the SettingsGUI GUI elements.
		/// @return Whether the player requested to return to the main menu.
		bool HandleInputEvents();

		/// Draws the SettingsGUI to the screen.
		void Draw() const;
#pragma endregion

	private:
		/// Enumeration for the different sub-menu screens of the settings menu.
		enum SettingsMenuScreen {
			VideoSettingsMenu,
			AudioSettingsMenu,
			InputSettingsMenu,
			GameplaySettingsMenu,
			MiscSettingsMenu,
			SettingsMenuCount
		};

		std::unique_ptr<GUIControlManager> m_GUIControlManager; //!< The GUIControlManager which owns all the GUIControls the SettingsGUI.

		SettingsMenuScreen m_ActiveSettingsMenuScreen; //!< The currently active settings menu that is being updated and drawn to the screen. See SettingsMenuScreen enumeration.

		std::unique_ptr<SettingsVideoGUI> m_VideoSettingsMenu; //!< The video settings sub-menu.
		std::unique_ptr<SettingsAudioGUI> m_AudioSettingsMenu; //!< The audio settings sub-menu.
		std::unique_ptr<SettingsInputGUI> m_InputSettingsMenu; //!< The input settings sub-menu.
		std::unique_ptr<SettingsGameplayGUI> m_GameplaySettingsMenu; //!< The gameplay settings sub-menu.
		std::unique_ptr<SettingsMiscGUI> m_MiscSettingsMenu; //!< The misc settings sub-menu.

		/// GUI elements that compose the settings menu screen.
		GUICollectionBox* m_SettingsTabberBox;
		GUIButton* m_BackToMainButton;
		std::array<GUITab*, SettingsMenuScreen::SettingsMenuCount> m_SettingsMenuTabs;

		struct AndroidResolutionOption {
			int Width{0};
			int Height{0};
			int Scale{2};
		};

		bool m_AndroidPauseSettings{false};
		bool m_DesktopUIScalePendingApply{false};
		std::vector<AndroidResolutionOption> m_AndroidResolutionOptions;
		GUICollectionBox* m_AndroidDisplayBox{nullptr};
		GUICollectionBox* m_AndroidControlsBox{nullptr};
		GUIComboBox* m_AndroidResolutionCombo{nullptr};
		GUIComboBox* m_AndroidGraphicsQualityCombo{nullptr};
		GUIComboBox* m_AndroidFrameLimitCombo{nullptr};
		GUIComboBox* m_AndroidRenderScaleCombo{nullptr};
		GUICheckbox* m_AndroidFrostedGlassCheckbox{nullptr};
		GUICheckbox* m_AndroidHighResHudCheckbox{nullptr};
		GUISlider* m_UIScaleSlider{nullptr};
		GUILabel* m_UIScaleValueLabel{nullptr};
		GUICheckbox* m_AndroidTouchAutoFire{nullptr};
		GUICheckbox* m_AndroidTouchLeftHanded{nullptr};
		GUISlider* m_AndroidTouchScaleSlider{nullptr};
		GUISlider* m_AndroidTouchOpacitySlider{nullptr};
		GUISlider* m_AndroidTouchAimSlider{nullptr};
		GUISlider* m_AndroidTouchDeadzoneSlider{nullptr};
		GUILabel* m_AndroidTouchScaleLabel{nullptr};
		GUILabel* m_AndroidTouchOpacityLabel{nullptr};
		GUILabel* m_AndroidTouchAimLabel{nullptr};
		GUILabel* m_AndroidTouchDeadzoneLabel{nullptr};
		GUIButton* m_AndroidResetControlsButton{nullptr};

		// Procedural tab transition state.
		GUICollectionBox* m_AndroidActiveContentBox{nullptr};
		RTE::UIAnimation::GroupTransition m_AndroidTabOutTransition;
		RTE::UIAnimation::GroupTransition m_AndroidTabInTransition;
		bool m_AndroidTabSwitchPending{false};
		SettingsMenuScreen m_AndroidPendingTab{VideoSettingsMenu};
		int m_AndroidContentBaseX{0};
		int m_AndroidContentBaseY{0};
		int m_AndroidTabSlideDirection{1};
		float m_AndroidAnimLastTime{0.0F};

		/// Gets the content panel for a settings tab.
		GUICollectionBox* GetAndroidContentBox(SettingsMenuScreen screen) const;

		/// Applies a settings tab immediately, resetting any running transition.
		void ApplyAndroidTabImmediate(SettingsMenuScreen activeMenu);

		/// Finishes the tab hide phase and starts the new panel's entrance animation.
		void CompleteAndroidTabSwitch();

		/// Advances the settings tab transition animations.
		void UpdateAndroidTabTransition(float deltaTime);

		/// Builds the unified CCCP glass layout for the settings menu (desktop and Android).
		void BuildAndroidTouchSettings();

		/// Lays out a settings tab panel and its controls.
		void LayoutAndroidSettingsPanel(GUIEvent* unused = nullptr);

		/// Applies visibility of the custom tabs for the active settings screen.
		void UpdateAndroidTabVisibility();

		/// Refreshes slider value labels on the controls/display tabs.
		void UpdateAndroidTouchValueLabels();

		/// Syncs the display tab controls with the current persisted display/graphics settings.
		void RefreshDisplaySettingsControls();

		/// Applies a graphics quality preset and updates the related display settings and controls.
		/// @param preset The preset to apply; Custom leaves the current values unchanged.
		void ApplyGraphicsQualityPreset(SettingsMan::GraphicsQualityPreset preset);

		/// Handles events from the unified custom settings controls.
		/// @return True if the event was consumed by a custom control.
		bool HandleAndroidTouchEvent(GUIEvent& guiEvent);

#pragma region Settings Menu Handling
		/// Disables the settings menu tabber and back buttons. This is used when a settings sub-menu dialog box is active.
		void DisableSettingsMenuNavigation(bool disable) const;

		/// Sets the SettingsGUI to display a settings menu screen.
		/// @param activeMenu Which settings menu screen to display. See the SettingsMenuScreen enumeration.
		/// @param playButtonPressSound Whether to play a sound if the menu screen change is triggered by a button/tab press.
		void SetActiveSettingsMenuScreen(SettingsMenuScreen activeMenu, bool playButtonPressSound = true);
#pragma endregion

		// Disallow the use of some implicit methods.
		SettingsGUI(const SettingsGUI& reference) = delete;
		SettingsGUI& operator=(const SettingsGUI& rhs) = delete;
	};
} // namespace RTE
