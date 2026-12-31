#include "MultiplayerMenuGUI.h"

#include "SettingsMan.h"
#include "WindowMan.h"
#include "FrameMan.h"
#include "PresetMan.h"
#include "Activity.h"
#include "Scene.h"
#include "Entity.h"
#include "TouchUI.h"
#include "PlayerColorTable.h"
#include "NetCrypto.h"

#include "allegro.h"
#include "GUI.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUIControlManager.h"
#include "GUIControl.h"
#include "GUICollectionBox.h"
#include "GUIButton.h"
#include "GUILabel.h"
#include "GUIListBox.h"
#include "GUITextBox.h"
#include "GUIComboBox.h"
#include "GUIEvent.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <list>
#include <string>

using namespace RTE;

namespace {

	template <typename T>
	T* FindControl(GUIControlManager* manager, const std::string& name) {
		if (!manager) {
			return nullptr;
		}
		return dynamic_cast<T*>(manager->GetControl(name));
	}

	std::string TrimAscii(const std::string& input) {
		size_t begin = 0;
		while (begin < input.size() && (input[begin] == ' ' || input[begin] == '\t')) {
			++begin;
		}
		size_t end = input.size();
		while (end > begin && (input[end - 1] == ' ' || input[end - 1] == '\t')) {
			--end;
		}
		return input.substr(begin, end - begin);
	}

	bool IsSafeDisplayText(const std::string& input, size_t maxBytes) {
		if (input.empty() || input.size() > maxBytes) {
			return false;
		}
		for (const char character: input) {
			const unsigned char byte = static_cast<unsigned char>(character);
			if (byte < 0x20 || byte == 0x7F) {
				return false;
			}
		}
		return true;
	}

	bool ParseBoundedInt(const std::string& text, int minValue, int maxValue, int& outValue) {
		const std::string trimmed = TrimAscii(text);
		if (trimmed.empty() || trimmed.size() > 6) {
			return false;
		}
		for (const char character: trimmed) {
			if (character < '0' || character > '9') {
				return false;
			}
		}
		try {
			const int value = std::stoi(trimmed);
			if (value < minValue || value > maxValue) {
				return false;
			}
			outValue = value;
			return true;
		} catch (...) {
			return false;
		}
	}

	uint64_t NowUiMs() {
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	std::string FlattenForLabel(const std::string& input, size_t maxChars) {
		std::string out;
		for (const char character: input) {
			if (out.size() >= maxChars) {
				out += "...";
				break;
			}
			if (character == '\n' || character == '\r') {
				if (!out.empty() && out.back() != ' ') {
					out += " | ";
				}
			} else {
				out.push_back(character);
			}
		}
		return out;
	}

} // namespace

MultiplayerMenuGUI::MultiplayerMenuGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	Clear();
	Create(guiScreen, guiInput);
}

MultiplayerMenuGUI::~MultiplayerMenuGUI() = default;

void MultiplayerMenuGUI::Clear() {
	m_GUIControlManager = nullptr;
	m_Screen = Screen::Browser;
	m_BrowserBox = nullptr;
	m_BrowserTitle = nullptr;
	m_BrowserStatusLabel = nullptr;
	m_LobbyListBox = nullptr;
	m_AddressTextBox = nullptr;
	m_BrowserPasswordLabel = nullptr;
	m_BrowserPasswordTextBox = nullptr;
	m_ButtonJoin = nullptr;
	m_ButtonRefresh = nullptr;
	m_ButtonAddFavorite = nullptr;
	m_FavoritesListBox = nullptr;
	m_ButtonJoinFavorite = nullptr;
	m_ButtonRemoveFavorite = nullptr;
	m_ButtonHostRoom = nullptr;
	m_ButtonBrowserBack = nullptr;
	m_HostSetupBox = nullptr;
	m_HostSetupTitle = nullptr;
	m_HostNameLabel = nullptr;
	m_HostNameTextBox = nullptr;
	m_HostPortLabel = nullptr;
	m_HostPortTextBox = nullptr;
	m_PasswordLabel = nullptr;
	m_HostPasswordTextBox = nullptr;
	m_RequireEncryptionLabel = nullptr;
	m_ButtonRequireEncryption = nullptr;
	m_EnableUPnPLabel = nullptr;
	m_ButtonEnableUPnP = nullptr;
	m_MaxPlayersLabel = nullptr;
	m_MaxPlayersTextBox = nullptr;
	m_AllowModSyncLabel = nullptr;
	m_ButtonAllowModSync = nullptr;
	m_HostSetupStatusLabel = nullptr;
	m_ButtonStartHost = nullptr;
	m_ButtonHostSetupBack = nullptr;
	m_RoomBox = nullptr;
	m_RoomTitle = nullptr;
	m_RoomInfoLabel = nullptr;
	m_RosterListBox = nullptr;
	m_ColorSwatchBox = nullptr;
	m_SlotInfoLabel = nullptr;
	m_ButtonTeamPrev = nullptr;
	m_ButtonTeamNext = nullptr;
	m_ButtonColorPrev = nullptr;
	m_ButtonColorNext = nullptr;
	m_ButtonReadyToggle = nullptr;
	m_ButtonSpectatorToggle = nullptr;
	m_ButtonAIToggle = nullptr;
	m_ActivityListBox = nullptr;
	m_ChatLogListBox = nullptr;
	m_ChatScopeCombo = nullptr;
	m_ChatInputTextBox = nullptr;
	m_ButtonSendChat = nullptr;
	m_ButtonStartMatch = nullptr;
	m_ButtonLeaveRoom = nullptr;
	m_RoomStatusLabel = nullptr;
	m_ModSyncBox = nullptr;
	m_ModSyncTitle = nullptr;
	m_ModSyncInfoLabel = nullptr;
	m_ModSyncListBox = nullptr;
	m_ButtonModSyncAccept = nullptr;
	m_ButtonModSyncDecline = nullptr;
	m_ButtonModSyncOverwrite = nullptr;
	m_ActivityChoices.clear();
	m_BrowserControls.clear();
	m_HostSetupControls.clear();
	m_RoomControls.clear();
	m_ModSyncControls.clear();
	m_ModSyncAllowOverwrite = false;
	m_ModSyncControlsVisible = false;
	m_WasOfferPending = false;
	m_HostAllowModSync = false;
	m_HostRequireEncryption = false;
	m_LastModSyncSession = 0;
	m_ModSyncSignature.clear();
	m_TransientStatus.clear();
	m_TransientStatusExpiryMs = 0;
	m_SelectedSlot = 0;
	m_Snapshot = LobbySnapshot();
	m_LastSnapshotRevision = 0;
	m_LastSnapshotState = 0;
	m_LastFailure = LobbyFailureReason::None;
	m_LastErrorDetail.clear();
	m_LastChatRevision = 0;
	m_DiscoveredSignature.clear();
	m_FavoritesSignature.clear();
	m_RosterSignature.clear();
	m_ActivitySignature.clear();
	m_RefreshLobbyNeeded = true;
	m_RefreshBrowserNeeded = true;
	m_ForceRoomRefresh = true;
}

