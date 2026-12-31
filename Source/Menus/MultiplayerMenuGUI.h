#pragma once

#include "MultiplayerMan.h"

#include <memory>
#include <string>
#include <vector>

namespace RTE {

	class AllegroScreen;
	class GUIInputWrapper;
	class GUIControlManager;
	class GUIControl;
	class GUICollectionBox;
	class GUIButton;
	class GUILabel;
	class GUIListBox;
	class GUITextBox;
	class GUIComboBox;
	class GUIEvent;

	/// Phase 6 RTS multiplayer menu: LAN/direct-IP browser with favorites, host setup, 16-slot
	/// host-authoritative room (teams/colors/ready/spectator), all/team chat, network-compatible
	/// activity/scenario picker and start handoff. Consumes only the transport-free MultiplayerMan API.
	/// Owns its GUIControlManager and runs on the unified 960x600 32bpp menu canvas (not an Activity).
	class MultiplayerMenuGUI {

	public:
		MultiplayerMenuGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput);
		~MultiplayerMenuGUI();

		/// Updates polls/discovery state, refreshes controls and handles GUI events.
		/// @return Whether the player requested to return to the main menu.
		bool HandleInputEvents();

		/// Draws the multiplayer menu to the screen, including exact PlayerColorTable swatches.
		void Draw() const;

		/// Called when entering the multiplayer screen from the Main Menu: starts LAN discovery when idle.
		void OnEnterScreen();

		/// Called when leaving the multiplayer screen (Back/Esc): leaves any active lobby and stops discovery.
		void OnLeaveScreen();

	private:
		enum class Screen {
			Browser,
			HostSetup,
			Room
		};

		struct ActivityChoice {
			std::string ActivityType;
			std::string ActivityName;
			std::string ScenarioName;
			std::string Label;
		};

		std::unique_ptr<GUIControlManager> m_GUIControlManager;
		Screen m_Screen = Screen::Browser;

		// Browser controls.
		GUICollectionBox* m_BrowserBox = nullptr;
		GUILabel* m_BrowserTitle = nullptr;
		GUILabel* m_BrowserStatusLabel = nullptr;
		GUIListBox* m_LobbyListBox = nullptr;
		GUITextBox* m_AddressTextBox = nullptr;
		GUILabel* m_BrowserPasswordLabel = nullptr;
		GUITextBox* m_BrowserPasswordTextBox = nullptr; //!< Phase 9 join password (masked, memory-only).
		GUIButton* m_ButtonJoin = nullptr;
		GUIButton* m_ButtonRefresh = nullptr;
		GUIButton* m_ButtonAddFavorite = nullptr;
		GUIListBox* m_FavoritesListBox = nullptr;
		GUIButton* m_ButtonJoinFavorite = nullptr;
		GUIButton* m_ButtonRemoveFavorite = nullptr;
		GUIButton* m_ButtonHostRoom = nullptr;
		GUIButton* m_ButtonBrowserBack = nullptr;

		// Host setup controls.
		GUICollectionBox* m_HostSetupBox = nullptr;
		GUILabel* m_HostSetupTitle = nullptr;
		GUILabel* m_HostNameLabel = nullptr;
		GUITextBox* m_HostNameTextBox = nullptr;
		GUILabel* m_HostPortLabel = nullptr;
		GUITextBox* m_HostPortTextBox = nullptr;
		GUILabel* m_PasswordLabel = nullptr;
		GUITextBox* m_HostPasswordTextBox = nullptr; //!< Phase 9 host password (masked, memory-only).
		GUILabel* m_RequireEncryptionLabel = nullptr;
		GUIButton* m_ButtonRequireEncryption = nullptr;
		GUILabel* m_EnableUPnPLabel = nullptr;
		GUIButton* m_ButtonEnableUPnP = nullptr;
		GUILabel* m_MaxPlayersLabel = nullptr;
		GUITextBox* m_MaxPlayersTextBox = nullptr;
		GUILabel* m_AllowModSyncLabel = nullptr;
		GUIButton* m_ButtonAllowModSync = nullptr;
		GUILabel* m_HostSetupStatusLabel = nullptr;
		GUIButton* m_ButtonStartHost = nullptr;
		GUIButton* m_ButtonHostSetupBack = nullptr;

