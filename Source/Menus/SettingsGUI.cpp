#include "SettingsGUI.h"
#include "WindowMan.h"
#include "SettingsMan.h"
#include "FrameMan.h"
#include "AudioMan.h"
#include "CameraMan.h"
#include "System.h"
#include "Constants.h"
#include "TouchUI.h"

#include "GUI.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUIControlManager.h"
#include "GUICollectionBox.h"
#include "GUIButton.h"
#include "GUITab.h"
#include "GUIComboBox.h"
#include "GUICheckbox.h"
#include "GUISlider.h"
#include "GUILabel.h"
#include "GUITextBox.h"
#include "GUIListPanel.h"
#include "GUIEvent.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

using namespace RTE;

namespace {
	// Render scale combo options: index 0 is Auto (0), the rest are explicit scales.
	constexpr float c_RenderScaleOptions[] = {0.0F, 1.0F, 1.5F, 2.0F, 3.0F, 4.0F};
	constexpr int c_RenderScaleOptionCount = static_cast<int>(sizeof(c_RenderScaleOptions) / sizeof(c_RenderScaleOptions[0]));

	int RenderScaleSettingToComboIndex(float setting) {
		if (setting <= 0.0F) {
			return 0;
		}
		int bestIndex = 1;
		float bestDifference = 1.0e9F;
		for (int i = 1; i < c_RenderScaleOptionCount; ++i) {
			const float difference = std::fabs(c_RenderScaleOptions[i] - setting);
			if (difference < bestDifference) {
				bestDifference = difference;
				bestIndex = i;
			}
		}
		return bestIndex;
	}

	constexpr int c_GraphicsQualityOptionCount = 4;
} // namespace

SettingsGUI::SettingsGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput, bool createForPauseMenu) {
	m_AndroidPauseSettings = createForPauseMenu;
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/TouchSkin.ini");
	m_GUIControlManager->Load("Base.rte/GUIs/SettingsGUI.ini");

	int rootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	GUICollectionBox* rootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"));
	rootBox->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());

	m_SettingsTabberBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxSettingsBase"));
	m_SettingsTabberBox->SetPositionAbs((rootBox->GetWidth() - m_SettingsTabberBox->GetWidth()) / 2, 140);
	if (rootBox->GetHeight() < 540) {
		m_SettingsTabberBox->CenterInParent(true, true);
	}

	m_BackToMainButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonBackToMainMenu"));
	m_BackToMainButton->SetPositionAbs((rootBox->GetWidth() - m_BackToMainButton->GetWidth()) / 2, m_SettingsTabberBox->GetYPos() + m_SettingsTabberBox->GetHeight() + 10);

	m_SettingsMenuTabs[SettingsMenuScreen::VideoSettingsMenu] = dynamic_cast<GUITab*>(m_GUIControlManager->GetControl("TabVideoSettings"));
	m_SettingsMenuTabs[SettingsMenuScreen::AudioSettingsMenu] = dynamic_cast<GUITab*>(m_GUIControlManager->GetControl("TabAudioSettings"));
	m_SettingsMenuTabs[SettingsMenuScreen::InputSettingsMenu] = dynamic_cast<GUITab*>(m_GUIControlManager->GetControl("TabInputSettings"));
	m_SettingsMenuTabs[SettingsMenuScreen::GameplaySettingsMenu] = dynamic_cast<GUITab*>(m_GUIControlManager->GetControl("TabGameplaySettings"));
	m_SettingsMenuTabs[SettingsMenuScreen::MiscSettingsMenu] = dynamic_cast<GUITab*>(m_GUIControlManager->GetControl("TabMiscSettings"));

	m_VideoSettingsMenu = std::make_unique<SettingsVideoGUI>(m_GUIControlManager.get());
	m_AudioSettingsMenu = std::make_unique<SettingsAudioGUI>(m_GUIControlManager.get());
	m_InputSettingsMenu = std::make_unique<SettingsInputGUI>(m_GUIControlManager.get());
	m_GameplaySettingsMenu = std::make_unique<SettingsGameplayGUI>(m_GUIControlManager.get());
	m_MiscSettingsMenu = std::make_unique<SettingsMiscGUI>(m_GUIControlManager.get());

	BuildAndroidTouchSettings();
	ApplyAndroidTabImmediate(createForPauseMenu ? SettingsMenuScreen::GameplaySettingsMenu : SettingsMenuScreen::VideoSettingsMenu);
}

