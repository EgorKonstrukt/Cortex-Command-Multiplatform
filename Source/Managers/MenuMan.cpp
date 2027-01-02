#include "MenuMan.h"
#include "SettingsMan.h"
#include "WindowMan.h"
#include "FrameMan.h"
#include "UInputMan.h"
#include "PresetMan.h"
#include "MetaMan.h"

#include "GUI.h"
#include "AllegroScreen.h"
#include "AllegroBitmap.h"
#include "GUIInputWrapper.h"

#include "Controller.h"
#include "TitleScreen.h"
#include "MainMenuGUI.h"
#include "ScenarioGUI.h"
#include "PauseMenuGUI.h"
#include "MetagameGUI.h"
#include "LoadingScreen.h"
#include "System.h"

#include "allegro.h"

#include <algorithm>

using namespace RTE;

void MenuMan::Initialize(bool firstTimeInit) {
	m_ActiveMenu = ActiveMenu::MenusDisabled;
	m_NetPauseOverlayOpen = false;

	m_GUIScreen.reset();
	delete m_LowResGUIScreen;
	m_LowResGUIScreen = nullptr;
	if (m_HighResMenuBitmap) {
		destroy_bitmap(m_HighResMenuBitmap);
		m_HighResMenuBitmap = nullptr;
	}

	m_LowResGUIScreen = new AllegroScreen(g_FrameMan.GetBackBuffer32());
	m_GUIInput = std::make_unique<GUIInputWrapper>(-1, g_UInputMan.GetJoystickCount() > 0);

	m_MenuRenderScale = 1.0F;
	if (g_WindowMan.GetResX() > 0 && g_WindowMan.GetResY() > 0) {
		// Render the menu GUI at exactly the same resolution as the game frame, so it lines up 1:1 and stays crisp.
		m_MenuRenderScale = std::max(1.0F, g_WindowMan.GetRenderScale());
	}

	// The unified UI always renders menus into the dedicated high-resolution frame buffer on both desktop and Android.
	// This keeps frosted glass, alpha fades and crisp animations identical on every platform.
	{
		const int highResWidth = std::max(1, g_WindowMan.GetRenderResX());
		const int highResHeight = std::max(1, g_WindowMan.GetRenderResY());
		m_HighResMenuBitmap = create_bitmap_ex(32, highResWidth, highResHeight);
		clear_to_color(m_HighResMenuBitmap, 0);
		m_GUIScreen = std::make_unique<AllegroScreen>(m_HighResMenuBitmap, m_MenuRenderScale);
	}

	if (firstTimeInit) {
		m_IsInMenuScreen = false;
		g_LoadingScreen.Create(m_LowResGUIScreen, m_GUIInput.get(), g_SettingsMan.GetLoadingScreenProgressReportDisabled());
	}

	m_TitleScreen = std::make_unique<TitleScreen>(m_LowResGUIScreen);
	m_MainMenu = std::make_unique<MainMenuGUI>(m_GUIScreen.get(), m_GUIInput.get());
	m_ScenarioMenu = std::make_unique<ScenarioGUI>(m_GUIScreen.get(), m_GUIInput.get());
	m_PauseMenu = std::make_unique<PauseMenuGUI>(m_GUIScreen.get(), m_GUIInput.get());

	// TODO: MetaGameGUI doesn't seem to actually do anything with the Controller but removing conflicts with the second Create() method so that needs to be sorted out sometime in the year 3000.
	m_MenuController = std::make_unique<Controller>(Controller::CIM_PLAYER);
	g_MetaMan.GetGUI()->Create(m_MenuController.get());
}

void MenuMan::Reinitialize() {
	g_MetaMan.GetGUI()->Destroy();

	m_PauseMenu.reset();
	m_ScenarioMenu.reset();
	m_MainMenu.reset();
	m_TitleScreen.reset();
	m_MenuController.reset();

	Initialize(false);
}