void MultiplayerMenuGUI::Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager for MultiplayerMenuGUI");
	m_GUIControlManager->Load("Base.rte/GUIs/MultiplayerMenuGUI.ini");

	GUICollectionBox* rootBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "root");
	if (rootBox) {
		const int rootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();
		rootBox->SetPositionAbs(0, 0);
		rootBox->Resize(rootBoxMaxWidth, g_WindowMan.GetResY());
	}

	auto addTo = [](std::vector<GUIControl*>& list, GUIControl* control) {
		if (control) {
			list.push_back(control);
		}
	};

	// Browser.
	m_BrowserBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "BrowserBox");
	m_BrowserTitle = FindControl<GUILabel>(m_GUIControlManager.get(), "BrowserTitle");
	m_BrowserStatusLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "BrowserStatusLabel");
	m_LobbyListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "LobbyListBox");
	m_AddressTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "AddressTextBox");
	m_BrowserPasswordLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "BrowserPasswordLabel");
	m_BrowserPasswordTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "BrowserPasswordTextBox");
	m_ButtonJoin = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonJoin");
	m_ButtonRefresh = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonRefresh");
	m_ButtonAddFavorite = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonAddFavorite");
	m_FavoritesListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "FavoritesListBox");
	m_ButtonJoinFavorite = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonJoinFavorite");
	m_ButtonRemoveFavorite = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonRemoveFavorite");
	m_ButtonHostRoom = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonHostRoom");
	m_ButtonBrowserBack = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonBrowserBack");
	addTo(m_BrowserControls, m_BrowserBox);
	addTo(m_BrowserControls, m_BrowserTitle);
	addTo(m_BrowserControls, m_BrowserStatusLabel);
	addTo(m_BrowserControls, m_LobbyListBox);
	addTo(m_BrowserControls, m_AddressTextBox);
	addTo(m_BrowserControls, m_BrowserPasswordLabel);
	addTo(m_BrowserControls, m_BrowserPasswordTextBox);
	addTo(m_BrowserControls, m_ButtonJoin);
	addTo(m_BrowserControls, m_ButtonRefresh);
	addTo(m_BrowserControls, m_ButtonAddFavorite);
	addTo(m_BrowserControls, m_FavoritesListBox);
	addTo(m_BrowserControls, m_ButtonJoinFavorite);
	addTo(m_BrowserControls, m_ButtonRemoveFavorite);
	addTo(m_BrowserControls, m_ButtonHostRoom);
	addTo(m_BrowserControls, m_ButtonBrowserBack);

	// Host setup.
	m_HostSetupBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "HostSetupBox");
	m_HostSetupTitle = FindControl<GUILabel>(m_GUIControlManager.get(), "HostSetupTitle");
	m_HostNameLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "HostNameLabel");
	m_HostNameTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "HostNameTextBox");
	m_HostPortLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "HostPortLabel");
	m_HostPortTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "HostPortTextBox");
	m_PasswordLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "PasswordLabel");
	m_HostPasswordTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "HostPasswordTextBox");
	m_RequireEncryptionLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "RequireEncryptionLabel");
	m_ButtonRequireEncryption = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonRequireEncryption");
	m_EnableUPnPLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "EnableUPnPLabel");
	m_ButtonEnableUPnP = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonEnableUPnP");
	m_MaxPlayersLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "MaxPlayersLabel");
	m_MaxPlayersTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "MaxPlayersTextBox");
	m_AllowModSyncLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "AllowModSyncLabel");
	m_ButtonAllowModSync = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonAllowModSync");
	m_HostSetupStatusLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "HostSetupStatusLabel");
	m_ButtonStartHost = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonStartHost");
	m_ButtonHostSetupBack = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonHostSetupBack");
	addTo(m_HostSetupControls, m_HostSetupBox);
	addTo(m_HostSetupControls, m_HostSetupTitle);
	addTo(m_HostSetupControls, m_HostNameLabel);
	addTo(m_HostSetupControls, m_HostNameTextBox);
	addTo(m_HostSetupControls, m_HostPortLabel);
	addTo(m_HostSetupControls, m_HostPortTextBox);
	addTo(m_HostSetupControls, m_PasswordLabel);
	addTo(m_HostSetupControls, m_HostPasswordTextBox);
	addTo(m_HostSetupControls, m_RequireEncryptionLabel);
	addTo(m_HostSetupControls, m_ButtonRequireEncryption);
	addTo(m_HostSetupControls, m_EnableUPnPLabel);
	addTo(m_HostSetupControls, m_ButtonEnableUPnP);
	addTo(m_HostSetupControls, m_MaxPlayersLabel);
	addTo(m_HostSetupControls, m_MaxPlayersTextBox);
	addTo(m_HostSetupControls, m_AllowModSyncLabel);
	addTo(m_HostSetupControls, m_ButtonAllowModSync);
	addTo(m_HostSetupControls, m_HostSetupStatusLabel);
	addTo(m_HostSetupControls, m_ButtonStartHost);
	addTo(m_HostSetupControls, m_ButtonHostSetupBack);

	// Room.
	m_RoomBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "RoomBox");
	m_RoomTitle = FindControl<GUILabel>(m_GUIControlManager.get(), "RoomTitle");
	m_RoomInfoLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "RoomInfoLabel");
	m_RosterListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "RosterListBox");
	m_ColorSwatchBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "ColorSwatchBox");
	m_SlotInfoLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "SlotInfoLabel");
	m_ButtonTeamPrev = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonTeamPrev");
	m_ButtonTeamNext = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonTeamNext");
	m_ButtonColorPrev = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonColorPrev");
	m_ButtonColorNext = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonColorNext");
	m_ButtonReadyToggle = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonReadyToggle");
	m_ButtonSpectatorToggle = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonSpectatorToggle");
	m_ButtonAIToggle = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonAIToggle");
	m_ActivityListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "ActivityListBox");
	m_ChatLogListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "ChatLogListBox");
	m_ChatScopeCombo = FindControl<GUIComboBox>(m_GUIControlManager.get(), "ChatScopeCombo");
	m_ChatInputTextBox = FindControl<GUITextBox>(m_GUIControlManager.get(), "ChatInputTextBox");
	m_ButtonSendChat = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonSendChat");
	m_ButtonStartMatch = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonStartMatch");
	m_ButtonLeaveRoom = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonLeaveRoom");
	m_RoomStatusLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "RoomStatusLabel");
	addTo(m_RoomControls, m_RoomBox);
	addTo(m_RoomControls, m_RoomTitle);
	addTo(m_RoomControls, m_RoomInfoLabel);
	addTo(m_RoomControls, m_RosterListBox);
	addTo(m_RoomControls, m_ColorSwatchBox);
	addTo(m_RoomControls, m_SlotInfoLabel);
	addTo(m_RoomControls, m_ButtonTeamPrev);
	addTo(m_RoomControls, m_ButtonTeamNext);
	addTo(m_RoomControls, m_ButtonColorPrev);
	addTo(m_RoomControls, m_ButtonColorNext);
	addTo(m_RoomControls, m_ButtonReadyToggle);
	addTo(m_RoomControls, m_ButtonSpectatorToggle);
	addTo(m_RoomControls, m_ButtonAIToggle);
	addTo(m_RoomControls, m_ActivityListBox);
	addTo(m_RoomControls, m_ChatLogListBox);
	addTo(m_RoomControls, m_ChatScopeCombo);
	addTo(m_RoomControls, m_ChatInputTextBox);
	addTo(m_RoomControls, m_ButtonSendChat);
	addTo(m_RoomControls, m_ButtonStartMatch);
	addTo(m_RoomControls, m_ButtonLeaveRoom);
	addTo(m_RoomControls, m_RoomStatusLabel);

	// Phase 8 mod-sync prompt/progress overlay.
	m_ModSyncBox = FindControl<GUICollectionBox>(m_GUIControlManager.get(), "ModSyncBox");
	m_ModSyncTitle = FindControl<GUILabel>(m_GUIControlManager.get(), "ModSyncTitle");
	m_ModSyncInfoLabel = FindControl<GUILabel>(m_GUIControlManager.get(), "ModSyncInfoLabel");
	m_ModSyncListBox = FindControl<GUIListBox>(m_GUIControlManager.get(), "ModSyncListBox");
	m_ButtonModSyncAccept = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonModSyncAccept");
	m_ButtonModSyncDecline = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonModSyncDecline");
	m_ButtonModSyncOverwrite = FindControl<GUIButton>(m_GUIControlManager.get(), "ButtonModSyncOverwrite");
	addTo(m_ModSyncControls, m_ModSyncBox);
	addTo(m_ModSyncControls, m_ModSyncTitle);
	addTo(m_ModSyncControls, m_ModSyncInfoLabel);
	addTo(m_ModSyncControls, m_ModSyncListBox);
	addTo(m_ModSyncControls, m_ButtonModSyncAccept);
	addTo(m_ModSyncControls, m_ButtonModSyncDecline);
	addTo(m_ModSyncControls, m_ButtonModSyncOverwrite);

	// Text field constraints (soft keyboard invocation is built into GUITextPanel focus handling).
	if (m_AddressTextBox) {
		m_AddressTextBox->SetMaxTextLength(64);
	}
	if (m_BrowserPasswordTextBox) {
		m_BrowserPasswordTextBox->SetMaxTextLength(64);
		m_BrowserPasswordTextBox->SetPasswordMask(true);
	}
	if (m_HostPasswordTextBox) {
		m_HostPasswordTextBox->SetMaxTextLength(64);
		m_HostPasswordTextBox->SetPasswordMask(true);
	}
	if (m_HostNameTextBox) {
		m_HostNameTextBox->SetMaxTextLength(24);
		m_HostNameTextBox->SetText(g_SettingsMan.GetPlayerNetworkName());
	}
	if (m_HostPortTextBox) {
		m_HostPortTextBox->SetMaxTextLength(5);
		m_HostPortTextBox->SetNumericOnly(true);
		m_HostPortTextBox->SetMaxNumericValue(65535);
		m_HostPortTextBox->SetText(std::to_string(g_SettingsMan.GetMultiplayerPort()));
	}
	if (m_MaxPlayersTextBox) {
		m_MaxPlayersTextBox->SetMaxTextLength(2);
		m_MaxPlayersTextBox->SetNumericOnly(true);
		m_MaxPlayersTextBox->SetMaxNumericValue(16);
		m_MaxPlayersTextBox->SetText("16");
	}
	if (m_ChatInputTextBox) {
		m_ChatInputTextBox->SetMaxTextLength(240);
	}
	if (m_ChatScopeCombo) {
		m_ChatScopeCombo->SetDropDownStyle(GUIComboBox::DropDownList);
		m_ChatScopeCombo->AddItem("All");
		m_ChatScopeCombo->AddItem("Team");
		m_ChatScopeCombo->SetSelectedIndex(0);
	}

	RefreshActivityChoices();
	ApplyLayout();

	// Restore the Room screen if a lobby survived a menu reinitialization (resolution/UI scale change).
	const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
	if (snapshot.State == LobbyState::Hosting || snapshot.State == LobbyState::Joining || snapshot.State == LobbyState::InLobby || snapshot.State == LobbyState::Starting || snapshot.State == LobbyState::InMatch) {
		SetScreen(Screen::Room);
	} else {
		SetScreen(Screen::Browser);
	}
	RefreshSnapshot();
}

