#include "ScenarioActivityConfigGUI.h"

#include "PresetMan.h"
#include "UInputMan.h"
#include "FrameMan.h"
#include "SceneMan.h"
#include "LuaMan.h"

#include "DataModule.h"
#include "GameActivity.h"
#include "Scene.h"
#include "TouchUI.h"

#include "GUI.h"
#include "AllegroBitmap.h"
#include "GUICollectionBox.h"
#include "GUIComboBox.h"
#include "GUICheckbox.h"
#include "GUIButton.h"
#include "GUILabel.h"
#include "GUISlider.h"

using namespace RTE;

#define CELL_BLUE makecol(84, 102, 140)
#define CELL_LIGHTBLUE makecol(132, 158, 210)

namespace {
	bool IsPlayerSlotActive(int player) {
#ifdef __ANDROID__
		// Android is single-player touch only: keep Player 1 and the CPU column (column index == c_MaxLocalPlayerCount).
		return player == Players::PlayerOne || player == static_cast<int>(c_MaxLocalPlayerCount);
#else
		// Four local human columns plus the CPU column at index c_MaxLocalPlayerCount.
		return player >= Players::PlayerOne && player <= static_cast<int>(c_MaxLocalPlayerCount);
#endif
	}
} // namespace

ScenarioActivityConfigGUI::ScenarioActivityConfigGUI(GUIControlManager* parentControlManager) :
    m_GUIControlManager(parentControlManager) {
	m_ActivityConfigBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxActivityConfig"));
	m_ActivityConfigBox->CenterInParent(true, true);
	m_ActivityConfigBox->SetVisible(false);

	m_CancelConfigButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonCancelConfig"));

	m_ActivityDifficultyLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelActivityDifficultyValue"));
	m_ActivityDifficultySlider = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderActivityDifficulty"));
	m_StartingGoldLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStartingGoldValue"));
	m_StartingGoldSlider = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderStartingGold"));

	m_RequireClearPathToOrbitCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxRequireClearPathToOrbit"));
	m_FogOfWarCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxFogOfWar"));
	m_DeployUnitsCheckbox = dynamic_cast<GUICheckbox*>(m_GUIControlManager->GetControl("CheckboxDeployUnits"));

	m_PlayersAndTeamsConfigBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxPlayersAndTeamsConfig"));
	m_TeamIconBoxes[TeamRows::DisabledTeam] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxDisabledTeamIcon"));
	m_TeamNameLabels[TeamRows::DisabledTeam] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelDisabledTeam"));

	GUILabel* teamTechLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeamTech"));
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		std::string teamNumber = std::to_string(team + 1);
		m_TeamIconBoxes[team] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxTeam" + teamNumber + "Icon"));
		m_TeamNameLabels[team] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeam" + teamNumber));

		m_TeamTechComboBoxes[team] = dynamic_cast<GUIComboBox*>(m_GUIControlManager->GetControl("ComboBoxTeam" + teamNumber + "Tech"));
		m_TeamTechComboBoxes[team]->Move(teamTechLabel->GetXPos(), teamTechLabel->GetYPos() + teamTechLabel->GetHeight() + 5 + (25 * (team + 1)));
		m_TeamTechComboBoxes[team]->SetVisible(false);

		m_TeamAISkillSliders[team] = dynamic_cast<GUISlider*>(m_GUIControlManager->GetControl("SliderTeam" + teamNumber + "AISkill"));
		m_TeamAISkillSliders[team]->SetValue(Activity::AISkillSetting::DefaultSkill);
		m_TeamAISkillLabels[team] = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeam" + teamNumber + "AISkill"));
		m_TeamAISkillLabels[team]->SetText(Activity::GetAISkillString(m_TeamAISkillSliders[team]->GetValue()));
	}
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
			m_PlayerBoxes[player][team] = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("P" + std::to_string(player + 1) + "T" + std::to_string(team + 1) + "Box"));
		}
	}
	m_CPULockLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelCPUTeamLock"));
	m_StartErrorLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStartError"));
	m_StartGameButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonStartGame"));

	if (UI::IsTouchInterface()) {
		// Single-player touch layout: hide the split-screen player columns.
		for (int player = Players::PlayerTwo; player < PlayerColumns::PlayerCPU; ++player) {
			const std::string playerNumber = std::to_string(player + 1);
			if (GUILabel* label = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelPlayer" + playerNumber))) {
				label->SetVisible(false);
			}
			for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
				if (m_PlayerBoxes[player][team]) {
					m_PlayerBoxes[player][team]->SetVisible(false);
				}
			}
		}
	}
	if (GUILabel* cpuLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("CPULabel"))) {
		cpuLabel->SetVisible(true);
	}
	// The unified config layout focuses on player/CPU team assignment and per-team AI Skill sliders.
	if (GUILabel* techLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTeamTech"))) {
		techLabel->SetVisible(false);
	}
	if (GUILabel* aiHeaderLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("TeamAISkill"))) {
		aiHeaderLabel->SetText("AI Skill");
		aiHeaderLabel->SetVisible(true);
	}
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		if (m_TeamTechComboBoxes[team]) {
			m_TeamTechComboBoxes[team]->SetVisible(false);
		}
		if (m_TeamAISkillLabels[team]) {
			m_TeamAISkillLabels[team]->SetVisible(false);
		}
		if (m_TeamAISkillSliders[team]) {
			m_TeamAISkillSliders[team]->SetVisible(true);
		}
	}
	LayoutTouchConfig();
}