void SettingsGUI::BuildAndroidTouchSettings() {
	GUICollectionBox* rootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"));
	rootBox->SetPositionAbs(TouchUI::X(0.0F), TouchUI::Y(0.0F), true);
	rootBox->SetSize(TouchUI::S(960.0F), TouchUI::S(600.0F));

	GUICollectionBox* base = m_SettingsTabberBox;
	base->SetPositionAbs(TouchUI::X(20.0F), TouchUI::Y(8.0F), true);
	base->Resize(TouchUI::S(920.0F), TouchUI::S(536.0F));

	// Hide desktop-only legacy boxes (video/input/misc) and all their dialogs; the touch UI replaces them.
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxVideoSettings"))) {
		box->SetVisible(false);
	}
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxInputSettings"))) {
		box->SetVisible(false);
	}
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxMiscSettings"))) {
		box->SetVisible(false);
	}

	// Tabs across the top.
	m_SettingsMenuTabs[SettingsMenuScreen::VideoSettingsMenu]->SetText("DISPLAY");
	m_SettingsMenuTabs[SettingsMenuScreen::AudioSettingsMenu]->SetText("AUDIO");
	m_SettingsMenuTabs[SettingsMenuScreen::InputSettingsMenu]->SetText("CONTROLS");
	m_SettingsMenuTabs[SettingsMenuScreen::GameplaySettingsMenu]->SetText("GAMEPLAY");
	m_SettingsMenuTabs[SettingsMenuScreen::MiscSettingsMenu]->SetVisible(false);
	m_SettingsMenuTabs[SettingsMenuScreen::InputSettingsMenu]->SetVisible(UI::IsTouchInterface());
	if (m_AndroidPauseSettings) {
		// Pause settings never expose the Display tab: resolution and HUD rebuilds must happen outside an Activity.
		m_SettingsMenuTabs[SettingsMenuScreen::VideoSettingsMenu]->SetVisible(false);
	}
	std::vector<SettingsMenuScreen> visibleTabs;
	if (!m_AndroidPauseSettings) {
		visibleTabs.push_back(SettingsMenuScreen::VideoSettingsMenu);
	}
	visibleTabs.push_back(SettingsMenuScreen::AudioSettingsMenu);
	if (UI::IsTouchInterface()) {
		visibleTabs.push_back(SettingsMenuScreen::InputSettingsMenu);
	}
	visibleTabs.push_back(SettingsMenuScreen::GameplaySettingsMenu);
	const int baseX = TouchUI::X(20.0F);
	const int baseY = TouchUI::Y(8.0F);
	const int baseW = TouchUI::S(920.0F);
	const int tabMargin = TouchUI::S(16.0F);
	const int tabGap = TouchUI::S(8.0F);
	const int tabWidth = (baseW - tabMargin * 2 - tabGap * static_cast<int>(visibleTabs.size() - 1)) / static_cast<int>(visibleTabs.size());
	const int tabHeight = TouchUI::S(52.0F);
	const int tabY = baseY + TouchUI::S(10.0F);
	for (size_t i = 0; i < visibleTabs.size(); ++i) {
		GUITab* tab = m_SettingsMenuTabs[visibleTabs[i]];
		tab->SetPositionAbs(baseX + tabMargin + static_cast<int>(i) * (tabWidth + tabGap), tabY);
		tab->Resize(tabWidth, tabHeight);
	}

	// Back button under the panel.
	const int backWidth = TouchUI::S(300.0F);
	const int backHeight = TouchUI::S(44.0F);
	m_BackToMainButton->SetPositionAbs((g_WindowMan.GetResX() - backWidth) / 2, baseY + base->GetHeight() + TouchUI::S(4.0F));
	m_BackToMainButton->Resize(backWidth, backHeight);

	const int contentX = baseX + TouchUI::S(16.0F);
	const int contentY = baseY + TouchUI::S(70.0F);
	const int contentW = baseW - TouchUI::S(32.0F);
	const int contentH = TouchUI::S(458.0F);
	m_AndroidContentBaseX = contentX;
	m_AndroidContentBaseY = contentY;

	auto place = [](GUIControl* control, int x, int y, int width, int height) {
		if (control) {
			control->Move(x, y);
			control->Resize(width, height);
		}
	};
	// --- AUDIO PANEL ---
	const int audioX = contentX;
	const int audioY = contentY;
	{
		GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxAudioSettings"));
		if (box) {
			box->SetPositionAbs(audioX, audioY, true);
			box->Resize(contentW, contentH);
		}
		auto placeInAudio = [&](const char* name, float x, float y, float w, float h) {
			if (GUIControl* control = m_GUIControlManager->GetControl(name)) {
				control->Move(audioX + TouchUI::S(x), audioY + TouchUI::S(y));
				control->Resize(TouchUI::S(w), TouchUI::S(h));
			}
		};
		if (GUILabel* title = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelAudioSettingsTitle"))) {
			title->SetText("AUDIO SETTINGS");
		}
		placeInAudio("LabelAudioSettingsTitle", 0, 4, 888, 44);
		placeInAudio("LabelMaster", 20, 56, 210, 38);
		placeInAudio("LabelMasterVolume", 230, 56, 210, 38);
		placeInAudio("CheckboxMuteMaster", 656, 54, 200, 42);
		placeInAudio("SliderMasterVolume", 20, 98, 640, 40);
		placeInAudio("LabelMusic", 20, 158, 210, 38);
		placeInAudio("LabelMusicVolume", 230, 158, 210, 38);
		placeInAudio("CheckboxMuteMusic", 656, 156, 200, 42);
		placeInAudio("SliderMusicVolume", 20, 200, 640, 40);
		placeInAudio("LabelSounds", 20, 260, 240, 38);
		placeInAudio("LabelSoundVolume", 260, 260, 210, 38);
		placeInAudio("CheckboxMuteSound", 656, 258, 200, 42);
		placeInAudio("SliderSoundVolume", 20, 302, 640, 40);
		placeInAudio("CheckboxMuteAudioOnFocusLoss", 20, 368, 600, 42);
	}

	// --- GAMEPLAY PANEL ---
	{
		GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxGameplaySettings"));
		if (box) {
			box->SetPositionAbs(contentX, contentY, true);
			box->Resize(contentW, contentH);
		}
		auto placeInGameplay = [&](const char* name, float x, float y, float w, float h) {
			if (GUIControl* control = m_GUIControlManager->GetControl(name)) {
				control->Move(contentX + TouchUI::S(x), contentY + TouchUI::S(y));
				control->Resize(TouchUI::S(w), TouchUI::S(h));
			}
		};
		if (GUILabel* title = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelGameplaySettingsTitle"))) {
			title->SetText("GAMEPLAY SETTINGS");
		}
		placeInGameplay("LabelGameplaySettingsTitle", 0, 4, 888, 44);
		placeInGameplay("CheckboxFlashOnBrainDamage", 20, 54, 420, 38);
		placeInGameplay("CheckboxBlipOnRevealUnseen", 452, 54, 420, 38);
		placeInGameplay("CheckboxShowForeignItems", 20, 94, 420, 38);
		placeInGameplay("CheckboxEnemyHUD", 452, 94, 420, 38);
		placeInGameplay("CheckboxEndlessMetaGame", 20, 134, 420, 38);
		placeInGameplay("CheckboxCrabBombs", 452, 134, 420, 38);
		placeInGameplay("CheckboxSmartBuyMenuNavigation", 20, 174, 420, 38);
		if (GUICheckbox* always = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxAlwaysShowUnheldItemsInStrategicMode"))) {
			always->SetText("Always show pickup HUD in free view");
			place(always, contentX + TouchUI::S(452), contentY + TouchUI::S(174), TouchUI::S(420), TouchUI::S(38));
		}
		placeInGameplay("LabelMaxUnheldItems", 20, 222, 300, 38);
		placeInGameplay("TextboxMaxUnheldItems", 322, 220, 78, 40);
		placeInGameplay("LabelCrabBombThreshold", 452, 222, 300, 38);
		placeInGameplay("TextboxCrabBombThreshold", 756, 220, 78, 40);
		placeInGameplay("LabelUnheldItemsHUDRange", 20, 278, 330, 38);
		placeInGameplay("SliderUnheldItemsHUDRange", 356, 276, 300, 40);
		placeInGameplay("LabelUnheldItemsHUDRangeValue", 670, 278, 200, 38);
		placeInGameplay("LabelScreenShakeStrength", 20, 334, 330, 38);
		placeInGameplay("SliderScreenShakeStrength", 356, 332, 300, 40);
		placeInGameplay("LabelScreenShakeStrengthValue", 670, 334, 200, 38);
	}

	// --- ANDROID DISPLAY PANEL ---
	GUICollectionBox* baseControl = base;
	GUICollectionBox* displayBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->AddControl("AndroidDisplayBox", "COLLECTIONBOX", baseControl, 0, 0, contentW, contentH));
	RTEAssert(displayBox, "Failed to create Android display settings panel");
	m_AndroidDisplayBox = displayBox;
	m_AndroidDisplayBox->SetDrawBackground(true);
	m_AndroidDisplayBox->SetDrawType(GUICollectionBox::Image);
	m_AndroidDisplayBox->SetPositionAbs(contentX, contentY);
	m_AndroidDisplayBox->Resize(contentW, contentH);

	GUILabel* displayTitle = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidDisplayTitle", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(displayTitle, "Failed to create Android display title");
	displayTitle->SetText("DISPLAY SETTINGS");
	displayTitle->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(4.0F));
	displayTitle->Resize(TouchUI::S(868.0F), TouchUI::S(44.0F));

	const float leftColumnX = 20.0F;
	const float leftColumnWidth = 420.0F;
	const float rightColumnX = 452.0F;
	const float rightColumnWidth = 416.0F;

	GUILabel* resolutionLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidResolutionLabel", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(resolutionLabel, "Failed to create Android resolution label");
	resolutionLabel->SetText(UI::IsTouchInterface() ? "Logical resolution" : "Window resolution");
	resolutionLabel->Move(contentX + TouchUI::S(leftColumnX), contentY + TouchUI::S(54.0F));
	resolutionLabel->Resize(TouchUI::S(leftColumnWidth), TouchUI::S(30.0F));

	m_AndroidResolutionCombo = dynamic_cast<GUIComboBox*>(m_GUIControlManager->AddControl("AndroidResolutionCombo", "COMBOBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidResolutionCombo, "Failed to create Android resolution combo box");
	m_AndroidResolutionCombo->Move(contentX + TouchUI::S(leftColumnX), contentY + TouchUI::S(86.0F));
	m_AndroidResolutionCombo->Resize(TouchUI::S(leftColumnWidth), TouchUI::S(44.0F));
	m_AndroidResolutionCombo->SetDropHeight(TouchUI::S(300.0F));
	m_AndroidResolutionCombo->SetDropDownStyle(GUIComboBox::DropDownList);

	m_AndroidResolutionOptions.clear();
	const int currentWidth = g_WindowMan.GetResX();
	const int currentHeight = g_WindowMan.GetResY();
	const int currentMultiplier = std::max(1, static_cast<int>(std::lround(g_WindowMan.GetResMultiplier())));
	if (UI::IsTouchInterface()) {
		const int physicalWidth = g_WindowMan.GetWindowResX();
		const int physicalHeight = g_WindowMan.GetWindowResY();
		for (int scale = 2; scale <= 4; ++scale) {
			const int logicalWidth = physicalWidth / scale;
			const int logicalHeight = physicalHeight / scale;
			if (logicalWidth >= c_MinResX && logicalHeight >= 480) {
				m_AndroidResolutionOptions.push_back({logicalWidth, logicalHeight, scale});
			}
		}
	} else {
		// Desktop: keep the logical layout resolution and offer render multipliers that fit the primary display.
		const int displayWidth = g_WindowMan.GetPrimaryWindowDisplayWidth();
		const int displayHeight = g_WindowMan.GetPrimaryWindowDisplayHeight();
		const int maxMultiplier = std::max(1, std::min(displayWidth / std::max(1, currentWidth), displayHeight / std::max(1, currentHeight)));
		for (int multiplier = 1; multiplier <= std::min(4, maxMultiplier); ++multiplier) {
			m_AndroidResolutionOptions.push_back({currentWidth, currentHeight, multiplier});
		}
	}
	const bool hasCurrent = std::any_of(m_AndroidResolutionOptions.begin(), m_AndroidResolutionOptions.end(), [currentWidth, currentHeight, currentMultiplier](const AndroidResolutionOption& option) {
		return option.Width == currentWidth && option.Height == currentHeight && option.Scale == currentMultiplier;
	});
	if (!hasCurrent) {
		m_AndroidResolutionOptions.insert(m_AndroidResolutionOptions.begin(), {currentWidth, currentHeight, currentMultiplier});
	}
	int selectedResolutionIndex = 0;
	for (size_t i = 0; i < m_AndroidResolutionOptions.size(); ++i) {
		const AndroidResolutionOption& option = m_AndroidResolutionOptions[i];
		char label[64];
		std::snprintf(label, sizeof(label), "%dx%d  (%dx)", option.Width, option.Height, option.Scale);
		m_AndroidResolutionCombo->AddItem(label);
		if (option.Width == currentWidth && option.Height == currentHeight && option.Scale == currentMultiplier) {
			selectedResolutionIndex = static_cast<int>(i);
		}
	}
	m_AndroidResolutionCombo->SetSelectedIndex(selectedResolutionIndex);

	GUILabel* graphicsQualityLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidGraphicsQualityLabel", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(graphicsQualityLabel, "Failed to create graphics quality label");
	graphicsQualityLabel->SetText("Graphics quality");
	graphicsQualityLabel->Move(contentX + TouchUI::S(rightColumnX), contentY + TouchUI::S(54.0F));
	graphicsQualityLabel->Resize(TouchUI::S(rightColumnWidth), TouchUI::S(30.0F));

	m_AndroidGraphicsQualityCombo = dynamic_cast<GUIComboBox*>(m_GUIControlManager->AddControl("AndroidGraphicsQualityCombo", "COMBOBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidGraphicsQualityCombo, "Failed to create graphics quality combo box");
	m_AndroidGraphicsQualityCombo->Move(contentX + TouchUI::S(rightColumnX), contentY + TouchUI::S(86.0F));
	m_AndroidGraphicsQualityCombo->Resize(TouchUI::S(rightColumnWidth), TouchUI::S(44.0F));
	m_AndroidGraphicsQualityCombo->SetDropHeight(TouchUI::S(220.0F));
	m_AndroidGraphicsQualityCombo->SetDropDownStyle(GUIComboBox::DropDownList);
	m_AndroidGraphicsQualityCombo->AddItem("Performance");
	m_AndroidGraphicsQualityCombo->AddItem("Balanced");
	m_AndroidGraphicsQualityCombo->AddItem("High");
	m_AndroidGraphicsQualityCombo->AddItem("Custom");
	m_AndroidGraphicsQualityCombo->SetSelectedIndex(static_cast<int>(g_SettingsMan.GetGraphicsQuality()));

	GUILabel* frameLimitLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidFrameLimitLabel", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(frameLimitLabel, "Failed to create Android frame limit label");
	frameLimitLabel->SetText("Frame limit");
	frameLimitLabel->Move(contentX + TouchUI::S(leftColumnX), contentY + TouchUI::S(138.0F));
	frameLimitLabel->Resize(TouchUI::S(leftColumnWidth), TouchUI::S(30.0F));

	m_AndroidFrameLimitCombo = dynamic_cast<GUIComboBox*>(m_GUIControlManager->AddControl("AndroidFrameLimitCombo", "COMBOBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidFrameLimitCombo, "Failed to create Android frame limit combo box");
	m_AndroidFrameLimitCombo->Move(contentX + TouchUI::S(leftColumnX), contentY + TouchUI::S(170.0F));
	m_AndroidFrameLimitCombo->Resize(TouchUI::S(leftColumnWidth), TouchUI::S(44.0F));
	m_AndroidFrameLimitCombo->SetDropHeight(TouchUI::S(160.0F));
	m_AndroidFrameLimitCombo->SetDropDownStyle(GUIComboBox::DropDownList);
	m_AndroidFrameLimitCombo->AddItem("60 FPS");
	m_AndroidFrameLimitCombo->AddItem("Display (VSync)");
	m_AndroidFrameLimitCombo->AddItem("Unlimited");
	m_AndroidFrameLimitCombo->SetSelectedIndex(static_cast<int>(g_SettingsMan.GetFrameLimitMode()));

	GUILabel* renderScaleLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidRenderScaleLabel", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(renderScaleLabel, "Failed to create render scale label");
	renderScaleLabel->SetText("Render scale");
	renderScaleLabel->Move(contentX + TouchUI::S(rightColumnX), contentY + TouchUI::S(138.0F));
	renderScaleLabel->Resize(TouchUI::S(rightColumnWidth), TouchUI::S(30.0F));

	m_AndroidRenderScaleCombo = dynamic_cast<GUIComboBox*>(m_GUIControlManager->AddControl("AndroidRenderScaleCombo", "COMBOBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidRenderScaleCombo, "Failed to create render scale combo box");
	m_AndroidRenderScaleCombo->Move(contentX + TouchUI::S(rightColumnX), contentY + TouchUI::S(170.0F));
	m_AndroidRenderScaleCombo->Resize(TouchUI::S(rightColumnWidth), TouchUI::S(44.0F));
	m_AndroidRenderScaleCombo->SetDropHeight(TouchUI::S(300.0F));
	m_AndroidRenderScaleCombo->SetDropDownStyle(GUIComboBox::DropDownList);
	m_AndroidRenderScaleCombo->AddItem("Auto (up to 2x)");
	m_AndroidRenderScaleCombo->AddItem("1.0x");
	m_AndroidRenderScaleCombo->AddItem("1.5x");
	m_AndroidRenderScaleCombo->AddItem("2.0x");
	m_AndroidRenderScaleCombo->AddItem("3.0x");
	m_AndroidRenderScaleCombo->AddItem("4.0x");
	m_AndroidRenderScaleCombo->SetSelectedIndex(RenderScaleSettingToComboIndex(g_SettingsMan.GetRenderScale()));

	m_AndroidFrostedGlassCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->AddControl("AndroidFrostedGlassCheckbox", "CHECKBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidFrostedGlassCheckbox, "Failed to create Android frosted glass checkbox");
	m_AndroidFrostedGlassCheckbox->SetText("Frosted glass UI (blur)");
	m_AndroidFrostedGlassCheckbox->SetCheck(g_SettingsMan.GetUIFrostedGlassEnabled() ? 1 : 0);
	m_AndroidFrostedGlassCheckbox->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(222.0F));
	m_AndroidFrostedGlassCheckbox->Resize(TouchUI::S(420.0F), TouchUI::S(42.0F));

	m_AndroidHighResHudCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->AddControl("AndroidHighResHudCheckbox", "CHECKBOX", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidHighResHudCheckbox, "Failed to create Android high-res HUD checkbox");
	m_AndroidHighResHudCheckbox->SetText("High-res HUD (32bpp overlay)");
	m_AndroidHighResHudCheckbox->SetCheck(g_SettingsMan.GetHighResHUDEnabled() ? 1 : 0);
	m_AndroidHighResHudCheckbox->Move(contentX + TouchUI::S(452.0F), contentY + TouchUI::S(222.0F));
	m_AndroidHighResHudCheckbox->Resize(TouchUI::S(416.0F), TouchUI::S(42.0F));

	float displayNoteY = 272.0F;
	if (!UI::IsTouchInterface()) {
		GUILabel* scaleLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("DesktopUIScaleLabel", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
		RTEAssert(scaleLabel, "Failed to create desktop UI scale label");
		scaleLabel->SetText("Menu UI scale");
		scaleLabel->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(270.0F));
		scaleLabel->Resize(TouchUI::S(420.0F), TouchUI::S(32.0F));
		m_UIScaleValueLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("DesktopUIScaleValue", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
		RTEAssert(m_UIScaleValueLabel, "Failed to create desktop UI scale value label");
		m_UIScaleValueLabel->SetText(std::to_string(static_cast<int>(std::lround(g_SettingsMan.GetUIMenuScale() * 100.0F))) + "%");
		m_UIScaleValueLabel->Move(contentX + TouchUI::S(600.0F), contentY + TouchUI::S(270.0F));
		m_UIScaleValueLabel->Resize(TouchUI::S(260.0F), TouchUI::S(32.0F));
		m_UIScaleSlider = dynamic_cast<GUISlider*>(m_GUIControlManager->AddControl("DesktopUIScaleSlider", "SLIDER", m_AndroidDisplayBox, 0, 0, 10, 10));
		RTEAssert(m_UIScaleSlider, "Failed to create desktop UI scale slider");
		m_UIScaleSlider->SetMinimum(65);
		m_UIScaleSlider->SetMaximum(125);
		m_UIScaleSlider->SetValueResolution(1);
		m_UIScaleSlider->SetValue(static_cast<int>(std::lround(g_SettingsMan.GetUIMenuScale() * 100.0F)));
		m_UIScaleSlider->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(304.0F));
		m_UIScaleSlider->Resize(TouchUI::S(840.0F), TouchUI::S(38.0F));
		displayNoteY = 350.0F;
	}

	GUILabel* displayNote = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidDisplayNote", "LABEL", m_AndroidDisplayBox, 0, 0, 10, 10));
	RTEAssert(displayNote, "Failed to create Android display note");
	displayNote->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	displayNote->SetText(UI::IsTouchInterface()
	                         ? "Logical resolution sets the game canvas; render scale sets internal pixels per canvas pixel.\nQuality presets: Performance 1x, Balanced 1.5x, High 2x; they also set glass, HUD and frame limit.\nChanging render scale, frame limit, frosted glass, or high-res HUD selects Custom; Auto follows the window up to 2x.\nFrosted glass blurs menus; high-res HUD applies above 1x; frame limit 60 caps FPS."
	                         : "Window resolution sets the presentation window size; render scale sets internal render pixels.\nQuality presets: Performance 1x, Balanced Auto, High 2x; they also set glass, HUD and frame limit.\nChanging render scale, frame limit, frosted glass, or high-res HUD selects Custom; Auto follows the window size up to 2x.\nFrosted glass blurs menus; high-res HUD applies above 1x; frame limit 60 caps FPS.");
	displayNote->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(displayNoteY));
	displayNote->Resize(TouchUI::S(840.0F), TouchUI::S(100.0F));

	// --- ANDROID TOUCH CONTROLS PANEL ---
	GUICollectionBox* controlsBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->AddControl("AndroidControlsBox", "COLLECTIONBOX", baseControl, 0, 0, contentW, contentH));
	RTEAssert(controlsBox, "Failed to create Android controls settings panel");
	m_AndroidControlsBox = controlsBox;
	m_AndroidControlsBox->SetDrawBackground(true);
	m_AndroidControlsBox->SetDrawType(GUICollectionBox::Image);
	m_AndroidControlsBox->SetPositionAbs(contentX, contentY);
	m_AndroidControlsBox->Resize(contentW, contentH);

	GUILabel* controlsTitle = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl("AndroidControlsTitle", "LABEL", m_AndroidControlsBox, 0, 0, 10, 10));
	RTEAssert(controlsTitle, "Failed to create Android controls title");
	controlsTitle->SetText("TOUCH CONTROLS");
	controlsTitle->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(4.0F));
	controlsTitle->Resize(TouchUI::S(600.0F), TouchUI::S(40.0F));

	m_AndroidResetControlsButton = dynamic_cast<GUIButton*>(m_GUIControlManager->AddControl("AndroidResetControls", "BUTTON", m_AndroidControlsBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidResetControlsButton, "Failed to create Android reset controls button");
	m_AndroidResetControlsButton->SetText("Reset controls");
	m_AndroidResetControlsButton->Move(contentX + TouchUI::S(664.0F), contentY + TouchUI::S(4.0F));
	m_AndroidResetControlsButton->Resize(TouchUI::S(204.0F), TouchUI::S(42.0F));

	m_AndroidTouchAutoFire = dynamic_cast<GUICheckbox*>(m_GUIControlManager->AddControl("AndroidTouchAutoFire", "CHECKBOX", m_AndroidControlsBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidTouchAutoFire, "Failed to create Android touch auto fire checkbox");
	m_AndroidTouchAutoFire->SetText("Auto-fire when aiming at enemy");
	m_AndroidTouchAutoFire->SetCheck(g_SettingsMan.TouchAutoFireEnabled() ? 1 : 0);
	m_AndroidTouchAutoFire->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(52.0F));
	m_AndroidTouchAutoFire->Resize(TouchUI::S(840.0F), TouchUI::S(40.0F));

	m_AndroidTouchLeftHanded = dynamic_cast<GUICheckbox*>(m_GUIControlManager->AddControl("AndroidTouchLeftHanded", "CHECKBOX", m_AndroidControlsBox, 0, 0, 10, 10));
	RTEAssert(m_AndroidTouchLeftHanded, "Failed to create Android touch left handed checkbox");
	m_AndroidTouchLeftHanded->SetText("Left-handed layout (mirror)");
	m_AndroidTouchLeftHanded->SetCheck(g_SettingsMan.TouchControlsLeftHanded() ? 1 : 0);
	m_AndroidTouchLeftHanded->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(94.0F));
	m_AndroidTouchLeftHanded->Resize(TouchUI::S(840.0F), TouchUI::S(40.0F));

	struct TouchSliderSpec {
		const char* LabelName;
		const char* ValueName;
		const char* SliderName;
		const char* Text;
		int Minimum;
		int Maximum;
	};
	const TouchSliderSpec sliderSpecs[4] = {
	    {"AndroidTouchScaleLabel", "AndroidTouchScaleValue", "AndroidTouchScaleSlider", "Controls size", 70, 140},
	    {"AndroidTouchOpacityLabel", "AndroidTouchOpacityValue", "AndroidTouchOpacitySlider", "Controls opacity", 30, 100},
	    {"AndroidTouchAimLabel", "AndroidTouchAimValue", "AndroidTouchAimSlider", "Aim sensitivity", 50, 160},
	    {"AndroidTouchDeadzoneLabel", "AndroidTouchDeadzoneValue", "AndroidTouchDeadzoneSlider", "Stick dead zone", 3, 30},
	};
	GUISlider* createdSliders[4] = {nullptr, nullptr, nullptr, nullptr};
	for (int i = 0; i < 4; ++i) {
		const int rowY = 140 + i * 78;
		GUILabel* label = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl(sliderSpecs[i].LabelName, "LABEL", m_AndroidControlsBox, 0, 0, 10, 10));
		RTEAssert(label, "Failed to create Android touch slider label");
		label->SetText(sliderSpecs[i].Text);
		label->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(static_cast<float>(rowY)));
		label->Resize(TouchUI::S(560.0F), TouchUI::S(30.0F));

		GUILabel* valueLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->AddControl(sliderSpecs[i].ValueName, "LABEL", m_AndroidControlsBox, 0, 0, 10, 10));
		RTEAssert(valueLabel, "Failed to create Android touch slider value label");
		valueLabel->SetText("");
		valueLabel->Move(contentX + TouchUI::S(620.0F), contentY + TouchUI::S(static_cast<float>(rowY)));
		valueLabel->Resize(TouchUI::S(240.0F), TouchUI::S(30.0F));

		GUISlider* slider = dynamic_cast<GUISlider*>(m_GUIControlManager->AddControl(sliderSpecs[i].SliderName, "SLIDER", m_AndroidControlsBox, 0, 0, 10, 10));
		RTEAssert(slider, "Failed to create Android touch slider");
		slider->SetMinimum(sliderSpecs[i].Minimum);
		slider->SetMaximum(sliderSpecs[i].Maximum);
		slider->SetValueResolution(1);
		slider->Move(contentX + TouchUI::S(20.0F), contentY + TouchUI::S(static_cast<float>(rowY + 30)));
		slider->Resize(TouchUI::S(840.0F), TouchUI::S(38.0F));
		createdSliders[i] = slider;
	}
	m_AndroidTouchScaleSlider = createdSliders[0];
	m_AndroidTouchOpacitySlider = createdSliders[1];
	m_AndroidTouchAimSlider = createdSliders[2];
	m_AndroidTouchDeadzoneSlider = createdSliders[3];
	m_AndroidTouchScaleLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("AndroidTouchScaleValue"));
	m_AndroidTouchOpacityLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("AndroidTouchOpacityValue"));
	m_AndroidTouchAimLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("AndroidTouchAimValue"));
	m_AndroidTouchDeadzoneLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("AndroidTouchDeadzoneValue"));

	m_AndroidTouchScaleSlider->SetValue(static_cast<int>(std::lround(g_SettingsMan.GetTouchControlsScale() * 100.0F)));
	m_AndroidTouchOpacitySlider->SetValue(static_cast<int>(std::lround(g_SettingsMan.GetTouchControlsOpacity() * 100.0F)));
	m_AndroidTouchAimSlider->SetValue(static_cast<int>(std::lround(g_SettingsMan.GetTouchAimSensitivity() * 100.0F)));
	m_AndroidTouchDeadzoneSlider->SetValue(static_cast<int>(std::lround(g_SettingsMan.GetTouchStickDeadzone() * 100.0F)));
	UpdateAndroidTouchValueLabels();
}