void MenuMan::SetActiveMenu() {
	ActiveMenu newActiveMenu = ActiveMenu::MenusDisabled;

	switch (m_TitleScreen->GetTitleTransitionState()) {
		case TitleScreen::TitleTransition::MainMenu:
		case TitleScreen::TitleTransition::MainMenuToCredits:
			newActiveMenu = ActiveMenu::MainMenuActive;
			break;
		case TitleScreen::TitleTransition::ScenarioMenu:
			newActiveMenu = ActiveMenu::ScenarioMenuActive;
			break;
		case TitleScreen::TitleTransition::MetaGameMenu:
			newActiveMenu = ActiveMenu::MetaGameMenuActive;
			break;
		case TitleScreen::TitleTransition::PauseMenu:
			newActiveMenu = ActiveMenu::PauseMenuActive;
			break;
		default:
			break;
	}

	if (newActiveMenu != m_ActiveMenu) {
		m_ActiveMenu = newActiveMenu;
		switch (m_ActiveMenu) {
			case ActiveMenu::ScenarioMenuActive:
				m_ScenarioMenu->SetEnabled(m_TitleScreen->GetPlanetPos(), m_TitleScreen->GetPlanetRadius());
				m_TitleScreen->SetPlanetViewTransform(m_ScenarioMenu->GetPlanetViewOffset(), m_ScenarioMenu->GetPlanetViewZoom());
				break;
			case ActiveMenu::MetaGameMenuActive:
				m_TitleScreen->SetPlanetViewTransform(Vector(), 1.0F);
				g_MetaMan.GetGUI()->SetPlanetInfo(m_TitleScreen->GetPlanetPos(), m_TitleScreen->GetPlanetRadius());
				g_MetaMan.GetGUI()->SetEnabled();
				break;
			case ActiveMenu::PauseMenuActive:
				m_PauseMenu->EnableOrDisablePauseMenuFeatures();
				if (g_MetaMan.GameInProgress()) {
					m_PauseMenu->SetBackButtonTargetName("Conquest");
				} else {
					if (const Activity* activity = g_ActivityMan.GetActivity(); activity && activity->GetPresetName() == "None") {
						m_PauseMenu->SetBackButtonTargetName("Main");
					} else {
						m_PauseMenu->SetBackButtonTargetName("Scenario");
					}
				}
				break;
			default:
				m_TitleScreen->SetPlanetViewTransform(Vector(), 1.0F);
				break;
		}
	}
}

void MenuMan::HandleTransitionIntoMenuLoop() {
	if (g_MetaMan.GameInProgress()) {
		if (g_ActivityMan.SkipPauseMenuWhenPausingActivity()) {
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::MetaGameFadeIn);
		} else {
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::PauseMenu);
		}
	} else if (!g_ActivityMan.ActivitySetToRestart()) {
		if (const Activity* activity = g_ActivityMan.GetActivity(); activity) {
			if (activity->GetPresetName() == "None") {
				// If we're in the editors or in online multiplayer then return to main menu instead of scenario menu.
				m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeIn);
			} else {
				if (activity->IsOver() || g_ActivityMan.SkipPauseMenuWhenPausingActivity()) {
					m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::ScenarioFadeIn);
				} else {
					m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::PauseMenu);
				}
			}
		} else {
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeIn);
		}
	}
}

bool MenuMan::Update() {
	m_TitleScreen->Update();
	SetActiveMenu();

	bool quitResult = false;

	switch (m_ActiveMenu) {
		case ActiveMenu::MainMenuActive:
			quitResult = UpdateMainMenu();
			break;
		case ActiveMenu::ScenarioMenuActive:
			UpdateScenarioMenu();
			break;
		case ActiveMenu::MetaGameMenuActive:
			quitResult = UpdateMetaGameMenu();
			break;
		case ActiveMenu::PauseMenuActive:
			UpdatePauseMenu();
			break;
		default:
			break;
	}
	if (quitResult) {
		m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeOutQuit);
	} else if (m_TitleScreen->GetTitleTransitionState() != TitleScreen::TitleTransition::ScrollingFadeOutQuit) {
		m_GUIInput->SetKeyJoyMouseCursor(true);
	}
	if (m_TitleScreen->GetTitleTransitionState() == TitleScreen::TitleTransition::TransitionEndQuit) {
		System::SetQuit();
	} else if (m_TitleScreen->GetTitleTransitionState() == TitleScreen::TitleTransition::TransitionEnd) {
		m_TitleScreen->SetTitlePendingTransition();
		return true;
	}
	return false;
}