		// Room controls.
		GUICollectionBox* m_RoomBox = nullptr;
		GUILabel* m_RoomTitle = nullptr;
		GUILabel* m_RoomInfoLabel = nullptr;
		GUIListBox* m_RosterListBox = nullptr;
		GUICollectionBox* m_ColorSwatchBox = nullptr;
		GUILabel* m_SlotInfoLabel = nullptr;
		GUIButton* m_ButtonTeamPrev = nullptr;
		GUIButton* m_ButtonTeamNext = nullptr;
		GUIButton* m_ButtonColorPrev = nullptr;
		GUIButton* m_ButtonColorNext = nullptr;
		GUIButton* m_ButtonReadyToggle = nullptr;
		GUIButton* m_ButtonSpectatorToggle = nullptr;
		GUIButton* m_ButtonAIToggle = nullptr;
		GUIListBox* m_ActivityListBox = nullptr;
		GUIListBox* m_ChatLogListBox = nullptr;
		GUIComboBox* m_ChatScopeCombo = nullptr;
		GUITextBox* m_ChatInputTextBox = nullptr;
		GUIButton* m_ButtonSendChat = nullptr;
		GUIButton* m_ButtonStartMatch = nullptr;
		GUIButton* m_ButtonLeaveRoom = nullptr;
		GUILabel* m_RoomStatusLabel = nullptr;

		// Phase 8 mod-sync prompt/progress overlay (Room screen; touch + mouse operable).
		GUICollectionBox* m_ModSyncBox = nullptr;
		GUILabel* m_ModSyncTitle = nullptr;
		GUILabel* m_ModSyncInfoLabel = nullptr;
		GUIListBox* m_ModSyncListBox = nullptr;
		GUIButton* m_ButtonModSyncAccept = nullptr;
		GUIButton* m_ButtonModSyncDecline = nullptr;
		GUIButton* m_ButtonModSyncOverwrite = nullptr;

		std::vector<ActivityChoice> m_ActivityChoices;
		std::vector<GUIControl*> m_BrowserControls;
		std::vector<GUIControl*> m_HostSetupControls;
		std::vector<GUIControl*> m_RoomControls;
		std::vector<GUIControl*> m_ModSyncControls;

		std::string m_TransientStatus; //!< Short-lived event/notice text displayed alongside persistent status.
		uint64_t m_TransientStatusExpiryMs = 0; //!< Steady-clock expiry timestamp for m_TransientStatus.
		int m_SelectedSlot = 0;
		LobbySnapshot m_Snapshot{};
		uint32_t m_LastSnapshotRevision = 0;
		uint32_t m_LastSnapshotState = 0;
		LobbyFailureReason m_LastFailure = LobbyFailureReason::None;
		std::string m_LastErrorDetail;
		uint32_t m_LastChatRevision = 0;
		std::string m_DiscoveredSignature;
		std::string m_FavoritesSignature;
		std::string m_RosterSignature;
		std::string m_ActivitySignature;
		bool m_RefreshLobbyNeeded = true;
		bool m_RefreshBrowserNeeded = true;
		bool m_ForceRoomRefresh = false;
		bool m_ModSyncAllowOverwrite = false;
		bool m_ModSyncControlsVisible = false;
		bool m_WasOfferPending = false;
		bool m_HostAllowModSync = false;
		bool m_HostRequireEncryption = false; //!< Phase 9 host setup toggle (memory-only; default off = labeled unencrypted).
		uint32_t m_LastModSyncSession = 0;
		std::string m_ModSyncSignature;

		void Clear();
		void Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput);
		void ApplyLayout();
		void SetScreen(Screen screen);
		void RefreshActivityChoices();
		void RefreshFavoritesList(bool force);
		void RefreshDiscoveredList(bool force);
		void RefreshRosterList(bool force);
		void RefreshActivityList(bool force);
		void RefreshChatList(bool force);
		void SetTransientStatus(const std::string& text, uint64_t durationMs = 3000);
		void RefreshStatus();
		void RefreshSnapshot();
		void RefreshModSyncUi(bool force);
		void SetModSyncControlsVisible(bool visible);
		void SubmitChat();
		void StartHostFromSetup();
		void StartJoinFromAddress(const std::string& address);
		void ClearSecretTextBoxes();
		void SelectHostEntry(int extraIndex);
		void HandleEvent(GUIEvent& guiEvent);
		const LobbySlotInfo* GetSelectedSlotInfo() const;
		std::string DescribeFailure(const LobbySnapshot& snapshot) const;

		MultiplayerMenuGUI(const MultiplayerMenuGUI&) = delete;
		MultiplayerMenuGUI& operator=(const MultiplayerMenuGUI&) = delete;
	};

} // namespace RTE