void SettingsGUI::UpdateAndroidTouchValueLabels() {
	auto formatPercent = [](GUILabel* label, int value, const char* suffix = "%") {
		if (label) {
			label->SetText(std::to_string(value) + suffix);
		}
	};
	if (m_AndroidTouchScaleSlider) {
		formatPercent(m_AndroidTouchScaleLabel, m_AndroidTouchScaleSlider->GetValue());
	}
	if (m_AndroidTouchOpacitySlider) {
		formatPercent(m_AndroidTouchOpacityLabel, m_AndroidTouchOpacitySlider->GetValue());
	}
	if (m_AndroidTouchAimSlider) {
		formatPercent(m_AndroidTouchAimLabel, m_AndroidTouchAimSlider->GetValue());
	}
	if (m_AndroidTouchDeadzoneSlider) {
		formatPercent(m_AndroidTouchDeadzoneLabel, m_AndroidTouchDeadzoneSlider->GetValue());
	}
	if (m_UIScaleValueLabel && m_UIScaleSlider) {
		m_UIScaleValueLabel->SetText(std::to_string(m_UIScaleSlider->GetValue()) + "%");
	}
}

void SettingsGUI::RefreshDisplaySettingsControls() {
	if (m_AndroidFrameLimitCombo) {
		m_AndroidFrameLimitCombo->SetSelectedIndex(static_cast<int>(g_SettingsMan.GetFrameLimitMode()));
	}
	if (m_AndroidGraphicsQualityCombo) {
		m_AndroidGraphicsQualityCombo->SetSelectedIndex(static_cast<int>(g_SettingsMan.GetGraphicsQuality()));
	}
	if (m_AndroidRenderScaleCombo) {
		m_AndroidRenderScaleCombo->SetSelectedIndex(RenderScaleSettingToComboIndex(g_SettingsMan.GetRenderScale()));
	}
	if (m_AndroidFrostedGlassCheckbox) {
		m_AndroidFrostedGlassCheckbox->SetCheck(g_SettingsMan.GetUIFrostedGlassEnabled() ? 1 : 0);
	}
	if (m_AndroidHighResHudCheckbox) {
		m_AndroidHighResHudCheckbox->SetCheck(g_SettingsMan.GetHighResHUDEnabled() ? 1 : 0);
	}
}

