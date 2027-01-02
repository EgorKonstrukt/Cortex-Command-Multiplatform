#include "PauseMenuGUI.h"

#include "WindowMan.h"
#include "FrameMan.h"
#include "ConsoleMan.h"
#include "ActivityMan.h"
#include "UInputMan.h"
#include "SettingsMan.h"
#include "MultiplayerMan.h"

#include "SaveLoadMenuGUI.h"
#include "SettingsGUI.h"
#include "ModManagerGUI.h"

#include "GUI.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUICollectionBox.h"
#include "GUIButton.h"

#include "AllegroTools.h"
#include "TouchUI.h"

using namespace RTE;

void PauseMenuGUI::Clear() {
	m_GUIControlManager = nullptr;
	m_ActiveDialogBox = nullptr;

	m_BackdropBitmap = nullptr;

	m_ActiveMenuScreen = PauseMenuScreen::MainScreen;
	m_UpdateResult = PauseMenuUpdateResult::NoEvent;
	m_ResumeButtonBlinkTimer.Reset();

	m_SaveLoadMenu = nullptr;
	m_SettingsMenu = nullptr;
	m_ModManagerMenu = nullptr;

	m_ButtonHoveredText.fill(std::string());
	m_ButtonUnhoveredText.fill(std::string());
	m_NormalBackButtonHoveredText.clear();
	m_NormalBackButtonUnhoveredText.clear();
	m_HoveredButton = nullptr;
	m_PrevHoveredButtonIndex = 0;

	m_SavingButtonsDisabled = false;
	m_ModManagerButtonDisabled = false;
	m_NetOverlayMode = false;
	m_SuppressBackInput = false;

	m_PauseMenuBox = nullptr;
	m_PauseMenuButtons.fill(nullptr);
}

void PauseMenuGUI::Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuScreenSkin.ini");
	m_GUIControlManager->Load("Base.rte/GUIs/PauseMenuGUI.ini");

	int rootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"))->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());

	m_PauseMenuBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("PauseScreen"));
	m_PauseMenuBox->CenterInParent(true, true);

	m_PauseMenuButtons[PauseMenuButton::BackToMainButton] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonBackToMain"));
	m_PauseMenuButtons[PauseMenuButton::SaveOrLoadGameButton] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonSaveOrLoadGame"));
	m_PauseMenuButtons[PauseMenuButton::SettingsButton] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonSettings"));
	m_PauseMenuButtons[PauseMenuButton::ModManagerButton] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonModManager"));
	m_PauseMenuButtons[PauseMenuButton::ResumeButton] = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonResume"));

	for (size_t pauseMenuButton = 0; pauseMenuButton < m_PauseMenuButtons.size(); ++pauseMenuButton) {
		const std::string buttonText = m_PauseMenuButtons[pauseMenuButton]->GetText();
		m_ButtonHoveredText[pauseMenuButton] = buttonText;
		m_ButtonUnhoveredText[pauseMenuButton] = buttonText;
		m_PauseMenuButtons[pauseMenuButton]->SetText(m_ButtonUnhoveredText[pauseMenuButton]);
	}
	m_NormalBackButtonHoveredText = m_ButtonHoveredText[PauseMenuButton::BackToMainButton];
	m_NormalBackButtonUnhoveredText = m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton];

	if (m_BackdropBitmap) {
		destroy_bitmap(m_BackdropBitmap);
	}
	const BITMAP* backbuffer = g_FrameMan.GetBackBuffer32();
	m_BackdropBitmap = create_bitmap_ex(FrameMan::c_BPP, backbuffer->w, backbuffer->h);
	unsigned int halfTransBlack = makeacol32(0, 0, 0, 96);
	clear_to_color(m_BackdropBitmap, halfTransBlack);

	m_SaveLoadMenu = std::make_unique<SaveLoadMenuGUI>(guiScreen, guiInput, true);
	m_SettingsMenu = std::make_unique<SettingsGUI>(guiScreen, guiInput, true);
	m_ModManagerMenu = std::make_unique<ModManagerGUI>(guiScreen, guiInput, true);
	LayoutTouchPauseMenu();
}

