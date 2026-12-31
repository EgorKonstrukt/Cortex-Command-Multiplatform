#include "MainMenuGUI.h"

#include "WindowMan.h"
#include "FrameMan.h"
#include "ActivityMan.h"
#include "UInputMan.h"
#include "SettingsMan.h"
#include "ConsoleMan.h"

#include "GameVersion.h"
#include "TouchUI.h"

#include "GUI.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUICollectionBox.h"
#include "GUIButton.h"
#include "GUILabel.h"

#include "Resources/Credits.h"

using namespace RTE;

void MainMenuGUI::Clear() {
	m_RootBoxMaxWidth = 0;

	m_MainMenuScreenGUIControlManager = nullptr;
	m_SubMenuScreenGUIControlManager = nullptr;
	m_ActiveGUIControlManager = nullptr;
	m_ActiveDialogBox = nullptr;

	m_ActiveMenuScreen = MenuScreen::ScreenCount;
	m_UpdateResult = MainMenuUpdateResult::NoEvent;
	m_MenuScreenChange = false;
	m_MetaGameNoticeShown = false;

	m_ResumeButtonBlinkTimer.Reset();
	m_CreditsScrollTimer.Reset();

	m_SaveLoadMenu = nullptr;
	m_SettingsMenu = nullptr;
	m_ModManagerMenu = nullptr;
	m_MultiplayerMenu = nullptr;

	m_VersionLabel = nullptr;
	m_CreditsTextLabel = nullptr;
	m_CreditsScrollPanel = nullptr;
	m_MainMenuScreens.fill(nullptr);
	m_MainMenuButtons.fill(nullptr);

	m_MainScreenButtonHoveredText.fill(std::string());
	m_MainScreenButtonUnhoveredText.fill(std::string());
	m_MainScreenHoveredButton = nullptr;
	m_MainScreenPrevHoveredButtonIndex = 0;
}

void MainMenuGUI::Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_MainMenuScreenGUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_MainMenuScreenGUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager and load the unified main menu skin");
	m_MainMenuScreenGUIControlManager->Load("Base.rte/GUIs/MainMenuGUI.ini");

	m_SubMenuScreenGUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_SubMenuScreenGUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuSubMenuSkin.ini");
	m_SubMenuScreenGUIControlManager->Load("Base.rte/GUIs/MainMenuSubMenuGUI.ini");

	m_RootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	GUICollectionBox* mainScreenRootBox = dynamic_cast<GUICollectionBox*>(m_MainMenuScreenGUIControlManager->GetControl("root"));
	mainScreenRootBox->Resize(m_RootBoxMaxWidth, g_WindowMan.GetResY());

	GUICollectionBox* subMenuScreenRootBox = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("root"));
	subMenuScreenRootBox->Resize(m_RootBoxMaxWidth, g_WindowMan.GetResY());

	m_MainMenuButtons[MenuButton::BackToMainButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonBackToMain"));
	m_MainMenuButtons[MenuButton::BackToMainButton]->CenterInParent(true, false);

	CreateMainScreen();
	CreateMetaGameNoticeScreen();
	CreateEditorsScreen();
	CreateCreditsScreen();
	CreateQuitScreen();

	m_SaveLoadMenu = std::make_unique<SaveLoadMenuGUI>(guiScreen, guiInput);
	m_SettingsMenu = std::make_unique<SettingsGUI>(guiScreen, guiInput);
	m_ModManagerMenu = std::make_unique<ModManagerGUI>(guiScreen, guiInput);
	m_MultiplayerMenu = std::make_unique<MultiplayerMenuGUI>(guiScreen, guiInput);

	// Reopen the settings screen after resolution/UI scale changes; if a lobby/session is active,
	// reopen the Multiplayer screen instead so the live lobby UI survives menu reinitialization.
	// With no active lobby and no reopen request, start at the main screen as before.
	// Consume the reopen flag unconditionally before combining so it is never left stale when resolution changed.
	const bool reopenSettingsAfterUiReload = g_SettingsMan.ConsumeReopenSettingsAfterUIReload();
	const bool reopenSettings = g_WindowMan.ResolutionChanged() || reopenSettingsAfterUiReload;
	const bool lobbyActive = g_MultiplayerMan.IsLobbyActive();
	SetActiveMenuScreen(lobbyActive ? MenuScreen::MultiplayerScreen : (reopenSettings ? MenuScreen::SettingsScreen : MenuScreen::MainScreen), false);
}