void MultiplayerMenuGUI::ApplyLayout() {
	auto place = [](GUIControl* control, int x, int y, int width, int height) {
		if (control) {
			control->Move(x, y);
			control->Resize(width, height);
		}
	};
	const int x0 = UI::X(24.0F);
	const int wFull = UI::S(912.0F);

	// Background boxes.
	place(m_BrowserBox, UI::X(20.0F), UI::Y(18.0F), UI::S(920.0F), UI::S(564.0F));
	place(m_HostSetupBox, UI::X(20.0F), UI::Y(18.0F), UI::S(920.0F), UI::S(564.0F));
	place(m_RoomBox, UI::X(20.0F), UI::Y(18.0F), UI::S(920.0F), UI::S(564.0F));

	// Browser layout.
	place(m_BrowserTitle, x0, UI::Y(26.0F), wFull, UI::S(34.0F));
	place(m_BrowserStatusLabel, x0, UI::Y(62.0F), wFull, UI::S(28.0F));
	place(m_LobbyListBox, x0, UI::Y(94.0F), UI::S(560.0F), UI::S(220.0F));
	place(m_ButtonRefresh, UI::X(610.0F), UI::Y(94.0F), UI::S(300.0F), UI::S(46.0F));
	place(m_ButtonHostRoom, UI::X(610.0F), UI::Y(146.0F), UI::S(300.0F), UI::S(46.0F));
	place(m_BrowserPasswordLabel, UI::X(280.0F), UI::Y(316.0F), UI::S(240.0F), UI::S(24.0F));
	place(m_AddressTextBox, x0, UI::Y(342.0F), UI::S(246.0F), UI::S(46.0F));
	place(m_BrowserPasswordTextBox, UI::X(258.0F), UI::Y(342.0F), UI::S(200.0F), UI::S(46.0F));
	place(m_ButtonJoin, UI::X(470.0F), UI::Y(342.0F), UI::S(120.0F), UI::S(46.0F));
	place(m_ButtonAddFavorite, UI::X(600.0F), UI::Y(342.0F), UI::S(142.0F), UI::S(46.0F));
	place(m_FavoritesListBox, x0, UI::Y(400.0F), UI::S(560.0F), UI::S(118.0F));
	place(m_ButtonJoinFavorite, UI::X(610.0F), UI::Y(400.0F), UI::S(300.0F), UI::S(46.0F));
	place(m_ButtonRemoveFavorite, UI::X(610.0F), UI::Y(452.0F), UI::S(300.0F), UI::S(46.0F));
	place(m_ButtonBrowserBack, UI::X(610.0F), UI::Y(504.0F), UI::S(300.0F), UI::S(46.0F));

	// Host setup layout.
	place(m_HostSetupTitle, x0, UI::Y(30.0F), wFull, UI::S(38.0F));
	place(m_HostNameLabel, UI::X(120.0F), UI::Y(82.0F), UI::S(260.0F), UI::S(42.0F));
	place(m_HostNameTextBox, UI::X(400.0F), UI::Y(82.0F), UI::S(420.0F), UI::S(42.0F));
	place(m_HostPortLabel, UI::X(120.0F), UI::Y(132.0F), UI::S(260.0F), UI::S(42.0F));
	place(m_HostPortTextBox, UI::X(400.0F), UI::Y(132.0F), UI::S(200.0F), UI::S(42.0F));
	place(m_PasswordLabel, UI::X(120.0F), UI::Y(182.0F), UI::S(260.0F), UI::S(42.0F));
	place(m_HostPasswordTextBox, UI::X(400.0F), UI::Y(182.0F), UI::S(420.0F), UI::S(42.0F));
	place(m_RequireEncryptionLabel, UI::X(120.0F), UI::Y(230.0F), UI::S(360.0F), UI::S(24.0F));
	place(m_ButtonRequireEncryption, UI::X(120.0F), UI::Y(256.0F), UI::S(360.0F), UI::S(44.0F));
	place(m_EnableUPnPLabel, UI::X(520.0F), UI::Y(230.0F), UI::S(360.0F), UI::S(24.0F));
	place(m_ButtonEnableUPnP, UI::X(520.0F), UI::Y(256.0F), UI::S(360.0F), UI::S(44.0F));
	place(m_MaxPlayersLabel, UI::X(120.0F), UI::Y(310.0F), UI::S(260.0F), UI::S(42.0F));
	place(m_MaxPlayersTextBox, UI::X(400.0F), UI::Y(310.0F), UI::S(120.0F), UI::S(42.0F));
	place(m_AllowModSyncLabel, UI::X(120.0F), UI::Y(360.0F), UI::S(700.0F), UI::S(24.0F));
	place(m_ButtonAllowModSync, UI::X(120.0F), UI::Y(386.0F), UI::S(360.0F), UI::S(44.0F));
	place(m_HostSetupStatusLabel, x0, UI::Y(520.0F), wFull, UI::S(28.0F));
	place(m_ButtonStartHost, UI::X(460.0F), UI::Y(404.0F), UI::S(210.0F), UI::S(56.0F));
	place(m_ButtonHostSetupBack, UI::X(690.0F), UI::Y(404.0F), UI::S(210.0F), UI::S(56.0F));

	// Room layout.
	place(m_RoomTitle, x0, UI::Y(22.0F), UI::S(560.0F), UI::S(30.0F));
	place(m_RoomInfoLabel, x0, UI::Y(52.0F), wFull, UI::S(28.0F));
	place(m_RosterListBox, x0, UI::Y(84.0F), UI::S(530.0F), UI::S(236.0F));
	place(m_ColorSwatchBox, x0, UI::Y(326.0F), UI::S(34.0F), UI::S(34.0F));
	place(m_SlotInfoLabel, UI::X(64.0F), UI::Y(326.0F), UI::S(490.0F), UI::S(30.0F));
	place(m_ButtonTeamPrev, UI::X(24.0F), UI::Y(360.0F), UI::S(126.0F), UI::S(40.0F));
	place(m_ButtonTeamNext, UI::X(154.0F), UI::Y(360.0F), UI::S(126.0F), UI::S(40.0F));
	place(m_ButtonColorPrev, UI::X(284.0F), UI::Y(360.0F), UI::S(126.0F), UI::S(40.0F));
	place(m_ButtonColorNext, UI::X(414.0F), UI::Y(360.0F), UI::S(126.0F), UI::S(40.0F));
	place(m_ButtonReadyToggle, UI::X(24.0F), UI::Y(406.0F), UI::S(170.0F), UI::S(40.0F));
	place(m_ButtonSpectatorToggle, UI::X(200.0F), UI::Y(406.0F), UI::S(170.0F), UI::S(40.0F));
	place(m_ButtonAIToggle, UI::X(376.0F), UI::Y(406.0F), UI::S(170.0F), UI::S(40.0F));
	place(m_ActivityListBox, x0, UI::Y(454.0F), UI::S(530.0F), UI::S(88.0F));

	place(m_ChatLogListBox, UI::X(568.0F), UI::Y(84.0F), UI::S(346.0F), UI::S(232.0F));
	place(m_ChatScopeCombo, UI::X(568.0F), UI::Y(322.0F), UI::S(112.0F), UI::S(42.0F));
	place(m_ChatInputTextBox, UI::X(690.0F), UI::Y(322.0F), UI::S(224.0F), UI::S(42.0F));
	place(m_ButtonSendChat, UI::X(568.0F), UI::Y(370.0F), UI::S(346.0F), UI::S(44.0F));

	place(m_ButtonStartMatch, UI::X(24.0F), UI::Y(548.0F), UI::S(280.0F), UI::S(40.0F));
	place(m_ButtonLeaveRoom, UI::X(628.0F), UI::Y(548.0F), UI::S(280.0F), UI::S(40.0F));
	place(m_RoomStatusLabel, UI::X(316.0F), UI::Y(548.0F), UI::S(300.0F), UI::S(40.0F));

	// Mod-sync overlay layout (touch-sized buttons on the unified 960x600 canvas).
	place(m_ModSyncBox, UI::X(170.0F), UI::Y(110.0F), UI::S(620.0F), UI::S(380.0F));
	place(m_ModSyncTitle, UI::X(190.0F), UI::Y(120.0F), UI::S(580.0F), UI::S(30.0F));
	place(m_ModSyncInfoLabel, UI::X(190.0F), UI::Y(152.0F), UI::S(580.0F), UI::S(92.0F));
	place(m_ModSyncListBox, UI::X(190.0F), UI::Y(248.0F), UI::S(580.0F), UI::S(124.0F));
	place(m_ButtonModSyncOverwrite, UI::X(190.0F), UI::Y(380.0F), UI::S(270.0F), UI::S(44.0F));
	place(m_ButtonModSyncAccept, UI::X(470.0F), UI::Y(380.0F), UI::S(300.0F), UI::S(44.0F));
	place(m_ButtonModSyncDecline, UI::X(350.0F), UI::Y(432.0F), UI::S(260.0F), UI::S(44.0F));

	if (m_RoomStatusLabel) {
		m_RoomStatusLabel->SetText("");
	}
	if (m_BrowserStatusLabel) {
		m_BrowserStatusLabel->SetText("");
	}
}

void MultiplayerMenuGUI::SetScreen(Screen screen) {
	m_Screen = screen;
	for (GUIControl* control: m_BrowserControls) {
		control->SetVisible(screen == Screen::Browser);
	}
	for (GUIControl* control: m_HostSetupControls) {
		control->SetVisible(screen == Screen::HostSetup);
	}
	for (GUIControl* control: m_RoomControls) {
		control->SetVisible(screen == Screen::Room);
	}
	SetModSyncControlsVisible(false);
	m_ModSyncSignature.clear();
	m_ModSyncAllowOverwrite = false;
	m_WasOfferPending = false;
	if (screen == Screen::Room) {
		const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		m_SelectedSlot = snapshot.IsHost ? 0 : (snapshot.LocalSlot < snapshot.TotalSlots ? snapshot.LocalSlot : 0);
	}
	m_ForceRoomRefresh = true;
	m_RefreshBrowserNeeded = true;
}

void MultiplayerMenuGUI::RefreshActivityChoices() {
	m_ActivityChoices.clear();
	std::list<Entity*> presetList;
	g_PresetMan.GetAllOfType(presetList, "Activity");
	for (Entity* presetEntity: presetList) {
		Activity* activity = dynamic_cast<Activity*>(presetEntity);
		if (!activity || !activity->GetNetworkCompatible()) {
			continue;
		}
		const std::string& className = activity->GetClassName();
		if (className == "GAScripted") {
			continue; // Not audited for lockstep until later phases.
		}
		const std::string& sceneName = activity->GetSceneName();
		if (sceneName.empty()) {
			continue;
		}
		const Entity* sceneEntity = g_PresetMan.GetEntityPreset("Scene", sceneName);
		const Scene* sceneConst = dynamic_cast<const Scene*>(sceneEntity);
		if (!sceneConst || !activity->SceneIsCompatible(const_cast<Scene*>(sceneConst))) {
			continue;
		}
		ActivityChoice choice;
		choice.ActivityType = className;
		choice.ActivityName = activity->GetPresetName();
		choice.ScenarioName = sceneName;
		choice.Label = choice.ActivityName + " [" + choice.ScenarioName + "]";
		m_ActivityChoices.push_back(std::move(choice));
	}
	std::stable_sort(m_ActivityChoices.begin(), m_ActivityChoices.end(), [](const ActivityChoice& lhs, const ActivityChoice& rhs) {
		const bool lhsFirst = lhs.ActivityName == "Net Test" || lhs.ActivityType == "NetGameActivity";
		const bool rhsFirst = rhs.ActivityName == "Net Test" || rhs.ActivityType == "NetGameActivity";
		if (lhsFirst != rhsFirst) {
			return lhsFirst;
		}
		return lhs.Label < rhs.Label;
	});
	m_ActivitySignature.clear();
}