void SettingsGUI::ApplyGraphicsQualityPreset(SettingsMan::GraphicsQualityPreset preset) {
	if (preset == SettingsMan::GraphicsQualityPreset::Custom) {
		// Custom keeps the current values untouched.
		g_SettingsMan.SetGraphicsQuality(preset);
		g_SettingsMan.UpdateSettingsFile();
		RefreshDisplaySettingsControls();
		return;
	}

	float renderScale = 0.0F;
	bool frostedGlass = false;
	bool highResHud = false;
	SettingsMan::FrameLimitMode frameLimit = SettingsMan::FrameLimit60;
	if (preset == SettingsMan::GraphicsQualityPreset::Performance) {
		renderScale = 1.0F;
		frostedGlass = false;
		highResHud = false;
		frameLimit = SettingsMan::FrameLimit60;
	} else if (preset == SettingsMan::GraphicsQualityPreset::Balanced) {
#ifdef __ANDROID__
		renderScale = 1.5F;
		frostedGlass = false;
		highResHud = false;
#else
		renderScale = 0.0F;
		frostedGlass = true;
		highResHud = true;
#endif
		frameLimit = SettingsMan::FrameLimit60;
	} else if (preset == SettingsMan::GraphicsQualityPreset::High) {
		renderScale = 2.0F;
		frostedGlass = true;
		highResHud = true;
		frameLimit = SettingsMan::FrameLimitDisplay;
	}

	// Render scale is the only part that can be refused (while a non-ended Activity exists); the Display tab is hidden in pause.
	// Set the dependent display values first so the render-target rebuild inside ApplyRenderScale already builds the high-resolution
	// HUD with the new values, then roll all of them back atomically if the render scale is refused.
	const bool previousFrostedGlass = g_SettingsMan.GetUIFrostedGlassEnabled();
	const bool previousHighResHud = g_SettingsMan.GetHighResHUDEnabled();
	const SettingsMan::FrameLimitMode previousFrameLimit = g_SettingsMan.GetFrameLimitMode();
	g_SettingsMan.SetUIFrostedGlassEnabled(frostedGlass);
	g_SettingsMan.SetHighResHUDEnabled(highResHud);
	g_SettingsMan.SetFrameLimitMode(frameLimit);
	if (!g_WindowMan.ApplyRenderScale(renderScale)) {
		g_SettingsMan.SetUIFrostedGlassEnabled(previousFrostedGlass);
		g_SettingsMan.SetHighResHUDEnabled(previousHighResHud);
		g_SettingsMan.SetFrameLimitMode(previousFrameLimit);
		RefreshDisplaySettingsControls();
		return;
	}
	g_SettingsMan.SetGraphicsQuality(preset);
	g_WindowMan.ApplySwapInterval();
	// When ApplyRenderScale rebuilt the back buffers it already rebuilt the high-resolution HUD with the new settings;
	// otherwise this applies the changed HUD setting immediately (or defers it safely while an Activity exists).
	g_FrameMan.ApplyHighResHUDSettings();
	g_SettingsMan.UpdateSettingsFile();
	RefreshDisplaySettingsControls();
}