void PauseMenuGUI::LayoutTouchPauseMenu() {
	if (!m_PauseMenuBox || !m_GUIControlManager) {
		return;
	}
	m_PauseMenuBox->SetPositionAbs(0, 0, true);
	m_PauseMenuBox->SetSize(g_WindowMan.GetResX(), g_WindowMan.GetResY());

	const std::array<PauseMenuButton, 5> order = {
	    PauseMenuButton::ResumeButton,
	    PauseMenuButton::SettingsButton,
	    PauseMenuButton::SaveOrLoadGameButton,
	    PauseMenuButton::ModManagerButton,
	    PauseMenuButton::BackToMainButton,
	};
	int visibleCount = 0;
	for (const PauseMenuButton button: order) {
		GUIButton* control = m_PauseMenuButtons[button];
		if (control && control->GetVisible() && control->GetEnabled()) {
			visibleCount++;
		}
	}
	const int buttonWidth = TouchUI::S(440.0F);
	const int buttonHeight = TouchUI::S(62.0F);
	const int gap = TouchUI::S(12.0F);
	const int totalHeight = visibleCount * buttonHeight + std::max(0, visibleCount - 1) * gap;
	int y = (g_WindowMan.GetResY() - totalHeight) / 2;
	const int x = (g_WindowMan.GetResX() - buttonWidth) / 2;
	for (const PauseMenuButton button: order) {
		GUIButton* control = m_PauseMenuButtons[button];
		if (!control || !control->GetVisible() || !control->GetEnabled()) {
			continue;
		}
		control->SetPositionAbs(x, y);
		control->Resize(buttonWidth, buttonHeight);
		control->SetText(m_ButtonUnhoveredText[button]);
		y += buttonHeight + gap;
	}
}

void PauseMenuGUI::SetBackButtonTargetName(const std::string& menuName) {
	const std::string newButtonText = "Back to " + menuName + " Menu";
	m_NormalBackButtonHoveredText = newButtonText;
	m_NormalBackButtonUnhoveredText = newButtonText;
	if (!m_NetOverlayMode) {
		m_ButtonHoveredText[PauseMenuButton::BackToMainButton] = newButtonText;
		m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton] = newButtonText;
		m_PauseMenuButtons[PauseMenuButton::BackToMainButton]->SetText(newButtonText);
	}
	LayoutTouchPauseMenu();
}

void PauseMenuGUI::PlayPauseEntrance() {
	if (!m_PauseMenuBox) {
		return;
	}
	m_GroupTransition.SnapToBase();
	m_GroupTransition.Clear();
	m_GroupTransition.Add(m_PauseMenuBox);
	m_GroupTransition.StartShow(Vector(32.0F, 0.0F), 0.30F, true);
}

void PauseMenuGUI::BeginExitTransition(PauseMenuUpdateResult result) {
	if (!m_PauseMenuBox) {
		m_UpdateResult = result;
		return;
	}
	m_PendingResult = result;
	m_HasPendingResult = true;
	m_GroupTransition.SnapToBase();
	m_GroupTransition.Clear();
	m_GroupTransition.Add(m_PauseMenuBox);
	m_GroupTransition.StartHide(Vector(-30.0F, 0.0F), 0.14F);
}

void PauseMenuGUI::EnableOrDisablePauseMenuFeatures() {
	PlayPauseEntrance();

	const bool disableSavingButtons = m_NetOverlayMode;
	if (m_SavingButtonsDisabled != disableSavingButtons) {
		if (GUIButton* saveOrLoadButton = m_PauseMenuButtons[PauseMenuButton::SaveOrLoadGameButton]) {
			saveOrLoadButton->SetEnabled(!disableSavingButtons);
			saveOrLoadButton->SetVisible(!disableSavingButtons);
			LayoutTouchPauseMenu();
		}
		m_SavingButtonsDisabled = disableSavingButtons;
	}

	bool disableModManager = true;

	if (const Activity* activity = g_ActivityMan.GetActivity(); activity) {
		disableModManager = activity->GetClassName() != "GAScripted";
	}
	if (m_NetOverlayMode) {
		disableModManager = true;
	}

	if (m_ModManagerButtonDisabled != disableModManager) {
		GUIButton* modManagerButton = m_PauseMenuButtons[PauseMenuButton::ModManagerButton];

		modManagerButton->SetEnabled(!disableModManager);
		modManagerButton->SetVisible(!disableModManager);

		LayoutTouchPauseMenu();

		m_ModManagerButtonDisabled = disableModManager;
	}
}