void ScenarioActivityConfigGUI::LayoutTouchConfig() {
	if (!m_ActivityConfigBox || !m_GUIControlManager) {
		return;
	}
	m_ActivityConfigBox->SetPositionAbs(TouchUI::X(0.0F), TouchUI::Y(0.0F), true);
	m_ActivityConfigBox->Resize(TouchUI::S(960.0F), TouchUI::S(600.0F));

	if (GUILabel* header = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("PlayerSetupHeader"))) {
		header->SetPositionAbs(TouchUI::X(24.0F), TouchUI::Y(10.0F));
		header->Resize(TouchUI::S(720.0F), TouchUI::S(50.0F));
		header->SetText("ACTIVITY CONFIGURATION");
	}
	m_CancelConfigButton->SetPositionAbs(TouchUI::X(772.0F), TouchUI::Y(10.0F));
	m_CancelConfigButton->Resize(TouchUI::S(164.0F), TouchUI::S(50.0F));

	// Attributes panel.
	GUICollectionBox* attribBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxActivityAttribConfig"));
	if (attribBox) {
		attribBox->SetPositionAbs(TouchUI::X(20.0F), TouchUI::Y(70.0F), true);
		attribBox->Resize(TouchUI::S(920.0F), TouchUI::S(144.0F));
	}
	if (GUILabel* label = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelActivityDifficulty"))) {
		label->SetPositionAbs(TouchUI::X(40.0F), TouchUI::Y(78.0F));
		label->Resize(TouchUI::S(190.0F), TouchUI::S(36.0F));
	}
	m_ActivityDifficultyLabel->SetPositionAbs(TouchUI::X(232.0F), TouchUI::Y(78.0F));
	m_ActivityDifficultyLabel->Resize(TouchUI::S(200.0F), TouchUI::S(36.0F));
	m_ActivityDifficultySlider->SetPositionAbs(TouchUI::X(36.0F), TouchUI::Y(120.0F));
	m_ActivityDifficultySlider->Resize(TouchUI::S(420.0F), TouchUI::S(40.0F));
	if (GUILabel* label = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelStartingGold"))) {
		label->SetPositionAbs(TouchUI::X(480.0F), TouchUI::Y(78.0F));
		label->Resize(TouchUI::S(190.0F), TouchUI::S(36.0F));
	}
	m_StartingGoldLabel->SetPositionAbs(TouchUI::X(670.0F), TouchUI::Y(78.0F));
	m_StartingGoldLabel->Resize(TouchUI::S(250.0F), TouchUI::S(36.0F));
	m_StartingGoldSlider->SetPositionAbs(TouchUI::X(476.0F), TouchUI::Y(120.0F));
	m_StartingGoldSlider->Resize(TouchUI::S(436.0F), TouchUI::S(40.0F));

	m_RequireClearPathToOrbitCheckbox->SetPositionAbs(TouchUI::X(36.0F), TouchUI::Y(174.0F));
	m_RequireClearPathToOrbitCheckbox->Resize(TouchUI::S(330.0F), TouchUI::S(38.0F));
	m_FogOfWarCheckbox->SetPositionAbs(TouchUI::X(380.0F), TouchUI::Y(174.0F));
	m_FogOfWarCheckbox->Resize(TouchUI::S(230.0F), TouchUI::S(38.0F));
	m_DeployUnitsCheckbox->SetPositionAbs(TouchUI::X(630.0F), TouchUI::Y(174.0F));
	m_DeployUnitsCheckbox->Resize(TouchUI::S(280.0F), TouchUI::S(38.0F));

	// Players and teams panel.
	m_PlayersAndTeamsConfigBox->SetPositionAbs(TouchUI::X(20.0F), TouchUI::Y(222.0F), true);
	m_PlayersAndTeamsConfigBox->Resize(TouchUI::S(920.0F), TouchUI::S(272.0F));

	const bool touchLayout = UI::IsTouchInterface();
	const int rowHeight = 40;
	const int rowGap = 4;
	const int rowStart = 272;
	auto rowY = [&](int rowIndex) { return TouchUI::Y(static_cast<float>(rowStart + rowIndex * (rowHeight + rowGap))); };
	const int labelRowHeight = TouchUI::S(static_cast<float>(rowHeight));

	// Column geometry: touch uses Player 1 + CPU + AI Skill columns; desktop shows all four players + CPU + AI Skill.
	const float columnWidth = touchLayout ? 148.0F : 108.0F;
	const float columnPitch = touchLayout ? 168.0F : 114.0F;
	auto columnX = [&](int columnIndex) {
		if (touchLayout) {
			return columnIndex == 0 ? 436.0F : 604.0F;
		}
		return 250.0F + static_cast<float>(columnIndex) * columnPitch;
	};
	const float aiColumnX = touchLayout ? 764.0F : 828.0F;
	const float aiColumnWidth = touchLayout ? 160.0F : 94.0F;
	auto placeHeader = [&](const char* name, int columnIndex, const std::string& fallbackText) {
		if (GUILabel* label = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl(name))) {
			if (!fallbackText.empty()) {
				label->SetText(fallbackText);
			}
			const float x = columnX(columnIndex) - 4.0F;
			const float width = columnWidth + 8.0F;
			label->SetPositionAbs(TouchUI::X(x), TouchUI::Y(226.0F));
			label->Resize(TouchUI::S(width), TouchUI::S(36.0F));
		}
	};
	if (touchLayout) {
		placeHeader("LabelPlayer1", 0, "PLAYER 1");
		placeHeader("CPULabel", 1, "CPU");
	} else {
		placeHeader("LabelPlayer1", 0, "P1");
		placeHeader("LabelPlayer2", 1, "P2");
		placeHeader("LabelPlayer3", 2, "P3");
		placeHeader("LabelPlayer4", 3, "P4");
		placeHeader("CPULabel", 4, "CPU");
	}
	if (GUILabel* aiHeaderLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("TeamAISkill"))) {
		aiHeaderLabel->SetPositionAbs(TouchUI::X(aiColumnX), TouchUI::Y(226.0F));
		aiHeaderLabel->Resize(TouchUI::S(aiColumnWidth), TouchUI::S(36.0F));
		aiHeaderLabel->SetVisible(true);
	}

	// Row 0 is the disabled/not playing team, rows 1-4 are Team 1-4.
	for (int row = 0; row < TeamRows::TeamRowCount; ++row) {
		const int y = rowY(row);
		const int rowTeam = (row == 0) ? TeamRows::DisabledTeam : row - 1;
		if (GUICollectionBox* iconBox = m_TeamIconBoxes[rowTeam]) {
			iconBox->SetPositionAbs(TouchUI::X(34.0F), y + TouchUI::S(5.0F));
			iconBox->Resize(TouchUI::S(30.0F), TouchUI::S(30.0F));
		}
		if (GUILabel* teamLabel = m_TeamNameLabels[rowTeam]) {
			teamLabel->SetPositionAbs(TouchUI::X(74.0F), y);
			teamLabel->Resize(TouchUI::S(touchLayout ? 340.0F : 166.0F), labelRowHeight);
		}
		for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
			if (!IsPlayerSlotActive(player)) {
				continue;
			}
			if (GUICollectionBox* box = m_PlayerBoxes[player][rowTeam]) {
				const int columnIndex = touchLayout ? (player == PlayerColumns::PlayerCPU ? 1 : 0) : player;
				box->SetPositionAbs(TouchUI::X(columnX(columnIndex)), y);
				box->Resize(TouchUI::S(columnWidth), labelRowHeight);
			}
		}
		if (rowTeam >= Activity::Teams::TeamOne && rowTeam < TeamRows::DisabledTeam) {
			if (GUISlider* aiSlider = m_TeamAISkillSliders[rowTeam]) {
				aiSlider->SetPositionAbs(TouchUI::X(aiColumnX), y);
				aiSlider->Resize(TouchUI::S(aiColumnWidth), labelRowHeight);
			}
			if (GUILabel* aiLabel = m_TeamAISkillLabels[rowTeam]) {
				aiLabel->SetVisible(false);
			}
		}
	}

	m_CPULockLabel->SetVisible(false);

	m_StartErrorLabel->SetPositionAbs(TouchUI::X(40.0F), TouchUI::Y(498.0F));
	m_StartErrorLabel->Resize(TouchUI::S(880.0F), TouchUI::S(34.0F));
	m_StartGameButton->SetPositionAbs(TouchUI::X(260.0F), TouchUI::Y(534.0F));
	m_StartGameButton->Resize(TouchUI::S(440.0F), TouchUI::S(54.0F));
}