GUICollectionBox* SettingsGUI::GetAndroidContentBox(SettingsMenuScreen screen) const {
	switch (screen) {
		case SettingsMenuScreen::VideoSettingsMenu:
			return m_AndroidDisplayBox;
		case SettingsMenuScreen::AudioSettingsMenu:
			return dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxAudioSettings"));
		case SettingsMenuScreen::InputSettingsMenu:
			return m_AndroidControlsBox;
		case SettingsMenuScreen::GameplaySettingsMenu:
			return dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxGameplaySettings"));
		default:
			return nullptr;
	}
}

void SettingsGUI::ApplyAndroidTabImmediate(SettingsMenuScreen activeMenu) {
	m_AndroidTabOutTransition.Clear();
	m_AndroidTabInTransition.Clear();
	m_AndroidTabSwitchPending = false;

	UpdateAndroidTabVisibility();
	m_AudioSettingsMenu->SetEnabled(false);
	m_GameplaySettingsMenu->SetEnabled(false);
	for (const SettingsMenuScreen screen: {SettingsMenuScreen::VideoSettingsMenu, SettingsMenuScreen::AudioSettingsMenu, SettingsMenuScreen::InputSettingsMenu, SettingsMenuScreen::GameplaySettingsMenu}) {
		if (GUICollectionBox* box = GetAndroidContentBox(screen)) {
			box->Move(m_AndroidContentBaseX, m_AndroidContentBaseY);
		}
	}
	switch (activeMenu) {
		case SettingsMenuScreen::VideoSettingsMenu:
			if (m_AndroidDisplayBox) {
				m_AndroidDisplayBox->SetVisible(true);
				m_AndroidDisplayBox->SetEnabled(true);
			}
			RefreshDisplaySettingsControls();
			break;
		case SettingsMenuScreen::AudioSettingsMenu:
			m_AudioSettingsMenu->SetEnabled(true);
			break;
		case SettingsMenuScreen::InputSettingsMenu:
			if (m_AndroidControlsBox) {
				m_AndroidControlsBox->SetVisible(true);
				m_AndroidControlsBox->SetEnabled(true);
			}
			break;
		case SettingsMenuScreen::GameplaySettingsMenu:
			m_GameplaySettingsMenu->SetEnabled(true);
			break;
		default:
			break;
	}
	m_AndroidActiveContentBox = GetAndroidContentBox(activeMenu);
	m_ActiveSettingsMenuScreen = activeMenu;
	for (size_t i = 0; i < m_SettingsMenuTabs.size(); ++i) {
		if (m_SettingsMenuTabs[i]) {
			m_SettingsMenuTabs[i]->SetCheck(i == static_cast<size_t>(activeMenu));
		}
	}
	m_GUIControlManager->GetManager()->SetFocus(nullptr);
}