void MainMenuGUI::CreateMainScreen() {
	m_MainMenuScreens[MenuScreen::MainScreen] = dynamic_cast<GUICollectionBox*>(m_MainMenuScreenGUIControlManager->GetControl("MainScreen"));
	m_MainMenuScreens[MenuScreen::MainScreen]->CenterInParent(true, false);

	m_MainMenuButtons[MenuButton::MetaGameButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToMetaGame"));
	m_MainMenuButtons[MenuButton::ScenarioButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToSkirmish"));
	m_MainMenuButtons[MenuButton::SaveOrLoadGameButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonSaveOrLoadGame"));
	m_MainMenuButtons[MenuButton::SettingsButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToOptions"));
	m_MainMenuButtons[MenuButton::ModManagerButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToModManager"));
	m_MainMenuButtons[MenuButton::MultiplayerButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToMultiplayer"));
	m_MainMenuButtons[MenuButton::EditorsButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToEditor"));
	m_MainMenuButtons[MenuButton::CreditsButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonMainToCreds"));
	m_MainMenuButtons[MenuButton::QuitButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonQuit"));
	m_MainMenuButtons[MenuButton::ResumeButton] = dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControl("ButtonResume"));

	if (UI::IsTouchInterface()) {
		// Game editors are desktop tools; hide them on touch devices.
		m_MainMenuButtons[MenuButton::EditorsButton]->SetVisible(false);
		m_MainMenuButtons[MenuButton::EditorsButton]->SetEnabled(false);
	}
	for (int mainScreenButton = MenuButton::MetaGameButton; mainScreenButton <= MenuButton::ResumeButton; ++mainScreenButton) {
		const std::string buttonText = m_MainMenuButtons.at(mainScreenButton)->GetText();
		m_MainScreenButtonHoveredText.at(mainScreenButton) = buttonText;
		m_MainScreenButtonUnhoveredText.at(mainScreenButton) = buttonText;
		m_MainMenuButtons.at(mainScreenButton)->SetText(buttonText);
	}
	m_VersionLabel = dynamic_cast<GUILabel*>(m_MainMenuScreenGUIControlManager->GetControl("VersionLabel"));
	m_VersionLabel->SetText("Community Project\nv" + c_GameVersion.str());
	m_VersionLabel->SetFont(m_MainMenuScreenGUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	LayoutTouchMainScreen();
}

void MainMenuGUI::LayoutTouchMainScreen() {
	GUICollectionBox* mainScreen = m_MainMenuScreens[MenuScreen::MainScreen];
	if (!mainScreen) {
		return;
	}
	mainScreen->SetPositionAbs(0, 0, true);
	mainScreen->SetSize(g_WindowMan.GetResX(), g_WindowMan.GetResY());

	std::vector<MenuButton> order = {
	    MenuButton::ResumeButton,
	    MenuButton::MetaGameButton,
	    MenuButton::ScenarioButton,
	    MenuButton::MultiplayerButton,
	    MenuButton::SaveOrLoadGameButton,
	    MenuButton::SettingsButton,
	    MenuButton::ModManagerButton,
	    MenuButton::CreditsButton,
	};
	if (!UI::IsTouchInterface()) {
		order.push_back(MenuButton::EditorsButton);
	}
	order.push_back(MenuButton::QuitButton);
	int visibleCount = 0;
	for (const MenuButton button: order) {
		GUIButton* control = m_MainMenuButtons[button];
		if (control && control->GetVisible() && control->GetEnabled()) {
			visibleCount++;
		}
	}
	if (visibleCount <= 0) {
		return;
	}
	// Centered column under the original full-size logo. Buttons dynamically shrink slightly if Resume + all desktop buttons are visible.
	const int buttonWidth = TouchUI::S(380.0F);
	const int topLimit = TouchUI::Y(128.0F);
	const int bottomLimit = TouchUI::Y(592.0F);
	const int gap = TouchUI::S(visibleCount > 8 ? 6.0F : 8.0F);
	const int availableHeight = std::max(1, bottomLimit - topLimit);
	const int buttonHeight = std::min(TouchUI::S(46.0F), std::max(TouchUI::S(28.0F), (availableHeight - gap * (visibleCount - 1)) / visibleCount));
	const int totalHeight = visibleCount * buttonHeight + std::max(0, visibleCount - 1) * gap;
	int y = std::max(topLimit, topLimit + ((bottomLimit - topLimit) - totalHeight) / 2);
	const int x = (g_WindowMan.GetResX() - buttonWidth) / 2;
	for (const MenuButton button: order) {
		GUIButton* control = m_MainMenuButtons[button];
		if (!control || !control->GetVisible() || !control->GetEnabled()) {
			continue;
		}
		control->SetPositionAbs(x, y);
		control->Resize(buttonWidth, buttonHeight);
		control->SetText(m_MainScreenButtonUnhoveredText[button]);
		y += buttonHeight + gap;
	}

	if (m_VersionLabel) {
		m_VersionLabel->SetPositionAbs(TouchUI::X(16.0F), TouchUI::Y(546.0F));
		m_VersionLabel->Resize(TouchUI::S(300.0F), TouchUI::S(46.0F));
	}
}

void MainMenuGUI::CreateMetaGameNoticeScreen() {
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen] = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("MetaScreen"));
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen]->CenterInParent(true, false);

	m_MainMenuButtons[MenuButton::PlayTutorialButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonTutorial"));
	m_MainMenuButtons[MenuButton::MetaGameContinueButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonContinue"));
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen]->SetPositionAbs(TouchUI::X(60.0F), TouchUI::Y(16.0F), true);
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen]->Resize(TouchUI::S(840.0F), TouchUI::S(568.0F));
	if (GUILabel* metaLabel = dynamic_cast<GUILabel*>(m_SubMenuScreenGUIControlManager->GetControl("MetaLabel"))) {
		metaLabel->SetPositionAbs(TouchUI::X(78.0F), TouchUI::Y(26.0F));
		metaLabel->Resize(TouchUI::S(804.0F), TouchUI::S(336.0F));
		metaLabel->SetFont(m_SubMenuScreenGUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	}
	m_MainMenuButtons[MenuButton::PlayTutorialButton]->SetPositionAbs(TouchUI::X(300.0F), TouchUI::Y(380.0F));
	m_MainMenuButtons[MenuButton::PlayTutorialButton]->Resize(TouchUI::S(360.0F), TouchUI::S(54.0F));
	m_MainMenuButtons[MenuButton::MetaGameContinueButton]->SetPositionAbs(TouchUI::X(300.0F), TouchUI::Y(444.0F));
	m_MainMenuButtons[MenuButton::MetaGameContinueButton]->Resize(TouchUI::S(360.0F), TouchUI::S(54.0F));
}

void MainMenuGUI::CreateEditorsScreen() {
	m_MainMenuScreens[MenuScreen::EditorScreen] = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("EditorScreen"));
	m_MainMenuScreens[MenuScreen::EditorScreen]->CenterInParent(true, false);

	m_MainMenuButtons[MenuButton::SceneEditorButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonSceneEditor"));
	m_MainMenuButtons[MenuButton::AreaEditorButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonAreaEditor"));
	m_MainMenuButtons[MenuButton::AssemblyEditorButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonAssemblyEditor"));
	m_MainMenuButtons[MenuButton::GibEditorButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonGibPlacement"));
	m_MainMenuButtons[MenuButton::ActorEditorButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("ButtonActorEditor"));

	// Unified glass panel layout for the desktop editor chooser.
	m_MainMenuScreens[MenuScreen::EditorScreen]->SetPositionAbs(TouchUI::X(170.0F), TouchUI::Y(150.0F), true);
	m_MainMenuScreens[MenuScreen::EditorScreen]->Resize(TouchUI::S(620.0F), TouchUI::S(330.0F));
	const std::array<MenuButton, 5> editorButtons = {
	    MenuButton::SceneEditorButton,
	    MenuButton::AreaEditorButton,
	    MenuButton::AssemblyEditorButton,
	    MenuButton::GibEditorButton,
	    MenuButton::ActorEditorButton,
	};
	int editorY = TouchUI::Y(188.0F);
	for (const MenuButton button: editorButtons) {
		if (GUIButton* control = m_MainMenuButtons[button]) {
			control->SetPositionAbs(TouchUI::X(300.0F), editorY);
			control->Resize(TouchUI::S(360.0F), TouchUI::S(42.0F));
			editorY += TouchUI::S(50.0F);
		}
	}
}

void MainMenuGUI::CreateCreditsScreen() {
	m_MainMenuScreens[MenuScreen::CreditsScreen] = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("CreditsScreen"));
	m_MainMenuScreens[MenuScreen::CreditsScreen]->Resize(m_MainMenuScreens[MenuScreen::CreditsScreen]->GetWidth(), g_WindowMan.GetResY());
	m_MainMenuScreens[MenuScreen::CreditsScreen]->CenterInParent(true, false);

	m_CreditsScrollPanel = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("CreditsPanel"));
	m_CreditsScrollPanel->Resize(m_CreditsScrollPanel->GetWidth(), g_WindowMan.GetResY() - m_CreditsScrollPanel->GetYPos() - 50);

	m_CreditsTextLabel = dynamic_cast<GUILabel*>(m_SubMenuScreenGUIControlManager->GetControl("CreditsLabel"));

	// TODO: Get Unicode going!
	// Hack here to change the special characters over 128 in the ANSI ASCII table to match our font files
	for (char& stringChar: s_CreditsText) {
		if (stringChar == -60) {
			stringChar = static_cast<unsigned char>(142); //'Ä'
		} else if (stringChar == -42) {
			stringChar = static_cast<unsigned char>(153); //'Ö'
		} else if (stringChar == -87) {
			stringChar = static_cast<unsigned char>(221); //'©'
		}
	}
	m_CreditsTextLabel->SetText(s_CreditsText);
	m_MainMenuScreens[MenuScreen::CreditsScreen]->SetPositionAbs(TouchUI::X(40.0F), TouchUI::Y(54.0F), true);
	m_MainMenuScreens[MenuScreen::CreditsScreen]->Resize(TouchUI::S(880.0F), TouchUI::S(466.0F));
	m_CreditsScrollPanel->SetPositionAbs(TouchUI::X(40.0F), TouchUI::Y(54.0F));
	m_CreditsScrollPanel->Resize(TouchUI::S(880.0F), TouchUI::S(430.0F));
	m_CreditsTextLabel->SetPositionAbs(TouchUI::X(40.0F), TouchUI::Y(62.0F));
	m_CreditsTextLabel->Resize(TouchUI::S(880.0F), m_CreditsTextLabel->GetHeight());
	m_CreditsTextLabel->SetFont(m_SubMenuScreenGUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	m_CreditsTextLabel->ResizeHeightToFit();
}

void MainMenuGUI::CreateQuitScreen() {
	m_MainMenuScreens[MenuScreen::QuitScreen] = dynamic_cast<GUICollectionBox*>(m_SubMenuScreenGUIControlManager->GetControl("QuitConfirmBox"));
	m_MainMenuScreens[MenuScreen::QuitScreen]->CenterInParent(true, false);

	m_MainMenuButtons[MenuButton::QuitConfirmButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("QuitConfirmButton"));
	m_MainMenuButtons[MenuButton::QuitCancelButton] = dynamic_cast<GUIButton*>(m_SubMenuScreenGUIControlManager->GetControl("QuitCancelButton"));
	GUICollectionBox* quitBox = m_MainMenuScreens[MenuScreen::QuitScreen];
	quitBox->Resize(TouchUI::S(560.0F), TouchUI::S(250.0F));
	quitBox->CenterInParent(true, true);
	const int quitX = quitBox->GetXPos();
	const int quitY = quitBox->GetYPos();
	if (GUILabel* quitLabel = dynamic_cast<GUILabel*>(m_SubMenuScreenGUIControlManager->GetControl("QuitConfirmLabel"))) {
		quitLabel->SetPositionAbs(quitX + TouchUI::S(24.0F), quitY + TouchUI::S(24.0F));
		quitLabel->Resize(TouchUI::S(512.0F), TouchUI::S(104.0F));
	}
	m_MainMenuButtons[MenuButton::QuitConfirmButton]->SetPositionAbs(quitX + TouchUI::S(24.0F), quitY + TouchUI::S(156.0F));
	m_MainMenuButtons[MenuButton::QuitConfirmButton]->Resize(TouchUI::S(240.0F), TouchUI::S(60.0F));
	m_MainMenuButtons[MenuButton::QuitCancelButton]->SetPositionAbs(quitX + TouchUI::S(296.0F), quitY + TouchUI::S(156.0F));
	m_MainMenuButtons[MenuButton::QuitCancelButton]->Resize(TouchUI::S(240.0F), TouchUI::S(60.0F));
}

void MainMenuGUI::PlayGroupEntrance(GUICollectionBox* box, float offsetX, float duration) {
	if (!box) {
		return;
	}
	m_ScreenTransition.SnapToBase();
	m_ScreenTransition.Clear();
	m_ScreenTransition.Add(box);
	m_ScreenTransition.StartShow(Vector(offsetX, 0.0F), duration, true);
}

void MainMenuGUI::HideAllScreens() {
	if (m_ScreenTransition.IsActive()) {
		m_ScreenTransition.SnapToBase();
		m_ScreenTransition.Clear();
	}
	for (GUICollectionBox* menuScreen: m_MainMenuScreens) {
		if (menuScreen) {
			menuScreen->SetVisible(false);
		}
	}
	m_MenuScreenChange = true;
}

void MainMenuGUI::SetActiveMenuScreen(MenuScreen screenToShow, bool playButtonPressSound) {
	if (screenToShow != m_ActiveMenuScreen) {
		HideAllScreens();
		m_ActiveMenuScreen = screenToShow;
		m_ActiveGUIControlManager = (m_ActiveMenuScreen == MenuScreen::MainScreen) ? m_MainMenuScreenGUIControlManager.get() : m_SubMenuScreenGUIControlManager.get();
		m_MenuScreenChange = true;

		if (screenToShow == MenuScreen::SaveOrLoadGameScreen) {
			m_SaveLoadMenu->Refresh();
		}
		if (screenToShow == MenuScreen::MultiplayerScreen && m_MultiplayerMenu) {
			m_MultiplayerMenu->OnEnterScreen();
		}

		if (playButtonPressSound) {
			g_GUISound.ButtonPressSound()->Play();
		}
	}
}

void MainMenuGUI::ShowMainScreen() {
	m_VersionLabel->SetVisible(true);

	m_MainMenuScreens[MenuScreen::MainScreen]->SetVisible(true);

	m_MainMenuButtons[MenuButton::BackToMainButton]->SetVisible(false);
	m_MainMenuButtons[MenuButton::ResumeButton]->SetVisible(false);

	LayoutTouchMainScreen();
	PlayGroupEntrance(m_MainMenuScreens[MenuScreen::MainScreen], -26.0F, 0.34F);
	m_MenuScreenChange = false;
}

void MainMenuGUI::ShowMetaGameNoticeScreen() {
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen]->SetVisible(true);
	m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen]->GUIPanel::AddChild(m_MainMenuButtons[MenuButton::BackToMainButton]);

	m_MainMenuButtons[MenuButton::BackToMainButton]->SetVisible(true);
	m_MainMenuButtons[MenuButton::BackToMainButton]->SetPositionAbs(TouchUI::X(300.0F), TouchUI::Y(510.0F));
	m_MainMenuButtons[MenuButton::BackToMainButton]->Resize(TouchUI::S(360.0F), TouchUI::S(50.0F));

	GUILabel* metaNoticeLabel = dynamic_cast<GUILabel*>(m_SubMenuScreenGUIControlManager->GetControl("MetaLabel"));

	std::string metaNotice = {
	    "- A T T E N T I O N -\n\n"
	    "Please note that Conquest mode is very INCOMPLETE and flawed, and the Cortex Command Community Project team will be remaking it from the ground-up in future. "
	    "For now though, it's fully playable, and you can absolutely enjoy playing it with the A.I. and/or up to three friends. Alternatively, check out Void Wanderers on cccp.mod.io!\n\n"
	    "Also, if you have not yet played Cortex Command, we recommend you first try the tutorial:"};
	metaNoticeLabel->SetText(metaNotice);
	metaNoticeLabel->SetVisible(true);

	// Flag that this notice has now been shown once, so no need to keep showing it
	m_MetaGameNoticeShown = true;

	PlayGroupEntrance(m_MainMenuScreens[MenuScreen::MetaGameNoticeScreen], 30.0F, 0.32F);
	m_MenuScreenChange = false;
}

void MainMenuGUI::ShowEditorsScreen() {
	m_MainMenuScreens[MenuScreen::EditorScreen]->SetVisible(true);
	m_MainMenuScreens[MenuScreen::EditorScreen]->GUIPanel::AddChild(m_MainMenuButtons[MenuButton::BackToMainButton]);

	m_MainMenuButtons[MenuButton::BackToMainButton]->SetVisible(true);
	m_MainMenuButtons[MenuButton::BackToMainButton]->SetPositionAbs(TouchUI::X(300.0F), TouchUI::Y(430.0F));
	m_MainMenuButtons[MenuButton::BackToMainButton]->Resize(TouchUI::S(360.0F), TouchUI::S(42.0F));
	PlayGroupEntrance(m_MainMenuScreens[MenuScreen::EditorScreen], 30.0F, 0.30F);
	m_MenuScreenChange = false;
}

void MainMenuGUI::ShowCreditsScreen() {
	m_MainMenuScreens[MenuScreen::CreditsScreen]->SetVisible(true);
	m_MainMenuScreens[MenuScreen::CreditsScreen]->GUIPanel::AddChild(m_MainMenuButtons[MenuButton::BackToMainButton]);

	m_MainMenuButtons[MenuButton::BackToMainButton]->SetVisible(true);
	m_MainMenuButtons[MenuButton::BackToMainButton]->SetPositionAbs(TouchUI::X(330.0F), TouchUI::Y(512.0F));
	m_MainMenuButtons[MenuButton::BackToMainButton]->Resize(TouchUI::S(300.0F), TouchUI::S(52.0F));
	m_CreditsTextLabel->SetPositionRel(0, m_CreditsScrollPanel->GetHeight());

	m_VersionLabel->SetVisible(false);

	m_CreditsScrollTimer.Reset();
	PlayGroupEntrance(m_MainMenuScreens[MenuScreen::CreditsScreen], -28.0F, 0.32F);

	m_MenuScreenChange = false;
}

void MainMenuGUI::ShowQuitScreenOrQuit() {
	if (m_ActiveMenuScreen != MenuScreen::QuitScreen && g_ActivityMan.GetActivity() && (g_ActivityMan.GetActivity()->GetActivityState() == Activity::Running || g_ActivityMan.GetActivity()->GetActivityState() == Activity::Editing)) {
		SetActiveMenuScreen(MenuScreen::QuitScreen);
		m_MainMenuScreens[MenuScreen::QuitScreen]->SetVisible(true);
		PlayGroupEntrance(m_MainMenuScreens[MenuScreen::QuitScreen], 24.0F, 0.26F);
		m_MenuScreenChange = false;
	} else {
		m_UpdateResult = MainMenuUpdateResult::Quit;
	}
}

void MainMenuGUI::ShowAndBlinkResumeButton() {
	if (!m_MainMenuButtons[MenuButton::ResumeButton]->GetVisible()) {
		m_ResumeButtonBlinkTimer.Reset();
		if (g_ActivityMan.GetActivity() && (g_ActivityMan.GetActivity()->GetActivityState() == Activity::Running || g_ActivityMan.GetActivity()->GetActivityState() == Activity::Editing)) {
			m_MainMenuButtons[MenuButton::ResumeButton]->SetVisible(true);
			LayoutTouchMainScreen();
		}
	} else {
		m_MainMenuButtons[MenuButton::ResumeButton]->SetText(m_MainMenuButtons[MenuButton::ResumeButton]->GetText());
	}
}

bool MainMenuGUI::RollCredits() {
	int scrollDuration = m_CreditsTextLabel->GetHeight() * 50;
	float scrollDist = static_cast<float>(m_CreditsScrollPanel->GetHeight() + m_CreditsTextLabel->GetHeight());
	float scrollProgress = static_cast<float>(m_CreditsScrollTimer.GetElapsedRealTimeMS()) / static_cast<float>(scrollDuration);
	m_CreditsTextLabel->SetPositionRel(0, m_CreditsScrollPanel->GetHeight() - static_cast<int>(scrollDist * scrollProgress));

	if (m_CreditsScrollTimer.IsPastRealMS(scrollDuration + 1000)) {
		return true;
	}
	return false;
}

MainMenuGUI::MainMenuUpdateResult MainMenuGUI::Update() {
	m_UpdateResult = MainMenuUpdateResult::NoEvent;

	if (g_ConsoleMan.IsEnabled() && !g_ConsoleMan.IsReadOnly()) {
		return m_UpdateResult;
	}

	m_ScreenTransition.Update(RTE::UIAnimation::FrameDelta(m_AnimLastTime));

	bool backToMainMenu = false;

	switch (m_ActiveMenuScreen) {
		case MenuScreen::MainScreen:
			if (m_MenuScreenChange) {
				ShowMainScreen();
			}
			backToMainMenu = HandleInputEvents();
			ShowAndBlinkResumeButton();
			break;
		case MenuScreen::MetaGameNoticeScreen:
			if (m_MenuScreenChange) {
				ShowMetaGameNoticeScreen();
			}
			backToMainMenu = HandleInputEvents();
			break;
		case MenuScreen::SaveOrLoadGameScreen:
			backToMainMenu = m_SaveLoadMenu->HandleInputEvents();
			break;
		case MenuScreen::SettingsScreen:
			backToMainMenu = m_SettingsMenu->HandleInputEvents();
			m_ActiveDialogBox = m_SettingsMenu->GetActiveDialogBox();
			break;
		case MenuScreen::ModManagerScreen:
			backToMainMenu = m_ModManagerMenu->HandleInputEvents();
			break;
		case MenuScreen::MultiplayerScreen:
			backToMainMenu = m_MultiplayerMenu->HandleInputEvents();
			break;
		case MenuScreen::EditorScreen:
			if (m_MenuScreenChange) {
				ShowEditorsScreen();
			}
			backToMainMenu = HandleInputEvents();
			break;
		case MenuScreen::CreditsScreen:
			if (m_MenuScreenChange) {
				ShowCreditsScreen();
			}
			backToMainMenu = RollCredits() ? true : HandleInputEvents();
			break;
		case MenuScreen::QuitScreen:
			backToMainMenu = HandleInputEvents();
			m_ActiveDialogBox = m_MainMenuScreens[MenuScreen::QuitScreen]->GetVisible() ? m_MainMenuScreens[MenuScreen::QuitScreen] : nullptr;
			break;
		default:
			break;
	}
	HandleBackNavigation(backToMainMenu);

	if (m_UpdateResult == MainMenuUpdateResult::ActivityStarted || m_UpdateResult == MainMenuUpdateResult::ActivityResumed) {
		m_MainMenuButtons[MenuButton::ResumeButton]->SetVisible(false);
	}
	return m_UpdateResult;
}

void MainMenuGUI::HandleBackNavigation(bool backButtonPressed) {
	if ((!m_ActiveDialogBox || m_ActiveDialogBox == m_MainMenuScreens[MenuScreen::QuitScreen]) && (backButtonPressed || g_UInputMan.KeyPressed(SDLK_ESCAPE))) {
		if (m_ActiveMenuScreen != MenuScreen::MainScreen) {
			if (m_ActiveMenuScreen == MenuScreen::SettingsScreen || m_ActiveMenuScreen == MenuScreen::ModManagerScreen) {
				if (m_ActiveMenuScreen == MenuScreen::SettingsScreen) {
					m_SettingsMenu->RefreshActiveSettingsMenuScreen();
				}
				g_SettingsMan.UpdateSettingsFile();
			} else if (m_ActiveMenuScreen == MenuScreen::CreditsScreen) {
				m_UpdateResult = MainMenuUpdateResult::BackToMainFromCredits;
			} else if (m_ActiveMenuScreen == MenuScreen::MultiplayerScreen) {
				m_MultiplayerMenu->OnLeaveScreen();
			}
			m_ActiveDialogBox = nullptr;
			SetActiveMenuScreen(MenuScreen::MainScreen, false);
			g_GUISound.BackButtonPressSound()->Play();
		} else {
			ShowQuitScreenOrQuit();
		}
	} else if (m_ActiveMenuScreen == MenuScreen::SettingsScreen && m_ActiveDialogBox && g_UInputMan.KeyPressed(SDLK_ESCAPE)) {
		m_SettingsMenu->CloseActiveDialogBox();
	}
}

bool MainMenuGUI::HandleInputEvents() {
	if (m_ActiveMenuScreen == MenuScreen::MainScreen) {
		int mouseX = 0;
		int mouseY = 0;
		m_ActiveGUIControlManager->GetManager()->GetInputController()->GetMousePosition(&mouseX, &mouseY);
		UpdateMainScreenHoveredButton(dynamic_cast<GUIButton*>(m_MainMenuScreenGUIControlManager->GetControlUnderPoint(mouseX, mouseY, m_MainMenuScreens[MenuScreen::MainScreen], 1)));
	}
	m_ActiveGUIControlManager->Update();

	GUIEvent guiEvent;
	while (m_ActiveGUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_MainMenuButtons[MenuButton::BackToMainButton]) {
				return true;
			}
			switch (m_ActiveMenuScreen) {
				case MenuScreen::MainScreen:
					HandleMainScreenInputEvents(guiEvent.GetControl());
					break;
				case MenuScreen::MetaGameNoticeScreen:
					HandleMetaGameNoticeScreenInputEvents(guiEvent.GetControl());
					break;
				case MenuScreen::EditorScreen:
					HandleEditorsScreenInputEvents(guiEvent.GetControl());
					break;
				case MenuScreen::QuitScreen:
					HandleQuitScreenInputEvents(guiEvent.GetControl());
					break;
				default:
					break;
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification && (guiEvent.GetMsg() == GUIButton::Focused && dynamic_cast<GUIButton*>(guiEvent.GetControl()))) {
			g_GUISound.SelectionChangeSound()->Play();
		}
	}
	return false;
}

void MainMenuGUI::HandleMainScreenInputEvents(const GUIControl* guiEventControl) {
	if (guiEventControl == m_MainMenuButtons[MenuButton::MetaGameButton]) {
		if (!m_MetaGameNoticeShown) {
			SetActiveMenuScreen(MenuScreen::MetaGameNoticeScreen);
		} else {
			m_UpdateResult = MainMenuUpdateResult::MetaGameStarted;
			SetActiveMenuScreen(MenuScreen::MainScreen);
		}
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::ScenarioButton]) {
		m_UpdateResult = MainMenuUpdateResult::ScenarioStarted;
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::SaveOrLoadGameButton]) {
		SetActiveMenuScreen(MenuScreen::SaveOrLoadGameScreen);
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::SettingsButton]) {
		SetActiveMenuScreen(MenuScreen::SettingsScreen);
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::EditorsButton]) {
		SetActiveMenuScreen(MenuScreen::EditorScreen);
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::ModManagerButton]) {
		SetActiveMenuScreen(MenuScreen::ModManagerScreen);
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::MultiplayerButton]) {
		SetActiveMenuScreen(MenuScreen::MultiplayerScreen);
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::CreditsButton]) {
		SetActiveMenuScreen(MenuScreen::CreditsScreen);
		m_UpdateResult = MainMenuUpdateResult::EnterCreditsScreen;
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::QuitButton]) {
		ShowQuitScreenOrQuit();
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::ResumeButton]) {
		m_UpdateResult = MainMenuUpdateResult::ActivityResumed;
		g_GUISound.BackButtonPressSound()->Play();
	}
}