void ScenarioActivityConfigGUI::PopulateTechComboBoxes() {
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		m_TeamTechComboBoxes[team]->GetListPanel()->AddItem("-All-", "", nullptr, nullptr, -2);
		m_TeamTechComboBoxes[team]->GetListPanel()->AddItem("-Random-", "", nullptr, nullptr, -1);
		m_TeamTechComboBoxes[team]->SetSelectedIndex(0);
	}
	for (int moduleID = 0; moduleID < g_PresetMan.GetTotalModuleCount(); ++moduleID) {
		if (const DataModule* dataModule = g_PresetMan.GetDataModule(moduleID)) {
			if (dataModule->IsFaction()) {
				for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
					m_TeamTechComboBoxes[team]->GetListPanel()->AddItem(dataModule->GetFriendlyName(), "", nullptr, nullptr, moduleID);
				}
			}
		}
	}
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		m_TeamTechComboBoxes[team]->GetListPanel()->ScrollToTop();
	}
	m_TechListFetched = true;
}

bool ScenarioActivityConfigGUI::IsEnabled() const {
	return m_ActivityConfigBox->GetEnabled() && m_ActivityConfigBox->GetVisible();
}

void ScenarioActivityConfigGUI::SetEnabled(bool enable, const Activity* selectedActivity, Scene* selectedScene) {
	m_ActivityConfigBox->SetEnabled(enable);
	m_ActivityConfigBox->SetVisible(enable);

	if (!enable) {
		m_EntranceTransition.SnapToBase();
		m_EntranceTransition.Clear();
	}

	bool selectingPreviousActivityWithManuallyAdjustedGold = m_StartingGoldAdjustedManually && m_PreviouslySelectedActivity == selectedActivity;
	if (enable) {
		m_SelectedActivity = dynamic_cast<const GameActivity*>(selectedActivity);
		m_SelectedScene = selectedScene;
		RTEAssert(m_SelectedActivity && m_SelectedScene, "Trying to start a scenario game without an Activity or a Scene!");
	} else {
		m_PreviouslySelectedActivity = m_SelectedActivity;
		m_SelectedActivity = nullptr;
		m_SelectedScene = nullptr;
	}
	// Tech select ComboBoxes are hidden in the unified config layout (they remain populated for gameplay data).
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		m_TeamTechComboBoxes[team]->SetVisible(false);
	}
	if (enable && m_SelectedActivity && m_SelectedScene) {
		if (!m_TechListFetched) {
			PopulateTechComboBoxes();
		}

		int startingGoldOverride = selectingPreviousActivityWithManuallyAdjustedGold ? m_StartingGoldSlider->GetValue() : -1;
		ResetActivityConfigBox();

		if (startingGoldOverride >= 0) {
			m_StartingGoldSlider->SetValue(startingGoldOverride);
			m_StartingGoldAdjustedManually = true;
			UpdateStartingGoldSliderAndLabel();
		}

		// Slide the whole configuration panel group in from below with a subtle overshoot.
		m_EntranceTransition.SnapToBase();
		m_EntranceTransition.Clear();
		m_EntranceTransition.Add(m_ActivityConfigBox);
		m_EntranceTransition.StartShow(Vector(38.0F, 0.0F), 0.30F, true);
	}
}