void PauseMenuGUI::ConfigureNetOverlay(bool enabled) {
	const bool wasNetOverlay = m_NetOverlayMode;
	m_NetOverlayMode = enabled;
	m_SuppressBackInput = enabled;

	if (enabled) {
		m_ActiveMenuScreen = PauseMenuScreen::MainScreen;
		m_ActiveDialogBox = nullptr;
		m_UpdateResult = PauseMenuUpdateResult::NoEvent;
		m_HasPendingResult = false;
		m_PendingResult = PauseMenuUpdateResult::NoEvent;
		m_GroupTransition.SnapToBase();
		m_GroupTransition.Clear();
		if (!wasNetOverlay) {
			m_NormalBackButtonHoveredText = m_ButtonHoveredText[PauseMenuButton::BackToMainButton];
			m_NormalBackButtonUnhoveredText = m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton];
		}
		RefreshNetPauseButtonText();
	} else {
		m_ActiveMenuScreen = PauseMenuScreen::MainScreen;
		m_ActiveDialogBox = nullptr;
		m_ButtonHoveredText[PauseMenuButton::BackToMainButton] = m_NormalBackButtonHoveredText;
		m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton] = m_NormalBackButtonUnhoveredText;
	}
	m_HoveredButton = nullptr;
	m_PrevHoveredButtonIndex = 0;

	bool disableModManager = true;
	const bool disableSavingButtons = enabled;
	if (!enabled) {
		if (const Activity* activity = g_ActivityMan.GetActivity(); activity) {
			disableModManager = activity->GetClassName() != "GAScripted";
		}
	}

	bool layoutChanged = false;
	auto setButtonEnabledAndVisible = [&layoutChanged](GUIButton* button, bool enabledAndVisible) {
		if (button && (button->GetEnabled() != enabledAndVisible || button->GetVisible() != enabledAndVisible)) {
			button->SetEnabled(enabledAndVisible);
			button->SetVisible(enabledAndVisible);
			layoutChanged = true;
		}
	};

	setButtonEnabledAndVisible(m_PauseMenuButtons[PauseMenuButton::SaveOrLoadGameButton], !disableSavingButtons);
	setButtonEnabledAndVisible(m_PauseMenuButtons[PauseMenuButton::BackToMainButton], true);
	setButtonEnabledAndVisible(m_PauseMenuButtons[PauseMenuButton::ModManagerButton], !disableModManager);

	m_SavingButtonsDisabled = disableSavingButtons;
	m_ModManagerButtonDisabled = disableModManager;

	for (size_t pauseMenuButton = 0; pauseMenuButton < m_PauseMenuButtons.size(); ++pauseMenuButton) {
		if (m_PauseMenuButtons[pauseMenuButton]) {
			m_PauseMenuButtons[pauseMenuButton]->SetText(m_ButtonUnhoveredText[pauseMenuButton]);
		}
	}

	if (layoutChanged) {
		LayoutTouchPauseMenu();
	}
}

void PauseMenuGUI::RefreshNetPauseButtonText() {
	if (!m_NetOverlayMode) {
		return;
	}
	const std::string label = g_MultiplayerMan.IsMatchPaused() ? "Resume Match" : "Pause Match";
	if (m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton] == label && m_ButtonHoveredText[PauseMenuButton::BackToMainButton] == label) {
		return;
	}
	m_ButtonUnhoveredText[PauseMenuButton::BackToMainButton] = label;
	m_ButtonHoveredText[PauseMenuButton::BackToMainButton] = label;
	if (GUIButton* pauseButton = m_PauseMenuButtons[PauseMenuButton::BackToMainButton]) {
		pauseButton->SetText(label);
	}
}