void MainMenuGUI::HandleMetaGameNoticeScreenInputEvents(const GUIControl* guiEventControl) {
	if (guiEventControl == m_MainMenuButtons[MenuButton::PlayTutorialButton]) {
		m_UpdateResult = MainMenuUpdateResult::ActivityStarted;
		SetActiveMenuScreen(MenuScreen::MainScreen);
		g_GUISound.ExitMenuSound()->Play();
		g_ActivityMan.SetStartTutorialActivity();
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::MetaGameContinueButton]) {
		m_UpdateResult = MainMenuUpdateResult::MetaGameStarted;
		SetActiveMenuScreen(MenuScreen::MainScreen);
	}
}

void MainMenuGUI::HandleEditorsScreenInputEvents(const GUIControl* guiEventControl) {
	std::string editorToStart;
	if (guiEventControl == m_MainMenuButtons[MenuButton::SceneEditorButton]) {
		editorToStart = "SceneEditor";
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::AreaEditorButton]) {
		editorToStart = "AreaEditor";
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::AssemblyEditorButton]) {
		editorToStart = "AssemblyEditor";
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::GibEditorButton]) {
		editorToStart = "GibEditor";
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::ActorEditorButton]) {
		editorToStart = "ActorEditor";
	}
	if (!editorToStart.empty()) {
		m_UpdateResult = MainMenuUpdateResult::ActivityStarted;
		SetActiveMenuScreen(MenuScreen::MainScreen, false);
		g_GUISound.ExitMenuSound()->Play();
		g_ActivityMan.SetStartEditorActivity(editorToStart);
	}
}