void ScenarioActivityConfigGUI::ResetActivityConfigBox() {
	m_ActivityDifficultyLabel->SetText(" " + Activity::GetDifficultyString(m_ActivityDifficultySlider->GetValue()));

	m_StartingGoldAdjustedManually = false;
	UpdateStartingGoldSliderAndLabel();
	m_StartingGoldSlider->SetEnabled(m_SelectedActivity->GetGoldSwitchEnabled());

	m_FogOfWarCheckbox->SetCheck(m_SelectedActivity->GetDefaultFogOfWar() > 0);
	m_FogOfWarCheckbox->SetEnabled(m_SelectedActivity->GetFogOfWarSwitchEnabled());

	m_RequireClearPathToOrbitCheckbox->SetCheck(m_SelectedActivity->GetDefaultRequireClearPathToOrbit() > 0);
	m_RequireClearPathToOrbitCheckbox->SetEnabled(m_SelectedActivity->GetRequireClearPathToOrbitSwitchEnabled());

	m_DeployUnitsCheckbox->SetCheck(m_SelectedActivity->GetDefaultDeployUnits() > 0);
	m_DeployUnitsCheckbox->SetEnabled(m_SelectedActivity->GetDeployUnitsSwitchEnabled());

	m_StartGameButton->SetVisible(false);
	m_StartErrorLabel->SetVisible(true);

	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		if (!IsPlayerSlotActive(player)) {
			continue;
		}
		for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
			m_PlayerBoxes[player][team]->SetDrawType(GUICollectionBox::Color);
			m_PlayerBoxes[player][team]->SetDrawColor(CELL_BLUE);
		}
		if (player < PlayerColumns::PlayerCPU) {
			if (const Icon* playerDeviceIcon = g_UInputMan.GetSchemeIcon(player)) {
				m_PlayerBoxes[player][TeamRows::DisabledTeam]->SetDrawImage(new AllegroBitmap(playerDeviceIcon->GetBitmaps32()[0]));
			}
			m_PlayerBoxes[player][TeamRows::DisabledTeam]->SetDrawType(GUICollectionBox::Image);
		} else {
			int cpuInitialTeam = TeamRows::DisabledTeam;
			m_LockedCPUTeam = m_SelectedActivity->GetCPUTeam();
			if (m_LockedCPUTeam >= Activity::Teams::TeamOne && m_LockedCPUTeam < TeamRows::DisabledTeam) {
				cpuInitialTeam = m_LockedCPUTeam;
				m_CPULockLabel->SetPositionAbs(m_CPULockLabel->GetXPos(), m_TeamNameLabels.at(m_LockedCPUTeam)->GetYPos());
				// The compact unified layout has no room for the wide lock banner; the greyed row and CPU icon already show it.
				m_CPULockLabel->SetVisible(false);
			} else {
				m_LockedCPUTeam = Activity::Teams::NoTeam;
				m_CPULockLabel->SetVisible(false);
			}
			std::vector<int> cpuInitialTeams;
			if (m_SelectedActivity->GetHumansCanSpectate()) {
				// Humans can just watch this Activity, so every team starts out given to the CPU. Putting a human player on a team still takes it over from the CPU as usual.
				for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
					if (m_SelectedActivity->TeamActive(team)) {
						cpuInitialTeams.push_back(team);
					}
				}
			}
			if (cpuInitialTeams.empty()) {
				cpuInitialTeams.push_back(cpuInitialTeam);
			}
			const Icon* cpuIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
			for (int team: cpuInitialTeams) {
				m_PlayerBoxes.at(player).at(team)->SetDrawType(GUICollectionBox::Image);
				if (cpuIcon) {
					m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(team)->SetDrawImage(new AllegroBitmap(cpuIcon->GetBitmaps32()[0]));
				}
			}
		}
	}

	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		const Icon* teamIcon = nullptr;
		if (m_SelectedActivity->TeamActive(team)) {
			teamIcon = m_SelectedActivity->GetTeamIcon(team);
			if (!teamIcon) {
				teamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Team " + std::to_string(team + 1) + " Default"));
			}
			m_TeamNameLabels.at(team)->SetText(m_SelectedActivity->GetTeamName(team));
		} else {
			teamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Locked Team"));
			m_TeamNameLabels.at(team)->SetText("Unavailable");
		}
		if (teamIcon) {
			m_TeamIconBoxes.at(team)->SetDrawImage(new AllegroBitmap(teamIcon->GetBitmaps32()[0]));
		}

		m_TeamTechComboBoxes.at(team)->SetVisible(false);

		std::string teamModule = m_SelectedActivity->GetTeamTech(team);
		int teamModuleID = g_PresetMan.GetModuleID(teamModule);

		if (teamModuleID != -1) {
			auto items = m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList();
			for (int i = 0; i < items->size(); i++) {
				if (teamModuleID == items->at(i)->m_ExtraIndex) {
					teamModuleID = i;
				}
			}
			m_TeamTechComboBoxes.at(team)->SetSelectedIndex(teamModuleID);
		} else {
			m_TeamTechComboBoxes.at(team)->SetSelectedIndex(0);
		}

		m_TeamTechComboBoxes.at(team)->SetEnabled(m_SelectedActivity->GetTeamTechSwitchEnabled(team));

		m_TeamAISkillSliders.at(team)->SetVisible(m_SelectedActivity->TeamActive(team));
		m_TeamAISkillLabels.at(team)->SetVisible(false);
	}
	if (const Icon* disabledTeamIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Disabled Team"))) {
		m_TeamIconBoxes.at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(disabledTeamIcon->GetBitmaps32()[0]));
	}
}