void MultiplayerMenuGUI::RefreshSnapshot() {
	m_Snapshot = g_MultiplayerMan.GetLobbySnapshot();
	const uint32_t stateValue = static_cast<uint32_t>(m_Snapshot.State);
	const bool changed = m_RefreshLobbyNeeded || m_Snapshot.Revision != m_LastSnapshotRevision || stateValue != m_LastSnapshotState || m_Snapshot.Failure != m_LastFailure || m_Snapshot.ErrorDetail != m_LastErrorDetail || m_Snapshot.MatchRunning;
	const bool enteredRoomState = m_Snapshot.State == LobbyState::InLobby || m_Snapshot.State == LobbyState::Starting || m_Snapshot.State == LobbyState::InMatch;
	if (changed) {
		const bool stateChanged = stateValue != m_LastSnapshotState;
		m_LastSnapshotRevision = m_Snapshot.Revision;
		m_LastSnapshotState = stateValue;
		m_LastFailure = m_Snapshot.Failure;
		m_LastErrorDetail = m_Snapshot.ErrorDetail;
		m_RefreshLobbyNeeded = false;
		m_ForceRoomRefresh = true;
		if (stateChanged && enteredRoomState) {
			m_SelectedSlot = m_Snapshot.IsHost ? 0 : (m_Snapshot.LocalSlot < m_Snapshot.TotalSlots ? m_Snapshot.LocalSlot : 0);
		}
	}
	if (m_SelectedSlot >= m_Snapshot.TotalSlots) {
		m_SelectedSlot = m_Snapshot.LocalSlot < m_Snapshot.TotalSlots ? m_Snapshot.LocalSlot : 0;
	}
}

void MultiplayerMenuGUI::SetTransientStatus(const std::string& text, uint64_t durationMs) {
	m_TransientStatus = text;
	m_TransientStatusExpiryMs = NowUiMs() + durationMs;
}

bool MultiplayerMenuGUI::HandleInputEvents() {
	if ((m_Screen == Screen::HostSetup || m_Screen == Screen::Room) && m_ActivityChoices.empty()) {
		// Presets are loaded after menus are constructed, so populate the picker lazily.
		RefreshActivityChoices();
		m_ActivitySignature.clear();
	}
	// Single poll owner: RunMenuLoop polls MultiplayerMan unconditionally before MenuMan::Update().
	RefreshSnapshot();
	RefreshStatus();

	if (m_Screen == Screen::Browser) {
		RefreshDiscoveredList(false);
		RefreshFavoritesList(false);
	} else if (m_Screen == Screen::HostSetup) {
		RefreshFavoritesList(false);
	} else if (m_Screen == Screen::Room) {
		RefreshRosterList(false);
		RefreshActivityList(false);
		RefreshChatList(false);
	}
	RefreshModSyncUi(false);

	m_GUIControlManager->Update();

	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command && guiEvent.GetControl() == m_ButtonBrowserBack) {
			return true;
		}
		HandleEvent(guiEvent);
	}
	RefreshSnapshot();
	RefreshStatus();
	RefreshModSyncUi(true);
	return false;
}

void MultiplayerMenuGUI::HandleEvent(GUIEvent& guiEvent) {
	GUIControl* control = guiEvent.GetControl();
	const int message = guiEvent.GetMsg();

	if (guiEvent.GetType() == GUIEvent::Notification) {
		if (control == m_ChatInputTextBox && message == GUITextBox::Enter) {
			SubmitChat();
			return;
		}
		if (control == m_AddressTextBox && message == GUITextBox::Enter && m_AddressTextBox) {
			StartJoinFromAddress(m_AddressTextBox->GetText());
			return;
		}
		if (control == m_RosterListBox && (message == GUIListBox::Select || message == GUIListBox::MouseDown) && m_RosterListBox) {
			if (const GUIListPanel::Item* item = m_RosterListBox->GetSelected()) {
				if (item->m_ExtraIndex >= 0 && item->m_ExtraIndex < Players::MaxPlayerCount) {
					m_SelectedSlot = item->m_ExtraIndex;
					m_ForceRoomRefresh = true;
				}
			}
			return;
		}
		if (control == m_LobbyListBox && (message == GUIListBox::Select || message == GUIListBox::MouseDown) && m_LobbyListBox) {
			if (const GUIListPanel::Item* item = m_LobbyListBox->GetSelected()) {
				SelectHostEntry(item->m_ExtraIndex);
			}
			return;
		}
		if (control == m_FavoritesListBox && (message == GUIListBox::Select || message == GUIListBox::MouseDown) && m_FavoritesListBox) {
			if (const GUIListPanel::Item* item = m_FavoritesListBox->GetSelected()) {
				if (m_AddressTextBox) {
					m_AddressTextBox->SetText(item->m_Name);
				}
			}
			return;
		}
		if (control == m_ActivityListBox && message == GUIListBox::Select && m_ActivityListBox) {
			if (m_Snapshot.IsHost && !m_Snapshot.Started) {
				if (const GUIListPanel::Item* item = m_ActivityListBox->GetSelected()) {
					if (item->m_ExtraIndex >= 0 && item->m_ExtraIndex < static_cast<int>(m_ActivityChoices.size())) {
						const ActivityChoice& choice = m_ActivityChoices[item->m_ExtraIndex];
						if (!g_MultiplayerMan.SetLobbyScenario(choice.ActivityType, choice.ActivityName, choice.ScenarioName)) {
							SetTransientStatus("Unable to change scenario");
						}
						m_ForceRoomRefresh = true;
					}
				}
			}
			return;
		}
	}

	if (guiEvent.GetType() != GUIEvent::Command) {
		return;
	}

	if (control == m_ButtonBrowserBack || control == m_ButtonHostSetupBack) {
		if (m_Screen == Screen::HostSetup) {
			SetScreen(Screen::Browser);
		}
		return;
	}
	if (control == m_ButtonRefresh) {
		m_DiscoveredSignature.clear();
		g_MultiplayerMan.StartDiscovery(g_SettingsMan.GetMultiplayerPort());
		SetTransientStatus("Refreshing LAN hosts...");
		return;
	}
	if (control == m_ButtonHostRoom) {
		if (m_HostNameTextBox) {
			m_HostNameTextBox->SetText(g_SettingsMan.GetPlayerNetworkName());
		}
		if (m_HostPortTextBox) {
			m_HostPortTextBox->SetText(std::to_string(g_SettingsMan.GetMultiplayerPort()));
		}
		if (m_MaxPlayersTextBox) {
			m_MaxPlayersTextBox->SetText("16");
		}
		SetScreen(Screen::HostSetup);
		return;
	}
	if (control == m_ButtonJoin && m_AddressTextBox) {
		StartJoinFromAddress(m_AddressTextBox->GetText());
		return;
	}
	if (control == m_ButtonAddFavorite && m_AddressTextBox) {
		const std::string entry = TrimAscii(m_AddressTextBox->GetText());
		if (g_SettingsMan.AddMultiplayerFavorite(entry)) {
			g_SettingsMan.UpdateSettingsFile();
			m_FavoritesSignature.clear();
			SetTransientStatus("Favorite added: " + entry);
		} else {
			SetTransientStatus("Favorite rejected or duplicate (max 32 favorites)");
		}
		return;
	}
	if (control == m_ButtonJoinFavorite) {
		std::string address;
		if (m_FavoritesListBox && m_FavoritesListBox->GetSelected()) {
			address = m_FavoritesListBox->GetSelected()->m_Name;
		} else if (m_AddressTextBox) {
			address = m_AddressTextBox->GetText();
		}
		StartJoinFromAddress(address);
		return;
	}
	if (control == m_ButtonRemoveFavorite) {
		if (m_FavoritesListBox && m_FavoritesListBox->GetSelected()) {
			const std::string entry = m_FavoritesListBox->GetSelected()->m_Name;
			if (g_SettingsMan.RemoveMultiplayerFavorite(entry)) {
				g_SettingsMan.UpdateSettingsFile();
				m_FavoritesSignature.clear();
			}
		}
		return;
	}
	if (control == m_ButtonAllowModSync) {
		m_HostAllowModSync = !m_HostAllowModSync;
		SetTransientStatus(m_HostAllowModSync ? "Verified mod sync offers enabled (clients still consent)." : "Verified mod sync offers disabled.");
		return;
	}
	if (control == m_ButtonRequireEncryption) {
		m_HostRequireEncryption = !m_HostRequireEncryption;
		SetTransientStatus(m_HostRequireEncryption ? "Host requires encrypted control + UDP authentication." : "Encryption not required (session labeled unencrypted unless a password is set).");
		return;
	}
	if (control == m_ButtonEnableUPnP) {
		g_SettingsMan.SetEnableUPnP(!g_SettingsMan.GetEnableUPnP());
		g_SettingsMan.UpdateSettingsFile();
		SetTransientStatus(g_SettingsMan.GetEnableUPnP() ? "UPnP/NAT-PMP best-effort mapping enabled." : "UPnP/NAT-PMP disabled (forward TCP+UDP 47600 manually).");
		return;
	}
	if (control == m_ButtonStartHost) {
		StartHostFromSetup();
		return;
	}
	if (control == m_ButtonLeaveRoom) {
		if (g_MultiplayerMan.GetModSyncSnapshot().State == ModSyncState::OfferPending) {
			g_MultiplayerMan.DeclineModSync();
		}
		g_MultiplayerMan.LeaveLobby();
		ClearSecretTextBoxes();
		g_MultiplayerMan.StartDiscovery(g_SettingsMan.GetMultiplayerPort());
		m_DiscoveredSignature.clear();
		m_ModSyncSignature.clear();
		SetScreen(Screen::Browser);
		SetTransientStatus("Left lobby.");
		return;
	}
	if (control == m_ButtonModSyncAccept) {
		const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (snapshot.State == ModSyncState::OfferPending) {
			if (!snapshot.PreviewComplete) {
				SetTransientStatus("Loading file list...");
				RefreshModSyncUi(true);
				return;
			}
			bool anyOverwriteNeeded = false;
			for (const ModSyncModuleInfo& module: snapshot.Modules) {
				if (module.OverwriteNeeded) {
					anyOverwriteNeeded = true;
					break;
				}
			}
			if (anyOverwriteNeeded && !m_ModSyncAllowOverwrite) {
				SetTransientStatus("Enable Overwrite to accept modules that replace existing mods.");
			} else if (g_MultiplayerMan.AcceptModSync(m_ModSyncAllowOverwrite)) {
				SetTransientStatus("Mod sync accepted.");
			} else {
				SetTransientStatus("Mod sync accept failed.");
			}
		}
		m_ModSyncSignature.clear();
		RefreshModSyncUi(true);
		return;
	}
	if (control == m_ButtonModSyncDecline) {
		const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (snapshot.State == ModSyncState::OfferPending) {
			g_MultiplayerMan.DeclineModSync();
			SetTransientStatus("Mod sync declined.");
			m_ModSyncSignature.clear();
			RefreshModSyncUi(true);
		} else {
			g_MultiplayerMan.LeaveLobby();
			g_MultiplayerMan.StartDiscovery(g_SettingsMan.GetMultiplayerPort());
			m_DiscoveredSignature.clear();
			m_ModSyncSignature.clear();
			SetScreen(Screen::Browser);
			SetTransientStatus("Closed mod sync.");
		}
		return;
	}
	if (control == m_ButtonModSyncOverwrite) {
		const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
		if (snapshot.State == ModSyncState::OfferPending) {
			m_ModSyncAllowOverwrite = !m_ModSyncAllowOverwrite;
			m_ModSyncSignature.clear();
			RefreshModSyncUi(true);
		}
		return;
	}
	if (control == m_ButtonSendChat) {
		SubmitChat();
		return;
	}
	if (control == m_ButtonStartMatch) {
		if (m_Snapshot.IsHost && !m_Snapshot.Started) {
			if (g_MultiplayerMan.StartMatchFromLobby()) {
				SetTransientStatus("Starting match...");
			} else {
				const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
				SetTransientStatus(DescribeFailure(snapshot).empty() ? "Cannot start match" : DescribeFailure(snapshot));
			}
		}
		return;
	}

	// Phase 10 restart-only fallback: spectator toggle is disabled in the room; surface the visible reason.
	if (control == m_ButtonSpectatorToggle) {
		SetTransientStatus(MultiplayerMan::SpectatorPolicyReasonText());
		return;
	}

	// Room slot editing controls.
	const bool slotButton = control == m_ButtonTeamPrev || control == m_ButtonTeamNext || control == m_ButtonColorPrev || control == m_ButtonColorNext || control == m_ButtonReadyToggle || control == m_ButtonAIToggle;
	if (!slotButton) {
		return;
	}
	if (m_Snapshot.State != LobbyState::InLobby || m_Snapshot.Started) {
		SetTransientStatus("Lobby is not editable");
		return;
	}
	if (m_SelectedSlot >= m_Snapshot.TotalSlots) {
		return;
	}
	const LobbySlotInfo& slot = m_Snapshot.Slots[m_SelectedSlot];
	if (!slot.Active && !m_Snapshot.IsHost) {
		return;
	}
	if (!m_Snapshot.IsHost && m_SelectedSlot != m_Snapshot.LocalSlot) {
		SetTransientStatus("Only your own slot can be changed");
		return;
	}
	if (control == m_ButtonAIToggle) {
		if (!m_Snapshot.IsHost) {
			return;
		}
		if (!g_MultiplayerMan.HostSetLobbySlotIsAI(m_SelectedSlot, true)) {
			SetTransientStatus("Cannot convert host/connected player to AI");
		}
		m_ForceRoomRefresh = true;
		return;
	}
	uint8_t team = slot.Team;
	uint8_t color = slot.ColorIndex;
	bool ready = slot.Ready;
	bool spectator = slot.Spectator;
	if (control == m_ButtonTeamPrev) {
		team = static_cast<uint8_t>((team + 15U) % 16U);
	} else if (control == m_ButtonTeamNext) {
		team = static_cast<uint8_t>((team + 1U) % 16U);
	} else if (control == m_ButtonColorPrev) {
		color = static_cast<uint8_t>((color + 15U) % 16U);
	} else if (control == m_ButtonColorNext) {
		color = static_cast<uint8_t>((color + 1U) % 16U);
	} else if (control == m_ButtonReadyToggle) {
		ready = !ready;
	}
	bool ok = false;
	if (m_Snapshot.IsHost) {
		ok = g_MultiplayerMan.HostUpdateLobbySlot(m_SelectedSlot, team, color, ready, spectator, slot.PlayerName);
	} else {
		ok = g_MultiplayerMan.RequestLobbyUpdate(ready, team, color, spectator, slot.PlayerName);
	}
	if (!ok) {
		const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		const std::string failure = DescribeFailure(snapshot);
		SetTransientStatus(failure.empty() ? (m_Snapshot.IsHost ? "Update rejected (full color palette or started)" : "Request failed") : failure);
	}
	m_ForceRoomRefresh = true;
}