void MainMenuGUI::HandleQuitScreenInputEvents(const GUIControl* guiEventControl) {
	if (guiEventControl == m_MainMenuButtons[MenuButton::QuitConfirmButton]) {
		m_UpdateResult = MainMenuUpdateResult::Quit;
		g_GUISound.ButtonPressSound()->Play();
	} else if (guiEventControl == m_MainMenuButtons[MenuButton::QuitCancelButton]) {
		SetActiveMenuScreen(MenuScreen::MainScreen);
	}
}

void MainMenuGUI::UpdateMainScreenHoveredButton(const GUIButton* hoveredButton) {
	int hoveredButtonIndex = -1;
	if (hoveredButton) {
		hoveredButtonIndex = std::distance(m_MainMenuButtons.begin(), std::find(m_MainMenuButtons.begin(), m_MainMenuButtons.end(), hoveredButton));
		if (hoveredButton != m_MainScreenHoveredButton) {
			m_MainMenuButtons.at(hoveredButtonIndex)->SetText(m_MainScreenButtonHoveredText.at(hoveredButtonIndex));
		}
		m_MainScreenHoveredButton = m_MainMenuButtons.at(hoveredButtonIndex);
	}
	if (!hoveredButton || hoveredButtonIndex != m_MainScreenPrevHoveredButtonIndex) {
		m_MainMenuButtons.at(m_MainScreenPrevHoveredButtonIndex)->SetText(m_MainScreenButtonUnhoveredText.at(m_MainScreenPrevHoveredButtonIndex));
	}

	if (hoveredButtonIndex >= 0) {
		m_MainScreenPrevHoveredButtonIndex = hoveredButtonIndex;
	} else {
		m_MainScreenHoveredButton = nullptr;
	}
}