void ScenarioActivityConfigGUI::StartGame() {
	GameActivity* gameActivity = dynamic_cast<GameActivity*>(m_SelectedActivity->Clone());

	gameActivity->SetDifficulty(m_ActivityDifficultySlider->GetValue());
	gameActivity->SetStartingGold((m_StartingGoldSlider->GetValue() == m_StartingGoldSlider->GetMaximum()) ? 1000000000 : static_cast<int>(std::floor(m_StartingGoldSlider->GetValue())));

	gameActivity->SetRequireClearPathToOrbit(m_RequireClearPathToOrbitCheckbox->GetCheck());
	gameActivity->SetFogOfWarEnabled(m_FogOfWarCheckbox->GetCheck());
	g_SceneMan.SetSceneToLoad(m_SelectedScene, true, m_DeployUnitsCheckbox->GetCheck());

	gameActivity->ClearPlayers(false);
	// Humans can choose to just watch some Activities, but there still has to be a human player to watch from, so player one goes on the first CPU team if no humans were put on a team.
	if (m_SelectedActivity->GetHumansCanSpectate() && GetHumanPlayers().empty()) {
		for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
			if (m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(team)->GetDrawType() == GUICollectionBox::Image) {
				gameActivity->AddPlayer(Players::PlayerOne, true, team, 0);
				break;
			}
		}
	}
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		if (!IsPlayerSlotActive(player)) {
			continue;
		}
		for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
			if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
				if (player == PlayerColumns::PlayerCPU) {
					gameActivity->SetCPUTeam(team);
				} else {
					gameActivity->AddPlayer(player, true, team, 0);
					break;
				}
			}
		}
	}

	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		if (const GUIListPanel::Item* techItem = m_TeamTechComboBoxes.at(team)->GetSelectedItem()) {
			if (techItem->m_ExtraIndex == -2) {
				gameActivity->SetTeamTech(team, "-All-");
			} else if (techItem->m_ExtraIndex == -1) {
				gameActivity->SetTeamTech(team, g_PresetMan.GetDataModuleName(m_TeamTechComboBoxes.at(team)->GetItem(RandomNum<int>(2, m_TeamTechComboBoxes.at(team)->GetListPanel()->GetItemList()->size() - 1))->m_ExtraIndex));
			} else {
				gameActivity->SetTeamTech(team, g_PresetMan.GetDataModuleName(techItem->m_ExtraIndex));
			}
		}
		gameActivity->SetTeamAISkill(team, (m_TeamAISkillSliders.at(team)->IsEnabled()) ? m_TeamAISkillSliders.at(team)->GetValue() : Activity::AISkillSetting::DefaultSkill);
	}
	g_LuaMan.FileCloseAll();
	g_ActivityMan.SetStartActivity(gameActivity);
}