bool MenuMan::UpdateMainMenu() const {
	switch (m_MainMenu->Update()) {
		case MainMenuGUI::MainMenuUpdateResult::MetaGameStarted:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::MainMenuToMetaGame);
			break;
		case MainMenuGUI::MainMenuUpdateResult::ScenarioStarted:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::MainMenuToScenario);
			break;
		case MainMenuGUI::MainMenuUpdateResult::EnterCreditsScreen:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::MainMenuToCredits);
			break;
		case MainMenuGUI::MainMenuUpdateResult::BackToMainFromCredits:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::CreditsToMainMenu);
			break;
		case MainMenuGUI::MainMenuUpdateResult::ActivityStarted:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::ScrollingFadeOut);
			g_ActivityMan.SetRestartActivity();
			break;
		case MainMenuGUI::MainMenuUpdateResult::ActivityResumed:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::TransitionEnd);
			g_ActivityMan.SetResumeActivity();
			break;
		case MainMenuGUI::MainMenuUpdateResult::Quit:
			return true;
		default:
			break;
	}
	return false;
}

void MenuMan::UpdateScenarioMenu() const {
	switch (m_ScenarioMenu->Update()) {
		case ScenarioGUI::ScenarioMenuUpdateResult::BackToMain:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::PlanetToMainMenu);
			break;
		case ScenarioGUI::ScenarioMenuUpdateResult::ActivityResumed:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::TransitionEnd);
			g_ActivityMan.SetResumeActivity();
			break;
		case ScenarioGUI::ScenarioMenuUpdateResult::ActivityStarted:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::FadeOut);
			if (g_MetaMan.GameInProgress()) {
				g_MetaMan.EndGame();
			}
			g_ActivityMan.SetRestartActivity();
			break;
		default:
			break;
	}
	m_TitleScreen->SetPlanetViewTransform(m_ScenarioMenu->GetPlanetViewOffset(), m_ScenarioMenu->GetPlanetViewZoom());
}

bool MenuMan::UpdateMetaGameMenu() const {
	g_MetaMan.GetGUI()->SetStationOrbitPos(m_TitleScreen->GetStationPos());
	g_MetaMan.Update();

	if (g_MetaMan.GetGUI()->BackToMain()) {
		m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::PlanetToMainMenu);
	} else if (g_MetaMan.GetGUI()->ActivityRestarted()) {
		m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::FadeOut);
		g_ActivityMan.SetRestartActivity();
	} else if (g_MetaMan.GetGUI()->ActivityResumed()) {
		m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::TransitionEnd);
		g_ActivityMan.SetResumeActivity();
	}

	return g_MetaMan.GetGUI()->QuitProgram();
}

void MenuMan::UpdatePauseMenu() const {
	switch (m_PauseMenu->Update()) {
		case PauseMenuGUI::PauseMenuUpdateResult::ActivityResumed:
			m_TitleScreen->SetTitleTransitionState(TitleScreen::TitleTransition::TransitionEnd);
			g_ActivityMan.SetResumeActivity(true);
			break;
		case PauseMenuGUI::PauseMenuUpdateResult::BackToMain:
			m_TitleScreen->SetTitleTransitionState(g_MetaMan.GameInProgress() ? TitleScreen::TitleTransition::MetaGameFadeIn : TitleScreen::TitleTransition::ScenarioFadeIn);
			break;
		default:
			break;
	}
}

void MenuMan::OpenNetPauseOverlay() {
	if (m_NetPauseOverlayOpen || !m_PauseMenu || !m_GUIInput) {
		return;
	}
	m_PauseMenu->ConfigureNetOverlay(true);
	m_ActiveMenu = ActiveMenu::PauseMenuActive;
	m_IsInMenuScreen = true;
	m_NetPauseOverlayOpen = true;
	m_GUIInput->SetKeyJoyMouseCursor(true);
	m_PauseMenu->EnableOrDisablePauseMenuFeatures();
}