void SettingsGUI::CompleteAndroidTabSwitch() {
	const SettingsMenuScreen newTab = m_AndroidPendingTab;
	m_AndroidTabSwitchPending = false;
	if (m_AndroidActiveContentBox) {
		m_AndroidActiveContentBox->SetVisible(false);
		m_AndroidActiveContentBox->SetEnabled(false);
	}
	ApplyAndroidTabImmediate(newTab);
	if (m_AndroidActiveContentBox) {
		m_AndroidTabInTransition.Clear();
		m_AndroidTabInTransition.Add(m_AndroidActiveContentBox, m_AndroidContentBaseX, m_AndroidContentBaseY);
		m_AndroidTabInTransition.StartShow(Vector(28.0F * m_AndroidTabSlideDirection, 0.0F), 0.26F, true);
	}
}

void SettingsGUI::UpdateAndroidTabTransition(float deltaTime) {
	if (m_AndroidTabOutTransition.IsActive()) {
		m_AndroidTabOutTransition.Update(deltaTime);
	}
	if (m_AndroidTabInTransition.IsActive()) {
		m_AndroidTabInTransition.Update(deltaTime);
	}
}

void SettingsGUI::UpdateAndroidTabVisibility() {
	if (!m_AndroidDisplayBox || !m_AndroidControlsBox) {
		return;
	}
	m_AndroidDisplayBox->SetVisible(false);
	m_AndroidDisplayBox->SetEnabled(false);
	m_AndroidControlsBox->SetVisible(false);
	m_AndroidControlsBox->SetEnabled(false);
	// Legacy desktop boxes must never show on Android.
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxVideoSettings"))) {
		box->SetVisible(false);
		box->SetEnabled(false);
	}
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxInputSettings"))) {
		box->SetVisible(false);
		box->SetEnabled(false);
	}
	if (GUICollectionBox* box = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxMiscSettings"))) {
		box->SetVisible(false);
		box->SetEnabled(false);
	}
}