bool ScenarioActivityConfigGUI::Update(int mouseX, int mouseY) {
	m_EntranceTransition.Update(RTE::UIAnimation::FrameDelta(m_AnimLastTime));
	UpdatePlayerTeamSetupCell(mouseX, mouseY);

	int teamsWithPlayers = 0;
	bool teamWithHumans = false;
	int humansInTeams = 0;
	for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
		bool foundPlayer = false;
		if (m_SelectedActivity->TeamActive(team)) {
			for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
				if (!IsPlayerSlotActive(player)) {
					continue;
				}
				if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
					foundPlayer = true;
					if (player != PlayerColumns::PlayerCPU) {
						humansInTeams++;
						teamWithHumans = true;
					}
				}
			}
			if (foundPlayer) {
				teamsWithPlayers++;
			}
		}
	}

	int maxHumanPlayers = m_SelectedActivity->GetMaxPlayerSupport();
	int minTeamsRequired = m_SelectedActivity->GetMinTeamsRequired();

	std::vector humanPlayers = GetHumanPlayers();
	std::string errorMessage = "";
	if (humansInTeams > maxHumanPlayers) {
		errorMessage = "Too many players assigned! Max for this activity is " + std::to_string(maxHumanPlayers);
	} else if (minTeamsRequired > teamsWithPlayers) {
		errorMessage = "Assign players to at least " + std::to_string(minTeamsRequired) + " of the teams!";
	} else if (teamWithHumans == 0 && !m_SelectedActivity->GetHumansCanSpectate()) {
		errorMessage = "Assign human players to at least one team!";
	} else if (g_UInputMan.CheckMultiMouseKeyboardEnabled(humanPlayers) && !g_UInputMan.AllPlayerInputDevicesKnown(humanPlayers)) {
		errorMessage = "Some players have not set keyboard or mouse devices. Please go to input settings to configure!";
	}

	m_StartErrorLabel->SetText(errorMessage);
	m_StartErrorLabel->SetVisible(!errorMessage.empty());
	m_StartGameButton->SetVisible(errorMessage.empty());

	if (m_StartGameButton->GetVisible()) {
		m_GUIControlManager->GetManager()->SetFocus(m_StartGameButtonBlinkTimer.AlternateReal(500) ? m_StartGameButton : nullptr);
	}

	return HandleInputEvents();
}