void MultiplayerMenuGUI::SubmitChat() {
	if (!m_ChatInputTextBox) {
		return;
	}
	const std::string text = m_ChatInputTextBox->GetText();
	const int scopeIndex = m_ChatScopeCombo ? m_ChatScopeCombo->GetSelectedIndex() : 0;
	const uint8_t scope = scopeIndex == 1 ? static_cast<uint8_t>(1) : static_cast<uint8_t>(0);
	if (g_MultiplayerMan.SendChat(scope, text)) {
		m_ChatInputTextBox->SetText("");
		m_ForceRoomRefresh = true;
	} else {
		SetTransientStatus("Chat rejected (empty, >240 bytes, invalid UTF-8 or rate limit)");
	}
}

void MultiplayerMenuGUI::StartHostFromSetup() {
	const std::string rawName = m_HostNameTextBox ? TrimAscii(m_HostNameTextBox->GetText()) : std::string();
	std::string normalizedName;
	if (!MultiplayerMan::NormalizeLobbyPlayerName(rawName, normalizedName)) {
		SetTransientStatus("Enter a player name of 1..24 UTF-8 bytes (no invalid/control characters)");
		return;
	}
	int port = 47600;
	if (!m_HostPortTextBox || !ParseBoundedInt(m_HostPortTextBox->GetText(), 1, 65535, port)) {
		SetTransientStatus("Port must be 1..65535");
		return;
	}
	int maxPlayers = 16;
	if (!m_MaxPlayersTextBox || !ParseBoundedInt(m_MaxPlayersTextBox->GetText(), 2, 16, maxPlayers)) {
		SetTransientStatus("Max players must be 2..16");
		return;
	}

	LobbyHostConfig config;
	config.Port = static_cast<uint16_t>(port);
	config.MaxPlayers = static_cast<uint8_t>(maxPlayers);
	config.HostName = normalizedName;
	config.AllowModSync = m_HostAllowModSync;
	// Phase 9: optional password (masked, memory-only) enables challenge-response + AEAD secure mode.
	std::string hostPassword = m_HostPasswordTextBox ? m_HostPasswordTextBox->GetText() : std::string();
	if (hostPassword.size() > NetCrypto::c_MaxPasswordBytes) {
		NetCrypto::WipeString(hostPassword);
		SetTransientStatus("Password must be at most " + std::to_string(NetCrypto::c_MaxPasswordBytes) + " bytes");
		return;
	}
	if (m_HostAllowModSync && (m_HostRequireEncryption || !hostPassword.empty())) {
		NetCrypto::WipeString(hostPassword);
		SetTransientStatus("Mod sync cannot be combined with encryption or a password (secure mode). Disable mod sync or clear the password/require-encryption.");
		return;
	}
	config.Password = hostPassword;
	NetCrypto::WipeString(hostPassword);
	config.RequireEncryption = m_HostRequireEncryption;
	config.ActivityType = "NetGameActivity";
	config.ActivityName = "Net Test";
	config.ScenarioName = "Net Test Arena";
	for (const ActivityChoice& choice: m_ActivityChoices) {
		if (choice.ActivityName == "Net Test" && choice.ScenarioName == "Net Test Arena") {
			config.ActivityType = choice.ActivityType;
			config.ActivityName = choice.ActivityName;
			config.ScenarioName = choice.ScenarioName;
			break;
		}
	}
	if (m_ActivityChoices.size() > 0 && config.ActivityName == "Net Test" && config.ScenarioName == "Net Test Arena") {
		// If the default preset was not listed, fall back to the first compatible choice only when defaults are absent from presets.
		const bool hasDefault = std::any_of(m_ActivityChoices.begin(), m_ActivityChoices.end(), [](const ActivityChoice& choice) { return choice.ActivityName == "Net Test"; });
		if (!hasDefault) {
			config.ActivityType = m_ActivityChoices.front().ActivityType;
			config.ActivityName = m_ActivityChoices.front().ActivityName;
			config.ScenarioName = m_ActivityChoices.front().ScenarioName;
		}
	}

	g_MultiplayerMan.StopDiscovery(); // Stop browser discovery before requesting the host lock.
	const bool started = g_MultiplayerMan.StartHostingLobby(config);
	NetCrypto::WipeString(config.Password);
	ClearSecretTextBoxes();
	if (!started) {
		const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		const std::string failure = DescribeFailure(snapshot);
		SetTransientStatus(failure.empty() ? "Failed to host lobby" : failure);
		return;
	}
	g_SettingsMan.SetPlayerNetworkName(normalizedName);
	g_SettingsMan.SetMultiplayerPort(static_cast<uint16_t>(port));
	g_SettingsMan.UpdateSettingsFile();
	m_SelectedSlot = 0;
	m_ForceRoomRefresh = true;
	SetScreen(Screen::Room);
}