void PauseMenuGUI::SetActiveMenuScreen(PauseMenuScreen screenToShow, bool playButtonPressSound) {
	if (screenToShow != m_ActiveMenuScreen) {
		m_ActiveMenuScreen = screenToShow;
		if (screenToShow == PauseMenuScreen::SaveOrLoadGameScreen) {
			m_SaveLoadMenu->Refresh();
		}
		if (playButtonPressSound) {
			g_GUISound.ButtonPressSound()->Play();
		}
	}
}

PauseMenuGUI::PauseMenuUpdateResult PauseMenuGUI::Update() {
	m_UpdateResult = PauseMenuUpdateResult::NoEvent;

	if (g_ConsoleMan.IsEnabled() && !g_ConsoleMan.IsReadOnly()) {
		return m_UpdateResult;
	}

	if (m_NetOverlayMode) {
		RefreshNetPauseButtonText();
	}

	const float deltaTime = RTE::UIAnimation::FrameDelta(m_AnimLastTime);
	m_GroupTransition.Update(deltaTime);
	if (m_HasPendingResult) {
		if (!m_GroupTransition.IsActive()) {
			m_UpdateResult = m_PendingResult;
			m_HasPendingResult = false;
			m_GroupTransition.SnapToBase();
			return m_UpdateResult;
		}
		return m_UpdateResult;
	}
	if (m_GroupTransition.IsHiding()) {
		return m_UpdateResult;
	}

	bool backToMainScreen = false;

	switch (m_ActiveMenuScreen) {
		case PauseMenuScreen::MainScreen:
			backToMainScreen = HandleInputEvents();
			BlinkResumeButton();
			break;
		case PauseMenuScreen::SaveOrLoadGameScreen:
			backToMainScreen = m_SaveLoadMenu->HandleInputEvents(this);
			break;
		case PauseMenuScreen::SettingsScreen:
			backToMainScreen = m_SettingsMenu->HandleInputEvents();
			m_ActiveDialogBox = m_SettingsMenu->GetActiveDialogBox();
			break;
		case PauseMenuScreen::ModManagerScreen:
			backToMainScreen = m_ModManagerMenu->HandleInputEvents();
			break;
		default:
			break;
	}
	HandleBackNavigation(backToMainScreen);

	if (m_UpdateResult != PauseMenuUpdateResult::NoEvent) {
		const PauseMenuUpdateResult result = m_UpdateResult;
		m_UpdateResult = PauseMenuUpdateResult::NoEvent;
		BeginExitTransition(result);
	}

	return m_UpdateResult;
}

void PauseMenuGUI::HandleBackNavigation(bool backButtonPressed) {
	const bool escapePressed = !m_SuppressBackInput && g_UInputMan.KeyPressed(SDLK_ESCAPE);
	if (!m_ActiveDialogBox && (backButtonPressed || escapePressed)) {
		if (m_ActiveMenuScreen != PauseMenuScreen::MainScreen) {
			if (m_ActiveMenuScreen == PauseMenuScreen::SettingsScreen || m_ActiveMenuScreen == PauseMenuScreen::ModManagerScreen) {
				if (m_ActiveMenuScreen == PauseMenuScreen::SettingsScreen) {
					m_SettingsMenu->RefreshActiveSettingsMenuScreen();
				}
				g_SettingsMan.UpdateSettingsFile();
			}
			m_ActiveDialogBox = nullptr;
			SetActiveMenuScreen(PauseMenuScreen::MainScreen, false);
		} else {
			m_UpdateResult = PauseMenuUpdateResult::ActivityResumed;
		}
		g_GUISound.BackButtonPressSound()->Play();
	} else if (m_ActiveMenuScreen == PauseMenuScreen::SettingsScreen && m_ActiveDialogBox && escapePressed) {
		m_SettingsMenu->CloseActiveDialogBox();
	}
}