void ScenarioActivityConfigGUI::UpdateStartingGoldSliderAndLabel() {
	if (!m_StartingGoldAdjustedManually) {
		if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::CakeDifficulty && m_SelectedActivity->GetDefaultGoldCakeDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldCakeDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::EasyDifficulty && m_SelectedActivity->GetDefaultGoldEasyDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldEasyDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::MediumDifficulty && m_SelectedActivity->GetDefaultGoldMediumDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMediumDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::HardDifficulty && m_SelectedActivity->GetDefaultGoldHardDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldHardDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::NutsDifficulty && m_SelectedActivity->GetDefaultGoldNutsDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldNutsDifficulty());
		} else if (m_ActivityDifficultySlider->GetValue() <= Activity::DifficultySetting::MaxDifficulty && m_SelectedActivity->GetDefaultGoldMaxDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMaxDifficulty());
		} else if (m_SelectedActivity->GetDefaultGoldMaxDifficulty() > -1) {
			m_StartingGoldSlider->SetValue(m_SelectedActivity->GetDefaultGoldMaxDifficulty());
		} else {
			m_StartingGoldSlider->SetValue(2000);
		}
	}
	std::string goldString(16, '\0');
	if (m_StartingGoldSlider->GetValue() == m_StartingGoldSlider->GetMaximum()) {
		std::snprintf(goldString.data(), goldString.size(), " %c Infinite", -58);
	} else {
		int startGold = m_StartingGoldSlider->GetValue();
		std::snprintf(goldString.data(), goldString.size(), " %c %d oz", -58, startGold);
	}
	m_StartingGoldLabel->SetText(goldString);
}

void ScenarioActivityConfigGUI::UpdatePlayerTeamSetupCell(int mouseX, int mouseY) {
	if (const GUICollectionBox* hoveredCell = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControlUnderPoint(mouseX, mouseY, m_PlayersAndTeamsConfigBox, 1))) {
		int hoveredPlayer = PlayerColumns::PlayerColumnCount;
		int hoveredTeam = TeamRows::TeamRowCount;
		for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
			if (!IsPlayerSlotActive(player)) {
				continue;
			}
			for (int team = Activity::Teams::TeamOne; team < TeamRows::TeamRowCount; ++team) {
				if (m_PlayerBoxes.at(player).at(team) == hoveredCell) {
					hoveredPlayer = player;
					hoveredTeam = team;
				} else if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Color) {
					m_PlayerBoxes.at(player).at(team)->SetDrawColor(CELL_BLUE);
				}
			}
		}
		if ((m_SelectedActivity->TeamActive(hoveredTeam) || hoveredTeam == TeamRows::DisabledTeam) && hoveredTeam != m_LockedCPUTeam && (m_LockedCPUTeam == Activity::Teams::NoTeam || hoveredPlayer != PlayerColumns::PlayerCPU) && m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawType() != GUICollectionBox::Image) {
			if (g_UInputMan.MenuButtonReleased(UInputMan::MenuCursorButtons::MENU_PRIMARY)) {
				HandleClickOnPlayerTeamSetupCell(hoveredPlayer, hoveredTeam);
			} else if (m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawType() == GUICollectionBox::Color && m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->GetDrawColor() != CELL_LIGHTBLUE) {
				m_PlayerBoxes.at(hoveredPlayer).at(hoveredTeam)->SetDrawColor(CELL_LIGHTBLUE);
				g_GUISound.SelectionChangeSound()->Play();
			}
		}
	}
}