void MultiplayerMenuGUI::StartJoinFromAddress(const std::string& address) {
	const std::string trimmed = TrimAscii(address);
	if (trimmed.empty() || !IsSafeDisplayText(trimmed, 64)) {
		SetTransientStatus("Enter a host address (ip or ip:port)");
		return;
	}
	LobbyJoinConfig config;
	config.Address = trimmed;
	config.DefaultPort = g_SettingsMan.GetMultiplayerPort();
	config.PlayerName = g_SettingsMan.GetPlayerNetworkName();
	std::string joinPassword = m_BrowserPasswordTextBox ? m_BrowserPasswordTextBox->GetText() : std::string();
	if (joinPassword.size() > NetCrypto::c_MaxPasswordBytes) {
		NetCrypto::WipeString(joinPassword);
		SetTransientStatus("Password must be at most " + std::to_string(NetCrypto::c_MaxPasswordBytes) + " bytes");
		return;
	}
	config.Password = joinPassword;
	NetCrypto::WipeString(joinPassword);
	config.ActivityType = "NetGameActivity";
	config.ActivityName = "Net Test";
	config.ScenarioName = "Net Test Arena";
	if (!m_ActivityChoices.empty()) {
		config.ActivityType = m_ActivityChoices.front().ActivityType;
		config.ActivityName = m_ActivityChoices.front().ActivityName;
		config.ScenarioName = m_ActivityChoices.front().ScenarioName;
	}
	config.TimeoutMs = 15000;
	g_MultiplayerMan.StopDiscovery();
	const bool joinStarted = g_MultiplayerMan.StartJoiningLobby(config);
	NetCrypto::WipeString(config.Password);
	ClearSecretTextBoxes();
	if (!joinStarted) {
		const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
		const std::string failure = DescribeFailure(snapshot);
		SetTransientStatus(failure.empty() ? "Failed to join host" : failure);
		return;
	}
	m_ForceRoomRefresh = true;
	SetScreen(Screen::Room);
}

void MultiplayerMenuGUI::ClearSecretTextBoxes() {
	if (m_BrowserPasswordTextBox) {
		m_BrowserPasswordTextBox->WipeText();
	}
	if (m_HostPasswordTextBox) {
		m_HostPasswordTextBox->WipeText();
	}
}

void MultiplayerMenuGUI::SelectHostEntry(int extraIndex) {
	const std::vector<DiscoveredHost> hosts = g_MultiplayerMan.GetDiscoveredHosts();
	if (extraIndex >= 0 && extraIndex < static_cast<int>(hosts.size())) {
		const std::string address = hosts[extraIndex].Address + ":" + std::to_string(hosts[extraIndex].Port);
		if (m_AddressTextBox) {
			m_AddressTextBox->SetText(address);
		}
	}
}

const LobbySlotInfo* MultiplayerMenuGUI::GetSelectedSlotInfo() const {
	if (m_SelectedSlot < Players::MaxPlayerCount) {
		return &m_Snapshot.Slots[m_SelectedSlot];
	}
	return nullptr;
}

std::string MultiplayerMenuGUI::DescribeFailure(const LobbySnapshot& snapshot) const {
	std::string text;
	if (snapshot.Failure != LobbyFailureReason::None) {
		text = MultiplayerMan::LobbyFailureReasonText(snapshot.Failure);
	}
	if (!snapshot.ErrorDetail.empty()) {
		if (!text.empty()) {
			text += " (";
			text += snapshot.ErrorDetail;
			text += ")";
		} else {
			text = snapshot.ErrorDetail;
		}
	}
	return text;
}

void MultiplayerMenuGUI::RefreshStatus() {
	std::string status;
	switch (m_Snapshot.State) {
		case LobbyState::Idle:
			status = "Browse LAN hosts, enter a direct address, or host a lobby.";
			break;
		case LobbyState::Hosting:
		case LobbyState::InLobby:
			status = m_Snapshot.IsHost ? "Hosting lobby" : "In lobby";
			if (!m_Snapshot.IsHost) {
				bool localReady = false;
				if (m_Snapshot.LocalSlot < Players::MaxPlayerCount) {
					localReady = m_Snapshot.Slots[m_Snapshot.LocalSlot].Ready;
				}
				status += localReady ? " (ready)" : " (not ready)";
			}
			status += " - " + std::to_string(m_Snapshot.Revision) + " rev";
			break;
		case LobbyState::Joining:
			status = "Connecting to host...";
			break;
		case LobbyState::Starting:
			status = "Starting match - loading...";
			break;
		case LobbyState::InMatch:
			status = "Match running";
			break;
		case LobbyState::Error:
			status = DescribeFailure(m_Snapshot);
			if (status.empty()) {
				status = "Connection failed";
			}
			break;
	}
	if (!m_Snapshot.ErrorDetail.empty() && m_Snapshot.State != LobbyState::Error && m_LastFailure != LobbyFailureReason::None) {
		status += " | " + DescribeFailure(m_Snapshot);
	}
	if (!m_Snapshot.ModMismatchDetail.empty()) {
		const size_t maxChars = m_Snapshot.State == LobbyState::Error ? 220 : 120;
		const std::string summary = FlattenForLabel(m_Snapshot.ModMismatchDetail, maxChars);
		if (!summary.empty() && status.find(summary) == std::string::npos) {
			status += " | " + summary;
		}
	}
	const ModSyncSnapshot syncSnapshot = g_MultiplayerMan.GetModSyncSnapshot();
	if (syncSnapshot.IsHost && syncSnapshot.State != ModSyncState::Idle && !syncSnapshot.StatusText.empty()) {
		status += " | " + FlattenForLabel(syncSnapshot.StatusText, 80);
	}
	std::string transient;
	if (!m_TransientStatus.empty()) {
		if (NowUiMs() < m_TransientStatusExpiryMs) {
			transient = m_TransientStatus;
		} else {
			m_TransientStatus.clear();
			m_TransientStatusExpiryMs = 0;
		}
	}
	auto combine = [&](const std::string& base) {
		if (transient.empty()) {
			return base;
		}
		if (base.empty()) {
			return transient;
		}
		return base + " | " + transient;
	};
	if (m_BrowserStatusLabel && m_Screen == Screen::Browser) {
		m_BrowserStatusLabel->SetText(combine(status));
	}
	if (m_RoomStatusLabel && m_Screen == Screen::Room) {
		m_RoomStatusLabel->SetText(combine(status));
	}
	if (m_ButtonAllowModSync) {
		m_ButtonAllowModSync->SetText(m_HostAllowModSync ? "Allow mod sync: ON (tap to disable)" : "Allow mod sync: OFF (tap to enable)");
	}
	if (m_ButtonRequireEncryption) {
		m_ButtonRequireEncryption->SetText(m_HostRequireEncryption ? "Require encryption: ON (tap to disable)" : "Require encryption: OFF (tap to enable)");
	}
	if (m_ButtonEnableUPnP) {
		m_ButtonEnableUPnP->SetText(g_SettingsMan.GetEnableUPnP() ? "UPnP/NAT-PMP: ON (tap to disable)" : "UPnP/NAT-PMP: OFF (tap to enable)");
	}
	if (m_HostSetupStatusLabel && m_Screen == Screen::HostSetup) {
		const bool hasPassword = m_HostPasswordTextBox && !m_HostPasswordTextBox->GetText().empty();
		const bool secureMode = m_HostRequireEncryption || hasPassword;
		const std::string secureText = !secureMode
		                                   ? "UNENCRYPTED unless a password is set"
		                                   : (hasPassword ? "ENCRYPTED + PASSWORD (host authenticated by challenge-response)" : "ENCRYPTED only (no password: host is NOT authenticated)");
		const std::string modSyncText = (m_HostAllowModSync && secureMode) ? "OFF (mod sync cannot be combined with secure mode)" : (m_HostAllowModSync ? "ON (verified, client consent required)" : "OFF");
		m_HostSetupStatusLabel->SetText(combine("Host options: activity/scenario are chosen inside the room. Mod sync offers are " + modSyncText + ". Session will be " + secureText + "; port forwarding TCP+UDP 47600 if UPnP is off."));
	}
	if (m_RoomInfoLabel) {
		std::string activity = m_Snapshot.ActivityName;
		if (!m_Snapshot.ScenarioName.empty()) {
			activity += " / " + m_Snapshot.ScenarioName;
		}
		if (activity.empty()) {
			activity = "No activity";
		}
		std::string encryptionStatus;
		if (m_Snapshot.Encrypted) {
			if (m_Snapshot.PasswordAuthenticated) {
				encryptionStatus = " | ENCRYPTED + PASSWORD";
			} else if (!m_Snapshot.IsHost) {
				encryptionStatus = " | ENCRYPTED (unauthenticated host)";
			} else {
				encryptionStatus = " | ENCRYPTED (no password authentication)";
			}
		} else if (m_Snapshot.EncryptionRequired || m_Snapshot.PasswordRequired) {
			encryptionStatus = " | UNENCRYPTED (secure handshake pending/required)";
		} else {
			encryptionStatus = " | UNENCRYPTED";
		}
		std::string info = (m_Snapshot.IsHost ? "HOST" : "CLIENT") + std::string(" | ") + activity + " | slots " + std::to_string(m_Snapshot.MaxPlayers) + encryptionStatus + (m_Snapshot.PasswordRequired ? " | password required (configured)" : "") + (m_Snapshot.EncryptionRequired ? " | encryption required (configured)" : "");
		if (!m_Snapshot.LocalManifestDigest.empty()) {
			info += " | mods " + m_Snapshot.LocalManifestDigest.substr(0, 12);
		}
		if (m_Snapshot.State == LobbyState::Hosting || m_Snapshot.State == LobbyState::InLobby) {
			// Phase 10 restart-only fallback: the disabled rejoin/spectator policy lives on the full-width room info line.
			info += " | rejoin/spectator disabled (restart-only fallback)";
		}
		m_RoomInfoLabel->SetText(info);
	}
}