bool SettingsGUI::HandleAndroidTouchEvent(GUIEvent& guiEvent) {
	if (guiEvent.GetType() == GUIEvent::Command && guiEvent.GetControl() == m_AndroidResetControlsButton) {
		g_SettingsMan.SetTouchControlsScale(1.0F);
		g_SettingsMan.SetTouchControlsOpacity(0.85F);
		g_SettingsMan.SetTouchAimSensitivity(1.0F);
		g_SettingsMan.SetTouchStickDeadzone(0.14F);
		g_SettingsMan.SetTouchAutoFireEnabled(true);
		g_SettingsMan.SetTouchControlsLeftHanded(false);
		m_AndroidTouchAutoFire->SetCheck(1);
		m_AndroidTouchLeftHanded->SetCheck(0);
		m_AndroidTouchScaleSlider->SetValue(100);
		m_AndroidTouchOpacitySlider->SetValue(85);
		m_AndroidTouchAimSlider->SetValue(100);
		m_AndroidTouchDeadzoneSlider->SetValue(14);
		UpdateAndroidTouchValueLabels();
		g_SettingsMan.UpdateSettingsFile();
		return true;
	}
	if (guiEvent.GetType() == GUIEvent::Notification) {
		if (guiEvent.GetControl() == m_AndroidResolutionCombo && guiEvent.GetMsg() == GUIComboBox::Closed) {
			const int index = m_AndroidResolutionCombo->GetSelectedIndex();
			if (index >= 0 && index < static_cast<int>(m_AndroidResolutionOptions.size())) {
				const AndroidResolutionOption& option = m_AndroidResolutionOptions[index];
				const int currentMultiplier = std::max(1, static_cast<int>(std::lround(g_WindowMan.GetResMultiplier())));
				if (option.Width != g_WindowMan.GetResX() || option.Height != g_WindowMan.GetResY() || option.Scale != currentMultiplier) {
					if (!g_WindowMan.CanRebuildRenderTargets()) {
						// Resolution changes rebuild render targets and are refused while a non-ended Activity exists; restore the current selection.
						for (size_t i = 0; i < m_AndroidResolutionOptions.size(); ++i) {
							const AndroidResolutionOption& currentOption = m_AndroidResolutionOptions[i];
							if (currentOption.Width == g_WindowMan.GetResX() && currentOption.Height == g_WindowMan.GetResY() && currentOption.Scale == currentMultiplier) {
								m_AndroidResolutionCombo->SetSelectedIndex(static_cast<int>(i));
								break;
							}
						}
						return true;
					}
					const bool fullscreen = UI::IsTouchInterface() ? true : g_WindowMan.IsFullscreen();
					g_WindowMan.ChangeResolution(option.Width, option.Height, static_cast<float>(option.Scale), fullscreen, false);
					g_SettingsMan.UpdateSettingsFile();
				}
			}
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidGraphicsQualityCombo && guiEvent.GetMsg() == GUIComboBox::Closed) {
			const int index = std::clamp(m_AndroidGraphicsQualityCombo->GetSelectedIndex(), 0, c_GraphicsQualityOptionCount - 1);
			const SettingsMan::GraphicsQualityPreset preset = static_cast<SettingsMan::GraphicsQualityPreset>(index);
			if (preset != g_SettingsMan.GetGraphicsQuality()) {
				ApplyGraphicsQualityPreset(preset);
			} else {
				RefreshDisplaySettingsControls();
			}
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidRenderScaleCombo && guiEvent.GetMsg() == GUIComboBox::Closed) {
			const int index = std::clamp(m_AndroidRenderScaleCombo->GetSelectedIndex(), 0, c_RenderScaleOptionCount - 1);
			const float scale = c_RenderScaleOptions[index];
			const float storedScale = g_SettingsMan.GetRenderScale();
			// Explicitly re-selecting Auto re-resolves the render scale from the current presentation fit (e.g. after a live
			// window resize/fullscreen toggle), even though the stored setting is already Auto (0).
			if (scale != storedScale || scale <= 0.0F) {
				if (!g_WindowMan.ApplyRenderScale(scale)) {
					// Render targets cannot be rebuilt while a non-ended Activity exists; keep the previous selection visible.
					RefreshDisplaySettingsControls();
					return true;
				}
				if (scale != storedScale) {
					g_SettingsMan.SetGraphicsQuality(SettingsMan::GraphicsQualityPreset::Custom);
					g_SettingsMan.UpdateSettingsFile();
				}
			}
			RefreshDisplaySettingsControls();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidFrameLimitCombo && guiEvent.GetMsg() == GUIComboBox::Closed) {
			const int index = std::clamp(m_AndroidFrameLimitCombo->GetSelectedIndex(), 0, 2);
			const SettingsMan::FrameLimitMode newMode = static_cast<SettingsMan::FrameLimitMode>(index);
			if (newMode != g_SettingsMan.GetFrameLimitMode()) {
				g_SettingsMan.SetFrameLimitMode(newMode);
				g_WindowMan.ApplySwapInterval();
				g_SettingsMan.SetGraphicsQuality(SettingsMan::GraphicsQualityPreset::Custom);
				g_SettingsMan.UpdateSettingsFile();
			}
			RefreshDisplaySettingsControls();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidFrostedGlassCheckbox) {
			const bool enabled = m_AndroidFrostedGlassCheckbox->GetCheck() != 0;
			if (enabled != g_SettingsMan.GetUIFrostedGlassEnabled()) {
				g_SettingsMan.SetUIFrostedGlassEnabled(enabled);
				g_SettingsMan.SetGraphicsQuality(SettingsMan::GraphicsQualityPreset::Custom);
				g_SettingsMan.UpdateSettingsFile();
			}
			RefreshDisplaySettingsControls();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidHighResHudCheckbox) {
			const bool enabled = m_AndroidHighResHudCheckbox->GetCheck() != 0;
			if (enabled != g_SettingsMan.GetHighResHUDEnabled()) {
				g_SettingsMan.SetHighResHUDEnabled(enabled);
				g_SettingsMan.SetGraphicsQuality(SettingsMan::GraphicsQualityPreset::Custom);
				g_SettingsMan.UpdateSettingsFile();
				// Applied immediately when no Activity is loaded; otherwise deferred until the next Activity start (activity GUIs cache the HUD bitmap).
				g_FrameMan.ApplyHighResHUDSettings();
			}
			RefreshDisplaySettingsControls();
			return true;
		}
		if (m_UIScaleSlider && guiEvent.GetControl() == m_UIScaleSlider) {
			if (m_UIScaleValueLabel) {
				m_UIScaleValueLabel->SetText(std::to_string(m_UIScaleSlider->GetValue()) + "%");
			}
			if (!m_UIScaleSlider->IsCaptured()) {
				g_SettingsMan.SetUIMenuScale(static_cast<float>(m_UIScaleSlider->GetValue()) / 100.0F);
				g_SettingsMan.UpdateSettingsFile();
			} else {
				g_SettingsMan.SetSettingsNeedOverwrite();
			}
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidTouchAutoFire) {
			g_SettingsMan.SetTouchAutoFireEnabled(m_AndroidTouchAutoFire->GetCheck() != 0);
			g_SettingsMan.UpdateSettingsFile();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidTouchLeftHanded) {
			g_SettingsMan.SetTouchControlsLeftHanded(m_AndroidTouchLeftHanded->GetCheck() != 0);
			g_SettingsMan.UpdateSettingsFile();
			return true;
		}
		auto flushSliderChange = [&]() {
			if (guiEvent.GetMsg() == GUISlider::Clicked) {
				g_SettingsMan.UpdateSettingsFile();
			} else {
				g_SettingsMan.SetSettingsNeedOverwrite();
			}
		};
		if (guiEvent.GetControl() == m_AndroidTouchScaleSlider) {
			g_SettingsMan.SetTouchControlsScale(static_cast<float>(m_AndroidTouchScaleSlider->GetValue()) / 100.0F);
			UpdateAndroidTouchValueLabels();
			flushSliderChange();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidTouchOpacitySlider) {
			g_SettingsMan.SetTouchControlsOpacity(static_cast<float>(m_AndroidTouchOpacitySlider->GetValue()) / 100.0F);
			UpdateAndroidTouchValueLabels();
			flushSliderChange();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidTouchAimSlider) {
			g_SettingsMan.SetTouchAimSensitivity(static_cast<float>(m_AndroidTouchAimSlider->GetValue()) / 100.0F);
			UpdateAndroidTouchValueLabels();
			flushSliderChange();
			return true;
		}
		if (guiEvent.GetControl() == m_AndroidTouchDeadzoneSlider) {
			g_SettingsMan.SetTouchStickDeadzone(static_cast<float>(m_AndroidTouchDeadzoneSlider->GetValue()) / 100.0F);
			UpdateAndroidTouchValueLabels();
			flushSliderChange();
			return true;
		}
	}
	return false;
}