void MainMenuGUI::Draw() {
	// Early return to avoid single frame flicker when title screen goes into transition from the meta notice screen to meta config screen.
	if (m_UpdateResult == MainMenuUpdateResult::MetaGameStarted) {
		return;
	}
	switch (m_ActiveMenuScreen) {
		case MenuScreen::SaveOrLoadGameScreen:
			m_SaveLoadMenu->Draw();
			break;
		case MenuScreen::SettingsScreen:
			m_SettingsMenu->Draw();
			break;
		case MenuScreen::ModManagerScreen:
			m_ModManagerMenu->Draw();
			break;
		case MenuScreen::MultiplayerScreen:
			m_MultiplayerMenu->Draw();
			break;
		default:
			m_ActiveGUIControlManager->Draw();
			break;
	}
	if (m_ActiveDialogBox) {
		set_trans_blender(128, 128, 128, 128);
		draw_trans_sprite(g_FrameMan.GetBackBuffer32(), g_FrameMan.GetOverlayBitmap32(), 0, 0);
		// Whatever this box may be at this point it's already been drawn by the owning GUIControlManager, but we need to draw it again on top of the overlay so it's not affected by it.
		m_ActiveDialogBox->Draw(m_ActiveGUIControlManager->GetScreen());
	}
	m_ActiveGUIControlManager->DrawMouse();
}