void MenuMan::UpdateNetPauseOverlay() {
	if (!m_NetPauseOverlayOpen || !m_PauseMenu) {
		return;
	}
	const PauseMenuGUI::PauseMenuUpdateResult result = m_PauseMenu->Update();
	if (result == PauseMenuGUI::PauseMenuUpdateResult::ActivityResumed || result == PauseMenuGUI::PauseMenuUpdateResult::BackToMain) {
		CloseNetPauseOverlay();
	}
}

void MenuMan::DrawNetPauseOverlay() {
	if (!m_NetPauseOverlayOpen || !m_PauseMenu) {
		return;
	}
	ClearHighResMenuFrame();
	m_PauseMenu->Draw();
}

void MenuMan::SetNetPauseOverlayBackInputSuppressed(bool suppressed) {
	if (m_NetPauseOverlayOpen && m_PauseMenu) {
		m_PauseMenu->SetSuppressBackInput(suppressed);
	}
}

void MenuMan::CloseNetPauseOverlay() {
	if (!m_NetPauseOverlayOpen) {
		return;
	}
	m_NetPauseOverlayOpen = false;
	m_ActiveMenu = ActiveMenu::MenusDisabled;
	m_IsInMenuScreen = false;
	if (m_PauseMenu) {
		m_PauseMenu->ConfigureNetOverlay(false);
	}
}

void MenuMan::ClearHighResMenuFrame() const {
	if (!m_HighResMenuBitmap) {
		return;
	}

	clear_to_color(m_HighResMenuBitmap, 0);
}

void MenuMan::Draw() const {
	// The 32bpp backbuffer is already cleared by WindowMan::ClearBackbuffer() at the start of every menu frame (Main.cpp), so no duplicate clear here.

	// Early return when changing resolution so screen remains black while everything is being recreated instead of being stuck showing a badly aligned title screen.
	if (g_WindowMan.ResolutionChanged()) {
		return;
	}

	switch (m_ActiveMenu) {
		case ActiveMenu::MainMenuActive:
			m_TitleScreen->Draw();
			ClearHighResMenuFrame();
			m_MainMenu->Draw();
			break;
		case ActiveMenu::ScenarioMenuActive:
			m_TitleScreen->Draw();
			ClearHighResMenuFrame();
			m_ScenarioMenu->Draw();
			break;
		case ActiveMenu::MetaGameMenuActive:
			m_TitleScreen->Draw();
			g_MetaMan.Draw(g_FrameMan.GetBackBuffer32());
			break;
		case ActiveMenu::PauseMenuActive:
			ClearHighResMenuFrame();
			m_PauseMenu->Draw();
			break;
		default:
			m_TitleScreen->Draw();
			break;
	}

	if (m_ActiveMenu != ActiveMenu::MenusDisabled && g_UInputMan.GetJoystickCount() > 0) {
		int device = g_UInputMan.GetLastDeviceWhichControlledGUICursor();

		// Draw the active joystick's sprite next to the mouse.
		if (device >= InputDevice::DEVICE_GAMEPAD_1) {
			int mouseX = 0;
			int mouseY = 0;
			m_GUIInput->GetMousePosition(&mouseX, &mouseY);
			BITMAP* deviceIcon = g_UInputMan.GetDeviceIcon(device)->GetBitmaps32()[0];
			if (deviceIcon) {
				draw_sprite(g_FrameMan.GetBackBuffer32(), deviceIcon, mouseX + (deviceIcon->w / 2), mouseY - (deviceIcon->h / 5));
			}
		}
		// Show which joysticks are detected by the game (local slots only, max 4).
		for (int playerIndex = Players::PlayerOne; playerIndex < c_MaxLocalPlayerCount; playerIndex++) {
			if (g_UInputMan.JoystickActive(playerIndex)) {
				int matchedDevice = InputDevice::DEVICE_GAMEPAD_1 + playerIndex;
				if (matchedDevice != device) {
					BITMAP* deviceIcon = g_UInputMan.GetDeviceIcon(matchedDevice)->GetBitmaps32()[0];
					if (deviceIcon) {
						draw_sprite(g_FrameMan.GetBackBuffer32(), deviceIcon, g_WindowMan.GetResX() - 30 * g_UInputMan.GetJoystickCount() + 30 * playerIndex, g_WindowMan.GetResY() - 25);
					}
				}
			}
		}
	}
}