void MultiplayerMenuGUI::SetModSyncControlsVisible(bool visible) {
	m_ModSyncControlsVisible = visible;
	for (GUIControl* control: m_ModSyncControls) {
		if (control) {
			control->SetVisible(visible);
		}
	}
}

void MultiplayerMenuGUI::RefreshModSyncUi(bool force) {
	const ModSyncSnapshot snapshot = g_MultiplayerMan.GetModSyncSnapshot();
	const bool offer = snapshot.State == ModSyncState::OfferPending;
	const bool progress = snapshot.State == ModSyncState::Transferring || snapshot.State == ModSyncState::Installing;
	const bool terminal = snapshot.State == ModSyncState::CompletedRestartRequired || snapshot.State == ModSyncState::Declined || snapshot.State == ModSyncState::Failed;
	const bool visible = m_Screen == Screen::Room && !snapshot.IsHost && (offer || progress || terminal);
	const bool newOffer = offer && (snapshot.SessionId != m_LastModSyncSession || !m_WasOfferPending);
	if (newOffer || snapshot.SessionId != m_LastModSyncSession) {
		m_LastModSyncSession = snapshot.SessionId;
		if (offer) {
			m_ModSyncAllowOverwrite = false; // N4: reset on every new offer/transition, not only a session id change.
		}
	}
	m_WasOfferPending = offer;
	std::string signature = std::to_string(static_cast<int>(snapshot.State)) + "|" + std::to_string(snapshot.SessionId) + "|" + std::to_string(snapshot.FilesCompleted) + "/" + std::to_string(snapshot.FilesTotal) + "|" + std::to_string(snapshot.BytesCompleted) + "/" + std::to_string(snapshot.BytesTotal) + "|" + snapshot.StatusText + "|" + snapshot.ErrorDetail + "|" + (visible ? "1" : "0") + "|" + (m_ModSyncAllowOverwrite ? "1" : "0") + "|" + (snapshot.PreviewComplete ? "1" : "0");
	for (const ModSyncModuleInfo& module: snapshot.Modules) {
		signature += "|" + module.Name + ":" + (module.OverwriteNeeded ? "o" : "-") + (module.Accepted ? "a" : "-") + (module.Decided ? "d" : "-") + ":" + std::to_string(module.PreviewFiles.size()) + (module.PreviewTruncated ? "t" : "-") + (module.PreviewComplete ? "p" : "-");
	}
	if (!force && signature == m_ModSyncSignature) {
		return;
	}
	m_ModSyncSignature = signature;
	if (m_ModSyncControlsVisible != visible) {
		SetModSyncControlsVisible(visible);
	}
	if (!visible) {
		return;
	}

	bool anyOverwrite = false;
	for (const ModSyncModuleInfo& module: snapshot.Modules) {
		if (module.OverwriteNeeded) {
			anyOverwrite = true;
			break;
		}
	}
	if (m_ModSyncTitle) {
		m_ModSyncTitle->SetText(offer ? "M O D   S Y N C   O F F E R" : (snapshot.State == ModSyncState::CompletedRestartRequired ? "M O D S   I N S T A L L E D" : (snapshot.State == ModSyncState::Failed ? "M O D   S Y N C   F A I L E D" : "M O D   S Y N C")));
	}
	if (m_ModSyncInfoLabel) {
		std::string info;
		if (offer) {
			if (!snapshot.PreviewComplete) {
				info = "Loading file list...";
				if (!snapshot.StatusText.empty()) {
					info += " | " + snapshot.StatusText;
				}
			} else {
				info = snapshot.StatusText.empty() ? "Host offers mod files. Accept or decline." : snapshot.StatusText;
				if (anyOverwrite) {
					info += " | Overwrite required for existing mod(s): enable Overwrite to accept them.";
				}
			}
		} else if (progress) {
			info = "Progress: " + std::to_string(snapshot.FilesCompleted) + "/" + std::to_string(snapshot.FilesTotal) + " files, " + std::to_string(snapshot.BytesCompleted) + "/" + std::to_string(snapshot.BytesTotal) + " bytes";
			if (!snapshot.StatusText.empty()) {
				info += " | " + snapshot.StatusText;
			}
		} else if (snapshot.State == ModSyncState::CompletedRestartRequired) {
			info = snapshot.StatusText.empty() ? "Mods installed; restart and rejoin" : snapshot.StatusText;
			info += " | Installed mods are enabled in Settings. Restart the game and rejoin the host.";
		} else if (snapshot.State == ModSyncState::Failed) {
			info = "Mod sync failed: " + (snapshot.ErrorDetail.empty() ? "unknown error" : snapshot.ErrorDetail);
			info += " | Staging was cleaned; no partial module was installed.";
		} else {
			info = "Mod sync declined. No files were written and staging was cleaned.";
		}
		m_ModSyncInfoLabel->SetText(FlattenForLabel(info, 260));
	}
	if (m_ModSyncListBox) {
		m_ModSyncListBox->BeginUpdate();
		m_ModSyncListBox->ClearList();
		for (const ModSyncModuleInfo& module: snapshot.Modules) {
			std::string row = module.Name + "  |  " + std::to_string(module.FileCount) + " file(s), " + std::to_string(module.TotalBytes) + " bytes";
			if (module.OverwriteNeeded) {
				row += module.Accepted ? "  [OVERWRITE CONSENT]" : "  [OVERWRITE NEEDED]";
			}
			if (module.Decided) {
				row += module.Accepted ? "  [ACCEPTED]" : "  [DECLINED]";
			}
			m_ModSyncListBox->AddItem(row, "", nullptr, nullptr, 0);
			if (offer) {
				// B9: bounded pre-consent file list (paths + sizes) with truncation indicator.
				if (!module.PreviewComplete) {
					m_ModSyncListBox->AddItem("  (loading file list...)", "", nullptr, nullptr, 0);
				} else {
					const size_t previewLimit = module.PreviewFiles.size();
					for (size_t index = 0; index < previewLimit; ++index) {
						m_ModSyncListBox->AddItem("  - " + module.PreviewFiles[index], "", nullptr, nullptr, 0);
					}
					if (module.PreviewTruncated) {
						m_ModSyncListBox->AddItem("  ... showing " + std::to_string(previewLimit) + " of " + std::to_string(module.FileCount) + " files", "", nullptr, nullptr, 0);
					}
				}
			}
		}
		m_ModSyncListBox->EndUpdate();
	}
	const bool previewReady = offer && snapshot.PreviewComplete && !snapshot.Modules.empty();
	if (m_ButtonModSyncAccept) {
		m_ButtonModSyncAccept->SetVisible(previewReady);
		m_ButtonModSyncAccept->SetText((anyOverwrite && m_ModSyncAllowOverwrite) ? "Accept + Overwrite" : "Accept Mods");
	}
	if (m_ButtonModSyncOverwrite) {
		m_ButtonModSyncOverwrite->SetVisible(previewReady && anyOverwrite);
		m_ButtonModSyncOverwrite->SetText(m_ModSyncAllowOverwrite ? "Overwrite: ON (tap to disable)" : "Overwrite: OFF (tap to allow)");
	}
	if (m_ButtonModSyncDecline) {
		m_ButtonModSyncDecline->SetVisible(true);
		m_ButtonModSyncDecline->SetText(offer ? "Decline" : (progress ? "Cancel" : "Close"));
	}
}

void MultiplayerMenuGUI::RefreshDiscoveredList(bool force) {
	if (!m_LobbyListBox) {
		return;
	}
	const std::vector<DiscoveredHost> hosts = g_MultiplayerMan.GetDiscoveredHosts();
	std::string signature;
	for (const DiscoveredHost& host: hosts) {
		signature += host.Address + ":" + std::to_string(host.Port) + "|" + host.HostName + "|" + std::to_string(host.PlayerCount) + "/" + std::to_string(host.MaxPlayers) + "|" + host.GameVersion + "|" + (host.PasswordRequired ? "P" : "-") + "|" + host.ActivityName + "|" + host.ScenarioName + ";";
	}
	if (!force && signature == m_DiscoveredSignature) {
		return;
	}
	m_DiscoveredSignature = signature;
	m_LobbyListBox->BeginUpdate();
	m_LobbyListBox->ClearList();
	for (size_t index = 0; index < hosts.size(); ++index) {
		const DiscoveredHost& host = hosts[index];
		const std::string row = host.HostName + "  " + std::to_string(host.PlayerCount) + "/" + std::to_string(host.MaxPlayers) + (host.PasswordRequired ? " [PASS]" : "") + "  v" + host.GameVersion + "  " + host.ActivityName + " / " + host.ScenarioName + "  @" + host.Address + ":" + std::to_string(host.Port);
		m_LobbyListBox->AddItem(row, "", nullptr, nullptr, static_cast<int>(index));
	}
	m_LobbyListBox->EndUpdate();
}

void MultiplayerMenuGUI::RefreshFavoritesList(bool force) {
	if (!m_FavoritesListBox) {
		return;
	}
	const std::vector<std::string>& favorites = g_SettingsMan.GetMultiplayerFavorites();
	std::string signature;
	for (const std::string& favorite: favorites) {
		signature += favorite + ";";
	}
	if (!force && signature == m_FavoritesSignature) {
		return;
	}
	m_FavoritesSignature = signature;
	m_FavoritesListBox->BeginUpdate();
	m_FavoritesListBox->ClearList();
	for (size_t index = 0; index < favorites.size(); ++index) {
		m_FavoritesListBox->AddItem(favorites[index], "", nullptr, nullptr, static_cast<int>(index));
	}
	m_FavoritesListBox->EndUpdate();
}