void SettingsGUI::RefreshActiveSettingsMenuScreen() {
	SetActiveSettingsMenuScreen(m_ActiveSettingsMenuScreen, false);
}

GUICollectionBox* SettingsGUI::GetActiveDialogBox() const {
	return nullptr;
}

void SettingsGUI::CloseActiveDialogBox() const {
}

void SettingsGUI::DisableSettingsMenuNavigation(bool disable) const {
	m_BackToMainButton->SetEnabled(!disable);
	for (GUITab* settingsTabberTab: m_SettingsMenuTabs) {
		if (settingsTabberTab) {
			settingsTabberTab->SetEnabled(!disable);
		}
	}
}

void SettingsGUI::SetActiveSettingsMenuScreen(SettingsMenuScreen activeMenu, bool playButtonPressSound) {
	if (activeMenu == SettingsMenuScreen::MiscSettingsMenu) {
		return;
	}
	if (!UI::IsTouchInterface() && activeMenu == SettingsMenuScreen::InputSettingsMenu) {
		return;
	}
	if (m_AndroidPauseSettings && activeMenu == SettingsMenuScreen::VideoSettingsMenu) {
		// Display tab is hidden during an Activity: resolution/HUD changes are only applied outside gameplay.
		activeMenu = SettingsMenuScreen::GameplaySettingsMenu;
	}
	// Animate tab changes as a group: the old panel slides out, then the new panel slides in with easing.
	if (playButtonPressSound && activeMenu != m_ActiveSettingsMenuScreen && m_AndroidActiveContentBox) {
		if (m_AndroidTabSwitchPending) {
			// Finish any in-flight switch first so rapid taps always end on the latest tab.
			if (m_AndroidActiveContentBox) {
				m_AndroidActiveContentBox->SetVisible(false);
				m_AndroidActiveContentBox->SetEnabled(false);
			}
			ApplyAndroidTabImmediate(m_AndroidPendingTab);
		}
		GUICollectionBox* oldBox = m_AndroidActiveContentBox;
		if (oldBox && oldBox->GetVisible()) {
			m_AndroidPendingTab = activeMenu;
			m_AndroidTabSwitchPending = true;
			m_AndroidTabSlideDirection = (static_cast<int>(activeMenu) > static_cast<int>(m_ActiveSettingsMenuScreen)) ? 1 : -1;
			for (size_t i = 0; i < m_SettingsMenuTabs.size(); ++i) {
				if (m_SettingsMenuTabs[i]) {
					m_SettingsMenuTabs[i]->SetCheck(i == static_cast<size_t>(activeMenu));
				}
			}
			m_AndroidTabOutTransition.Clear();
			m_AndroidTabOutTransition.Add(oldBox, m_AndroidContentBaseX, m_AndroidContentBaseY);
			m_AndroidTabOutTransition.StartHide(Vector(-16.0F * m_AndroidTabSlideDirection, 0.0F), 0.10F, [this]() { CompleteAndroidTabSwitch(); });
			if (playButtonPressSound) {
				g_GUISound.BackButtonPressSound()->Play();
			}
			return;
		}
	}
	ApplyAndroidTabImmediate(activeMenu);
	if (playButtonPressSound) {
		g_GUISound.BackButtonPressSound()->Play();
	}
}

bool SettingsGUI::HandleInputEvents() {
	UpdateAndroidTabTransition(RTE::UIAnimation::FrameDelta(m_AndroidAnimLastTime));
	m_GUIControlManager->Update();

	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_BackToMainButton) {
				g_SettingsMan.UpdateSettingsFile();
				RefreshActiveSettingsMenuScreen();
				return true;
			}
		}
		if (HandleAndroidTouchEvent(guiEvent)) {
			continue;
		}
		if (guiEvent.GetType() == GUIEvent::Notification || guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetType() == GUIEvent::Notification) {
				if ((guiEvent.GetMsg() == GUIButton::Focused) && dynamic_cast<GUIButton*>(guiEvent.GetControl()) || (guiEvent.GetMsg() == GUITab::Hovered && dynamic_cast<GUITab*>(guiEvent.GetControl()))) {
					g_GUISound.SelectionChangeSound()->Play();
				}

				if (guiEvent.GetMsg() == GUITab::UnPushed) {
					if (guiEvent.GetControl() == m_SettingsMenuTabs[SettingsMenuScreen::VideoSettingsMenu]) {
						SetActiveSettingsMenuScreen(SettingsMenuScreen::VideoSettingsMenu);
					} else if (guiEvent.GetControl() == m_SettingsMenuTabs[SettingsMenuScreen::AudioSettingsMenu]) {
						SetActiveSettingsMenuScreen(SettingsMenuScreen::AudioSettingsMenu);
					} else if (guiEvent.GetControl() == m_SettingsMenuTabs[SettingsMenuScreen::InputSettingsMenu]) {
						SetActiveSettingsMenuScreen(SettingsMenuScreen::InputSettingsMenu);
					} else if (guiEvent.GetControl() == m_SettingsMenuTabs[SettingsMenuScreen::GameplaySettingsMenu]) {
						SetActiveSettingsMenuScreen(SettingsMenuScreen::GameplaySettingsMenu);
					} else if (guiEvent.GetControl() == m_SettingsMenuTabs[SettingsMenuScreen::MiscSettingsMenu]) {
						SetActiveSettingsMenuScreen(SettingsMenuScreen::MiscSettingsMenu);
					}
				}
			}
		}
		switch (m_ActiveSettingsMenuScreen) {
			case SettingsMenuScreen::AudioSettingsMenu:
				m_AudioSettingsMenu->HandleInputEvents(guiEvent);
				break;
			case SettingsMenuScreen::GameplaySettingsMenu:
				m_GameplaySettingsMenu->HandleInputEvents(guiEvent);
				break;
			default:
				break;
		}
	}
	return false;
}

void SettingsGUI::Draw() const {
	m_GUIControlManager->Draw();
	m_GUIControlManager->DrawMouse();
}