void ScenarioActivityConfigGUI::HandleClickOnPlayerTeamSetupCell(int clickedPlayer, int clickedTeam) {
	m_PlayerBoxes.at(clickedPlayer).at(clickedTeam)->SetDrawType(GUICollectionBox::Image);
	const Icon* playerIcon = (clickedPlayer != PlayerColumns::PlayerCPU) ? g_UInputMan.GetSchemeIcon(clickedPlayer) : dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
	if (playerIcon) {
		m_PlayerBoxes.at(clickedPlayer).at(clickedTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
	}

	if (clickedPlayer == PlayerColumns::PlayerCPU) {
		if (clickedTeam == TeamRows::DisabledTeam) {
			for (int nonClickedTeam = Activity::Teams::TeamOne; nonClickedTeam < TeamRows::DisabledTeam; ++nonClickedTeam) {
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawColor(CELL_BLUE);
			}
		} else {
			m_PlayerBoxes.at(clickedPlayer).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Color);
			m_PlayerBoxes.at(clickedPlayer).at(TeamRows::DisabledTeam)->SetDrawColor(CELL_BLUE);
		}
	} else {
		for (int nonClickedTeam = Activity::Teams::TeamOne; nonClickedTeam < TeamRows::TeamRowCount; ++nonClickedTeam) {
			if (nonClickedTeam != clickedTeam) {
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(clickedPlayer).at(nonClickedTeam)->SetDrawColor(CELL_BLUE);
			}
		}
	}

	// Remove human players from their team row if a CPU player is added to it, and vice - versa for CPU players.
	if (clickedPlayer == PlayerColumns::PlayerCPU && clickedTeam != TeamRows::DisabledTeam) {
		for (int humanPlayer = Players::PlayerOne; humanPlayer < PlayerColumns::PlayerCPU; ++humanPlayer) {
			if (!IsPlayerSlotActive(humanPlayer)) {
				continue;
			}
			if (m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->GetDrawType() == GUICollectionBox::Image) {
				m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->SetDrawType(GUICollectionBox::Color);
				m_PlayerBoxes.at(humanPlayer).at(clickedTeam)->SetDrawColor(CELL_BLUE);
				m_PlayerBoxes.at(humanPlayer).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Image);
				playerIcon = g_UInputMan.GetSchemeIcon(humanPlayer);
				if (playerIcon) {
					m_PlayerBoxes.at(humanPlayer).at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
				}
			}
		}
	} else if (clickedPlayer != PlayerColumns::PlayerCPU && clickedTeam != TeamRows::DisabledTeam && m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->GetDrawType() == GUICollectionBox::Image) {
		m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->SetDrawType(GUICollectionBox::Color);
		m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(clickedTeam)->SetDrawColor(CELL_BLUE);

		int cpuTeamCount = 0;
		for (int teamToCount = Activity::Teams::TeamOne; teamToCount < TeamRows::DisabledTeam; ++teamToCount) {
			if (m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(teamToCount)->GetDrawType() == GUICollectionBox::Image) {
				cpuTeamCount++;
			}
		}
		if (cpuTeamCount == 0) {
			m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(TeamRows::DisabledTeam)->SetDrawType(GUICollectionBox::Image);
			playerIcon = dynamic_cast<const Icon*>(g_PresetMan.GetEntityPreset("Icon", "Device CPU"));
			if (playerIcon) {
				m_PlayerBoxes.at(PlayerColumns::PlayerCPU).at(TeamRows::DisabledTeam)->SetDrawImage(new AllegroBitmap(playerIcon->GetBitmaps32()[0]));
			}
		}
	}
	g_GUISound.FocusChangeSound()->Play();
}

bool ScenarioActivityConfigGUI::HandleInputEvents() {
	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_CancelConfigButton) {
				g_GUISound.BackButtonPressSound()->Play();
				SetEnabled(false);
			} else if (guiEvent.GetControl() == m_StartGameButton) {
				// Make sure all players have known input devices if multimouse is enabled.
				g_GUISound.ButtonPressSound()->Play();
				StartGame();
				SetEnabled(false);
				return true;
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification) {
			if (guiEvent.GetControl() == m_ActivityDifficultySlider) {
				m_ActivityDifficultyLabel->SetText(" " + Activity::GetDifficultyString(m_ActivityDifficultySlider->GetValue()));
				if (!m_StartingGoldAdjustedManually) {
					UpdateStartingGoldSliderAndLabel();
				}
			} else if (guiEvent.GetControl() == m_StartingGoldSlider) {
				if (guiEvent.GetMsg() == GUISlider::Clicked) {
					m_StartingGoldAdjustedManually = true;
				}
				UpdateStartingGoldSliderAndLabel();
			} else if (guiEvent.GetMsg() == GUISlider::Changed) {
				for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; team++) {
					if (guiEvent.GetControl() == m_TeamAISkillSliders.at(team)) {
						m_TeamAISkillLabels.at(team)->SetText(Activity::GetAISkillString(m_TeamAISkillSliders.at(team)->GetValue()));
					}
				}
			}
		}
	}
	return false;
}

std::vector<int> ScenarioActivityConfigGUI::GetHumanPlayers() {
	std::vector<int> humanPlayers;
	for (int player = Players::PlayerOne; player < PlayerColumns::PlayerColumnCount; ++player) {
		if (!IsPlayerSlotActive(player)) {
			continue;
		}
		for (int team = Activity::Teams::TeamOne; team < TeamRows::DisabledTeam; ++team) {
			if (m_PlayerBoxes.at(player).at(team)->GetDrawType() == GUICollectionBox::Image) {
				if (player != PlayerColumns::PlayerCPU) {
					humanPlayers.push_back(player);
					break;
				}
			}
		}
	}
	return humanPlayers;
}

void ScenarioActivityConfigGUI::Draw() {
	m_GUIControlManager->Draw();
}