void MultiplayerMenuGUI::RefreshRosterList(bool force) {
	if (!m_RosterListBox) {
		return;
	}
	std::string signature = std::to_string(m_Snapshot.Revision) + "|" + std::to_string(static_cast<int>(m_Snapshot.State)) + "|" + std::to_string(m_SelectedSlot);
	for (uint8_t slot = 0; slot < m_Snapshot.TotalSlots && slot < Players::MaxPlayerCount; ++slot) {
		const LobbySlotInfo& info = m_Snapshot.Slots[slot];
		signature += "|" + std::to_string(slot) + ":" + info.PlayerName + ":" + std::to_string(info.Team) + ":" + std::to_string(info.ColorIndex) + ":" + (info.Ready ? "1" : "0") + ":" + (info.Spectator ? "1" : "0") + ":" + (info.Human ? "1" : "0") + ":" + (info.Remote ? "1" : "0");
	}
	if (!force && !m_ForceRoomRefresh && signature == m_RosterSignature) {
		return;
	}
	m_ForceRoomRefresh = false;
	m_RosterSignature = signature;
	m_RosterListBox->BeginUpdate();
	m_RosterListBox->ClearList();
	const int slotCount = std::min<int>(m_Snapshot.TotalSlots, Players::MaxPlayerCount);
	for (int slot = 0; slot < slotCount; ++slot) {
		const LobbySlotInfo& info = m_Snapshot.Slots[slot];
		const int colorIndex = std::clamp<int>(info.ColorIndex, 0, PlayerColorTable::c_ColorCount - 1);
		std::string row = "#" + std::to_string(slot + 1) + " " + info.PlayerName;
		if (!info.Active) {
			row += " (empty)";
		} else if (!info.Human) {
			row += " [AI]";
		} else if (info.Spectator) {
			row += " [SPEC]";
		} else if (info.Remote) {
			row += " [P]";
		} else {
			row += " [HOST]";
		}
		row += "  Team " + std::to_string(static_cast<int>(info.Team) + 1);
		row += "  " + std::string(PlayerColorTable::GetName(colorIndex));
		row += info.Ready ? "  READY" : "  -";
		if (slot == m_Snapshot.LocalSlot) {
			row += "  <- you";
		}
		m_RosterListBox->AddItem(row, "", nullptr, nullptr, slot);
	}
	m_RosterListBox->EndUpdate();
	if (slotCount > 0) {
		m_RosterListBox->SetSelectedIndex(std::clamp(m_SelectedSlot, 0, slotCount - 1));
	}
	const LobbySlotInfo* selected = GetSelectedSlotInfo();
	if (m_SlotInfoLabel) {
		if (selected && selected->Slot < m_Snapshot.TotalSlots) {
			const int colorIndex = std::clamp<int>(selected->ColorIndex, 0, PlayerColorTable::c_ColorCount - 1);
			m_SlotInfoLabel->SetText("Slot " + std::to_string(static_cast<int>(selected->Slot) + 1) + ": " + selected->PlayerName + " | Team " + std::to_string(static_cast<int>(selected->Team) + 1) + " | " + PlayerColorTable::GetName(colorIndex) + (selected->Human ? "" : " | AI") + (selected->Spectator ? " | Spectator" : "") + (selected->Ready ? " | Ready" : ""));
		} else {
			m_SlotInfoLabel->SetText("Select a slot");
		}
	}
	// Button enable states.
	const bool editable = m_Snapshot.State == LobbyState::InLobby && !m_Snapshot.Started;
	const bool canLocalEdit = editable && (m_Snapshot.IsHost || m_SelectedSlot == m_Snapshot.LocalSlot);
	if (m_ButtonTeamPrev) {
		m_ButtonTeamPrev->SetEnabled(canLocalEdit);
	}
	if (m_ButtonTeamNext) {
		m_ButtonTeamNext->SetEnabled(canLocalEdit);
	}
	if (m_ButtonColorPrev) {
		m_ButtonColorPrev->SetEnabled(canLocalEdit);
	}
	if (m_ButtonColorNext) {
		m_ButtonColorNext->SetEnabled(canLocalEdit);
	}
	if (m_ButtonReadyToggle) {
		m_ButtonReadyToggle->SetEnabled(canLocalEdit);
	}
	if (m_ButtonSpectatorToggle) {
		// Phase 10 restart-only fallback: spectators are disabled; keep the control visible but disabled.
		m_ButtonSpectatorToggle->SetEnabled(false);
		m_ButtonSpectatorToggle->SetText("Spectator disabled");
	}
	if (m_ButtonAIToggle) {
		m_ButtonAIToggle->SetEnabled(editable && m_Snapshot.IsHost && m_SelectedSlot != 0);
	}
	if (m_ButtonStartMatch) {
		m_ButtonStartMatch->SetVisible(m_Snapshot.IsHost);
		m_ButtonStartMatch->SetEnabled(editable);
	}
	if (m_ActivityListBox) {
		m_ActivityListBox->SetEnabled(editable && m_Snapshot.IsHost);
	}
}

void MultiplayerMenuGUI::RefreshActivityList(bool force) {
	if (!m_ActivityListBox) {
		return;
	}
	std::string signature = m_Snapshot.ActivityType + "|" + m_Snapshot.ActivityName + "|" + m_Snapshot.ScenarioName + "|" + (m_Snapshot.IsHost ? "H" : "C") + "|" + std::to_string(static_cast<int>(m_ActivityChoices.size()));
	if (!force && signature == m_ActivitySignature) {
		return;
	}
	m_ActivitySignature = signature;
	m_ActivityListBox->BeginUpdate();
	m_ActivityListBox->ClearList();
	int selectedIndex = -1;
	if (m_ActivityChoices.empty()) {
		m_ActivityListBox->AddItem("No network-compatible activity presets loaded", "", nullptr, nullptr, -1);
	} else {
		for (size_t index = 0; index < m_ActivityChoices.size(); ++index) {
			const ActivityChoice& choice = m_ActivityChoices[index];
			m_ActivityListBox->AddItem(choice.Label, "", nullptr, nullptr, static_cast<int>(index));
			if (choice.ActivityType == m_Snapshot.ActivityType && choice.ActivityName == m_Snapshot.ActivityName && choice.ScenarioName == m_Snapshot.ScenarioName) {
				selectedIndex = static_cast<int>(index);
			}
		}
	}
	m_ActivityListBox->EndUpdate();
	if (selectedIndex >= 0) {
		m_ActivityListBox->SetSelectedIndex(selectedIndex);
	}
	m_ActivityListBox->SetEnabled(m_Snapshot.State == LobbyState::InLobby && !m_Snapshot.Started && m_Snapshot.IsHost);
}

void MultiplayerMenuGUI::RefreshChatList(bool force) {
	if (!m_ChatLogListBox) {
		return;
	}
	const uint32_t revision = g_MultiplayerMan.GetChatRevision();
	if (!force && revision == m_LastChatRevision) {
		return;
	}
	m_LastChatRevision = revision;
	m_ChatLogListBox->BeginUpdate();
	m_ChatLogListBox->ClearList();
	for (const NetChatEntry& entry: g_MultiplayerMan.GetChatLog()) {
		const std::string row = std::string(entry.Scope == 1 ? "[Team] " : "[All] ") + entry.SenderName + ": " + entry.Text;
		m_ChatLogListBox->AddItem(row, "", nullptr, nullptr, static_cast<int>(entry.Id));
	}
	m_ChatLogListBox->EndUpdate();
	if (std::vector<GUIListPanel::Item*>* items = m_ChatLogListBox->GetItemList(); items && !items->empty()) {
		m_ChatLogListBox->SetSelectedIndex(static_cast<int>(items->size()) - 1);
	}
}

void MultiplayerMenuGUI::OnEnterScreen() {
	const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
	if (snapshot.State == LobbyState::Hosting || snapshot.State == LobbyState::Joining || snapshot.State == LobbyState::InLobby || snapshot.State == LobbyState::Starting || snapshot.State == LobbyState::InMatch) {
		SetScreen(Screen::Room);
	} else {
		SetScreen(Screen::Browser);
		m_DiscoveredSignature.clear();
		g_MultiplayerMan.StartDiscovery(g_SettingsMan.GetMultiplayerPort());
	}
	RefreshSnapshot();
}

void MultiplayerMenuGUI::OnLeaveScreen() {
	if (g_MultiplayerMan.GetModSyncSnapshot().State == ModSyncState::OfferPending) {
		g_MultiplayerMan.DeclineModSync();
	}
	const LobbySnapshot snapshot = g_MultiplayerMan.GetLobbySnapshot();
	if (snapshot.State != LobbyState::Idle) {
		g_MultiplayerMan.LeaveLobby();
	}
	ClearSecretTextBoxes();
	g_MultiplayerMan.StopDiscovery();
	SetScreen(Screen::Browser);
}

void MultiplayerMenuGUI::Draw() const {
	m_GUIControlManager->Draw();

	// Draw the selected slot's exact PlayerColorTable RGB swatch on the 32bpp menu back buffer.
	if (m_Screen == Screen::Room && m_ColorSwatchBox && m_ColorSwatchBox->GetVisible()) {
		const LobbySlotInfo* selected = GetSelectedSlotInfo();
		if (selected) {
			const int colorIndex = std::clamp<int>(selected->ColorIndex, 0, PlayerColorTable::c_ColorCount - 1);
			const PlayerColorTable::ColorRGB color = PlayerColorTable::GetColor(colorIndex);
			if (BITMAP* backBuffer = g_FrameMan.GetBackBuffer32()) {
				const int x = m_ColorSwatchBox->GetXPos();
				const int y = m_ColorSwatchBox->GetYPos();
				const int width = m_ColorSwatchBox->GetWidth();
				const int height = m_ColorSwatchBox->GetHeight();
				if (width > 0 && height > 0) {
					rectfill(backBuffer, x + 2, y + 2, x + width - 3, y + height - 3, makecol32(color.R, color.G, color.B));
				}
			}
		}
	}
	m_GUIControlManager->DrawMouse();
}