bool PauseMenuGUI::HandleInputEvents() {
	if (m_NetOverlayMode) {
		RefreshNetPauseButtonText();
	}
	if (m_ActiveMenuScreen == PauseMenuScreen::MainScreen) {
		int mousePosX;
		int mousePosY;
		m_GUIControlManager->GetManager()->GetInputController()->GetMousePosition(&mousePosX, &mousePosY);
		UpdateHoveredButton(dynamic_cast<GUIButton*>(m_GUIControlManager->GetControlUnderPoint(mousePosX, mousePosY, m_PauseMenuBox, 1)));
	}
	m_GUIControlManager->Update();

	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_PauseMenuButtons[PauseMenuButton::ResumeButton]) {
				return true;
			} else if (guiEvent.GetControl() == m_PauseMenuButtons[PauseMenuButton::SaveOrLoadGameButton]) {
				SetActiveMenuScreen(PauseMenuScreen::SaveOrLoadGameScreen);
			} else if (guiEvent.GetControl() == m_PauseMenuButtons[PauseMenuButton::SettingsButton]) {
				SetActiveMenuScreen(PauseMenuScreen::SettingsScreen);
			} else if (guiEvent.GetControl() == m_PauseMenuButtons[PauseMenuButton::ModManagerButton]) {
				SetActiveMenuScreen(PauseMenuScreen::ModManagerScreen);
			} else if (guiEvent.GetControl() == m_PauseMenuButtons[PauseMenuButton::BackToMainButton]) {
				if (m_NetOverlayMode) {
					if (g_MultiplayerMan.IsMatchPaused()) {
						g_MultiplayerMan.RequestHostResume();
					} else {
						g_MultiplayerMan.RequestHostPause();
					}
					g_GUISound.ButtonPressSound()->Play();
					RefreshNetPauseButtonText();
				} else {
					g_GUISound.BackButtonPressSound()->Play();
					m_UpdateResult = PauseMenuUpdateResult::BackToMain;
				}
			}
		}
		if (guiEvent.GetType() == GUIEvent::Notification && (guiEvent.GetMsg() == GUIButton::Focused && dynamic_cast<GUIButton*>(guiEvent.GetControl()))) {
			g_GUISound.SelectionChangeSound()->Play();
		}
	}
	return false;
}

void PauseMenuGUI::UpdateHoveredButton(const GUIButton* hoveredButton) {
	int hoveredButtonIndex = -1;
	if (hoveredButton) {
		hoveredButtonIndex = std::distance(m_PauseMenuButtons.begin(), std::find(m_PauseMenuButtons.begin(), m_PauseMenuButtons.end(), hoveredButton));
		if (hoveredButton != m_HoveredButton) {
			m_PauseMenuButtons[hoveredButtonIndex]->SetText(m_ButtonHoveredText[hoveredButtonIndex]);
		}
		m_HoveredButton = m_PauseMenuButtons[hoveredButtonIndex];
	}
	if (!hoveredButton || hoveredButtonIndex != m_PrevHoveredButtonIndex) {
		m_PauseMenuButtons[m_PrevHoveredButtonIndex]->SetText(m_ButtonUnhoveredText[m_PrevHoveredButtonIndex]);
	}

	if (hoveredButtonIndex >= 0) {
		m_PrevHoveredButtonIndex = hoveredButtonIndex;
	} else {
		m_HoveredButton = nullptr;
	}
}

void PauseMenuGUI::BlinkResumeButton() {
	m_PauseMenuButtons[PauseMenuButton::ResumeButton]->SetText(m_ButtonUnhoveredText[PauseMenuButton::ResumeButton]);
}

void PauseMenuGUI::Draw() {
	g_WindowMan.DrawPostProcessBuffer();
	blit(m_BackdropBitmap, g_FrameMan.GetBackBuffer32(), 0, 0, 0, 0, m_BackdropBitmap->w, m_BackdropBitmap->h);

	switch (m_ActiveMenuScreen) {
		case PauseMenuScreen::SaveOrLoadGameScreen:
			m_SaveLoadMenu->Draw();
			break;
		case PauseMenuScreen::SettingsScreen:
			m_SettingsMenu->Draw();
			break;
		case PauseMenuScreen::ModManagerScreen:
			m_ModManagerMenu->Draw();
			break;
		default:
			m_GUIControlManager->Draw();
			break;
	}
	if (m_ActiveDialogBox) {
		SetTrueAlphaBlender();
		// Whatever this box may be at this point it's already been drawn by the owning GUIControlManager, but we need to draw it again on top of the overlay so it's not affected by it.
		m_ActiveDialogBox->Draw(m_GUIControlManager->GetScreen());
	}
	m_GUIControlManager->DrawMouse();
}
