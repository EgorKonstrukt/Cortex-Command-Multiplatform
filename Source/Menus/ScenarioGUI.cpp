#include "ScenarioGUI.h"

#include "WindowMan.h"
#include "FrameMan.h"
#include "PresetMan.h"
#include "ActivityMan.h"
#include "UInputMan.h"
#include "SettingsMan.h"
#include "ConsoleMan.h"

#include "GameActivity.h"
#include "Entity.h"
#include "Scene.h"
#include "TouchUI.h"

#include "GUI.h"
#include "AllegroBitmap.h"
#include "AllegroScreen.h"
#include "GUIInputWrapper.h"
#include "GUICollectionBox.h"
#include "GUIComboBox.h"
#include "GUIButton.h"
#include "GUILabel.h"
#include "GUIFont.h"

#ifdef __ANDROID__
#include <SDL3/SDL.h>
#endif

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RTE;

namespace {
	constexpr float kPlanetZoomMin = 0.72F;
	constexpr float kPlanetZoomMax = 2.6F;
	constexpr float kPlanetDefaultZoom = 1.0F;
} // namespace

void ScenarioGUI::Clear() {
	m_RootBoxMaxWidth = 0;

	m_UpdateResult = ScenarioMenuUpdateResult::NoEvent;

	m_ScenarioActivities.clear();
	m_SelectedActivity = nullptr;

	m_ActivityScenes = nullptr;
	m_SelectedScene = nullptr;
	m_HoveredScene = nullptr;

	m_PlanetCenter.Reset();
	m_PlanetRadius = 0;
	m_LineToSitePoints.clear();

	m_PlanetViewOffset.Reset();
	m_PlanetViewZoom = 1.0F;
	m_PlanetPanTarget.Reset();
	m_PlanetZoomTarget = 1.0F;
	m_PlanetPanVelocity.Reset();
	m_PlanetGestureActive = false;
	m_PlanetHintDismissed = false;
	m_TouchFrameTimer.Reset();
	m_ZoomInButton = nullptr;
	m_ZoomOutButton = nullptr;
	m_ZoomFitButton = nullptr;
	m_TouchHintLabel = nullptr;
	m_SceneCardTransition.Clear();
	m_ActivityPanelTransition.Clear();
	m_SceneCardBaseX = 0;
	m_SceneCardBaseY = 0;
	m_ActivityBaseX = 0;
	m_ActivityBaseY = 0;
	m_ActivityComboBaseX = 0;
	m_ActivityComboBaseY = 0;

#ifdef __ANDROID__
	m_PlanetTouches.clear();
	m_PinchActive = false;
	m_PrevPinchDistance = 0.0F;
	m_PrevPinchCentroid.Reset();
#endif
	m_LastEmptyTapTimeMs = 0;
	m_LastEmptyTapPos.Reset();

	m_DraggedBox = nullptr;
	m_PrevMousePos.Reset();

	m_BlinkTimer.Reset();
	m_ScenePreviewAnimTimer.Reset();

	m_DefaultScenePreview.Reset();
	m_DrawDefaultScenePreview = true;
}

void ScenarioGUI::Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
	m_GUIControlManager = std::make_unique<GUIControlManager>();
	RTEAssert(m_GUIControlManager->Create(guiScreen, guiInput, "Base.rte/GUIs/Skins/Menus", TouchUI::MenuSkin()), "Failed to create GUI Control Manager and load it from Base.rte/GUIs/Skins/Menus/MainMenuSubMenuSkin.ini");
	m_GUIControlManager->Load("Base.rte/GUIs/ScenarioGUI.ini");

	m_RootBoxMaxWidth = g_WindowMan.FullyCoversAllDisplays() ? g_WindowMan.GetPrimaryWindowDisplayWidth() / g_WindowMan.GetResMultiplier() : g_WindowMan.GetResX();

	m_RootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("root"));
	m_RootBox->Resize(m_RootBoxMaxWidth, g_WindowMan.GetResY());
	m_ActivityConfigBoxRootBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("ConfigRoot"));
	m_ActivityConfigBoxRootBox->Resize(m_RootBox->GetWidth(), m_RootBox->GetHeight());
	m_BackToMainButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("BackToMainButton"));
	m_BackToMainButton->SetPositionRel(m_RootBox->GetWidth() - m_BackToMainButton->GetWidth() - 16, m_RootBox->GetHeight() - m_BackToMainButton->GetHeight() - 22);
	m_ResumeButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonResume"));
	m_ResumeButton->SetPositionRel(m_RootBox->GetWidth() - m_ResumeButton->GetWidth() - 16, m_RootBox->GetHeight() - m_ResumeButton->GetHeight() - 47);

	m_SitePointNameLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelSceneNameOnPlanet"));

	CreateActivityInfoBox();
	CreateSceneInfoBox();

	m_ZoomInButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonZoomIn"));
	m_ZoomOutButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonZoomOut"));
	m_ZoomFitButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonZoomFit"));
	m_TouchHintLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelTouchHint"));
	ApplyTouchLayout();

	// Construct the Activity config box only after ApplyTouchLayout() has positioned the config root containers: its constructor calls LayoutTouchConfig(),
	// which lays out children using absolute TouchUI coordinates. Constructing it before ApplyTouchLayout() shifts the config root a second time,
	// pushing the rightmost AI Skill sliders and the Start Game button outside the root hit/clip rect.
	m_ActivityConfigBox = std::make_unique<ScenarioActivityConfigGUI>(m_GUIControlManager.get());
}

void ScenarioGUI::ApplyTouchLayout() {
	if (!m_RootBox || !m_GUIControlManager) {
		return;
	}
	const int rootX = TouchUI::X(0.0F);
	const int rootY = TouchUI::Y(0.0F);
	m_RootBox->SetPositionAbs(rootX, rootY, true);
	m_RootBox->Resize(TouchUI::S(960.0F), TouchUI::S(600.0F));
	m_ActivityConfigBoxRootBox->SetPositionAbs(rootX, rootY, true);
	m_ActivityConfigBoxRootBox->Resize(TouchUI::S(960.0F), TouchUI::S(600.0F));

	auto place = [&](GUIControl* control, float x, float y, float w, float h) {
		if (control) {
			control->Move(TouchUI::X(x), TouchUI::Y(y));
			control->Resize(TouchUI::S(w), TouchUI::S(h));
		}
	};

	// Navigation buttons: compact stack in the top-right corner so the planet owns the center of the screen.
	place(m_BackToMainButton, 756.0F, 12.0F, 190.0F, 46.0F);
	m_BackToMainButton->SetText("Main Menu");
	place(m_ResumeButton, 756.0F, 64.0F, 190.0F, 46.0F);
	m_ResumeButton->SetText("Resume");

	// Activity selector card (top-left).
	place(m_ActivityInfoBox, 16.0F, 10.0F, 444.0F, 212.0F);
	if (GUILabel* titleLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelActivityInfoTitle"))) {
		place(titleLabel, 28.0F, 16.0F, 420.0F, 28.0F);
		titleLabel->SetText("SELECT ACTIVITY");
		titleLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchLarge.png"));
		titleLabel->SetHAlignment(GUIFont::Left);
	}
	place(m_ActivitySelectComboBox, 28.0F, 46.0F, 420.0F, 44.0F);
	m_ActivitySelectComboBox->SetDropHeight(TouchUI::S(330.0F));
	place(m_ActivityDescriptionLabel, 28.0F, 100.0F, 420.0F, 104.0F);
	m_ActivityDescriptionLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));

	// Scene info card (bottom-left, only visible after selecting a site).
	place(m_SceneInfoBox, 16.0F, 364.0F, 520.0F, 224.0F);
	place(m_SceneNameLabel, 30.0F, 372.0F, 440.0F, 36.0F);
	m_SceneNameLabel->SetHAlignment(GUIFont::Left);
	m_SceneNameLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchLarge.png"));
	place(m_SceneBoxCloseButton, 484.0F, 372.0F, 38.0F, 36.0F);
	m_SceneBoxCloseButton->SetText("X");
	if (GUICollectionBox* previewFrame = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxScenePreviewFrame"))) {
		place(previewFrame, 30.0F, 416.0F, 170.0F, 80.0F);
	}
	place(m_ScenePreviewImageBox, 33.0F, 419.0F, 164.0F, 74.0F);
	place(m_SceneDescriptionLabel, 214.0F, 412.0F, 308.0F, 106.0F);
	m_SceneDescriptionLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	m_SceneDescriptionLabel->SetHAlignment(GUIFont::Left);
	m_SceneDescriptionLabel->SetVAlignment(GUIFont::Top);
	place(m_StartActivityConfigButton, 126.0F, 526.0F, 300.0F, 50.0F);
	m_StartActivityConfigButton->SetText("START HERE");

	// Planet zoom controls along the right edge.
	if (m_ZoomInButton) {
		place(m_ZoomInButton, 886.0F, 386.0F, 60.0F, 52.0F);
		m_ZoomInButton->SetText("+");
		m_ZoomInButton->SetVisible(true);
	}
	if (m_ZoomOutButton) {
		place(m_ZoomOutButton, 886.0F, 446.0F, 60.0F, 52.0F);
		m_ZoomOutButton->SetText("-");
		m_ZoomOutButton->SetVisible(true);
	}
	if (m_ZoomFitButton) {
		place(m_ZoomFitButton, 886.0F, 506.0F, 60.0F, 52.0F);
		m_ZoomFitButton->SetText("FIT");
		m_ZoomFitButton->SetVisible(true);
	}
	if (m_TouchHintLabel) {
		place(m_TouchHintLabel, 16.0F, 228.0F, 444.0F, 60.0F);
		m_TouchHintLabel->SetText(UI::IsTouchInterface() ? "Drag to pan  |  Pinch to zoom\nTap a site to select  |  +/- or FIT to zoom"
		                                                 : "Drag to pan  |  Mouse wheel to zoom\nClick a site to select  |  +/- or FIT to zoom");
		m_TouchHintLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
		m_TouchHintLabel->SetHAlignment(GUIFont::Centre);
		m_TouchHintLabel->SetVAlignment(GUIFont::Middle);
		m_TouchHintLabel->SetVisible(true);
	}

	if (m_SitePointNameLabel) {
		m_SitePointNameLabel->Resize(TouchUI::S(300.0F), TouchUI::S(32.0F));
		m_SitePointNameLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
		m_SitePointNameLabel->SetVisible(false);
	}
	m_DefaultScenePreview.SetPos(Vector(static_cast<float>(m_ScenePreviewImageBox->GetXPos() + (m_ScenePreviewImageBox->GetWidth() / 2)), static_cast<float>(m_ScenePreviewImageBox->GetYPos() + (m_ScenePreviewImageBox->GetHeight() / 2))));

	// Remember resting positions for procedural group transitions (panel/card slide in and out).
	m_ActivityBaseX = m_ActivityInfoBox->GetXPos();
	m_ActivityBaseY = m_ActivityInfoBox->GetYPos();
	m_ActivityComboBaseX = m_ActivitySelectComboBox->GetXPos();
	m_ActivityComboBaseY = m_ActivitySelectComboBox->GetYPos();
	m_SceneCardBaseX = m_SceneInfoBox->GetXPos();
	m_SceneCardBaseY = m_SceneInfoBox->GetYPos();
	m_ActivityPanelTransition.Clear();
	m_SceneCardTransition.Clear();
	m_SceneInfoBox->SetVisible(false);
}

void ScenarioGUI::CreateActivityInfoBox() {
	m_ActivityInfoBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxActivityInfo"));
	m_ActivityInfoBox->SetPositionRel(16, 16);
	m_ActivitySelectComboBox = dynamic_cast<GUIComboBox*>(m_GUIControlManager->GetControl("ComboBoxActivitySelect"));
	m_ActivitySelectComboBox->Move(m_ActivityInfoBox->GetXPos() + 8, m_ActivityInfoBox->GetYPos() + 25);
	m_ActivityDescriptionLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelActivityDescription"));
	m_ActivityDescriptionLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
}

void ScenarioGUI::CreateSceneInfoBox() {
	m_SceneInfoBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxSceneInfo"));
	m_SceneInfoBox->SetPositionRel(m_RootBox->GetWidth() - m_SceneInfoBox->GetWidth() - 16, 16);
	m_SceneBoxCloseButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonCloseSceneBox"));
	m_SceneNameLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelSceneName"));
	m_SceneDescriptionLabel = dynamic_cast<GUILabel*>(m_GUIControlManager->GetControl("LabelSceneDescription"));
	m_SceneDescriptionLabel->SetFont(m_GUIControlManager->GetSkin()->GetFont("FontTouchSmall.png"));
	m_ScenePreviewImageBox = dynamic_cast<GUICollectionBox*>(m_GUIControlManager->GetControl("CollectionBoxScenePreview"));
	m_StartActivityConfigButton = dynamic_cast<GUIButton*>(m_GUIControlManager->GetControl("ButtonStartActivityConfig"));

	m_DefaultScenePreview.Create(ContentFile("Base.rte/GUIs/DefaultPreview.png"), 5);
	m_DefaultScenePreview.SetSpriteAnimMode(SpriteAnimMode::ALWAYSLOOP);
	m_DefaultScenePreview.SetSpriteAnimDuration(200);
	m_DefaultScenePreview.SetPos(Vector(static_cast<float>(m_ScenePreviewImageBox->GetXPos() + (m_ScenePreviewImageBox->GetWidth() / 2)), static_cast<float>(m_ScenePreviewImageBox->GetYPos() + (m_ScenePreviewImageBox->GetHeight() / 2))));

	m_ScenePreviewBitmap = std::make_unique<AllegroBitmap>();
	m_ScenePreviewBitmap->Create(c_ScenePreviewWidth, c_ScenePreviewHeight, 32);
}

void ScenarioGUI::SetEnabled(const Vector& center, float radius) {
	bool centerChanged = (center != m_PlanetCenter);
	m_PlanetCenter = center;
	m_PlanetRadius = radius;
	ResetPlanetView();
	if (centerChanged) {
		CalculateLinesToSitePoint();
	}

	FetchActivitiesAndScenesLists();

	// Slide the activity selector card (and its root-level combo box) in when the scenario screen opens.
	if (m_ActivityInfoBox && m_ActivityInfoBox->GetVisible()) {
		m_ActivityPanelTransition.Clear();
		m_ActivityPanelTransition.Add(m_ActivityInfoBox, m_ActivityBaseX, m_ActivityBaseY, 0.0F);
		m_ActivityPanelTransition.Add(m_ActivitySelectComboBox, m_ActivityComboBaseX, m_ActivityComboBaseY, 0.04F);
		m_ActivityPanelTransition.StartShow(Vector(-34.0F, 0.0F), 0.30F, true);
	}

	// Only show the resume button if the current Activity is a GameActivity. Editor or Multiplayer Activities are resumed from the main menu, so the resume button shouldn't show for them.
	const GameActivity* currentActivity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
	m_ResumeButton->SetVisible(currentActivity && (currentActivity->GetActivityState() == Activity::Running || currentActivity->GetActivityState() == Activity::Editing));

	m_ActivityInfoBox->SetVisible(true);

	m_ScenePreviewAnimTimer.Reset();
}

void ScenarioGUI::SetDraggedBox(int mouseX, int mouseY) {
	// The unified layout keeps info panels fixed; dragging on the planet stage pans the planet view instead.
	m_DraggedBox = nullptr;
}

void ScenarioGUI::SetSelectedActivity(const Activity* newSelectedActivity) {
	m_SelectedActivity = newSelectedActivity;
	m_ActivityScenes = nullptr;

	if (m_SelectedActivity) {
		for (auto& [activity, sceneList]: m_ScenarioActivities) {
			if (activity == m_SelectedActivity) {
				m_ActivityScenes = &sceneList;
				break;
			}
		}
		// Keep the activity card compact: show the activity's own description plus one short hint line.
		std::string compactDescription = m_SelectedActivity->GetDescription();
		const size_t paragraphBreak = compactDescription.find("\n\n");
		if (paragraphBreak != std::string::npos) {
			compactDescription.erase(paragraphBreak);
		}
		if (m_ActivityScenes && m_ActivityScenes->size() == 1) {
			compactDescription += "\n\nThe site for this activity is already selected.";
		} else if (m_ActivityScenes && m_ActivityScenes->size() > 1) {
			compactDescription += UI::IsTouchInterface() ? "\n\nTap a site on the planet to select it." : "\n\nClick a site on the planet to select it.";
		} else {
			compactDescription += "\n\nNo compatible sites for this activity.";
		}
		m_ActivityDescriptionLabel->SetText(compactDescription);
		SetSelectedScene((m_ActivityScenes && m_ActivityScenes->size() == 1) ? m_ActivityScenes->front() : nullptr);
	} else {
		m_ActivityDescriptionLabel->SetText("No Activity selected.");
	}
}

void ScenarioGUI::SetSelectedScene(Scene* newSelectedScene) {
	const bool sceneCardWasVisible = m_SceneInfoBox->GetVisible() && !m_SceneCardTransition.IsHiding();
	m_SelectedScene = newSelectedScene;
	if (m_SelectedScene) {
		m_SceneInfoBox->SetVisible(true);

		if (BITMAP* preview = m_SelectedScene->GetPreviewBitmap()) {
			clear_to_color(m_ScenePreviewBitmap->GetBitmap(), ColorKeys::g_MaskColor);
			draw_sprite(m_ScenePreviewBitmap->GetBitmap(), preview, 0, 0);
			m_ScenePreviewImageBox->SetDrawImage(new AllegroBitmap(m_ScenePreviewBitmap->GetBitmap()));
			m_DrawDefaultScenePreview = false;
		} else {
			m_DrawDefaultScenePreview = true;
		}

		m_SceneNameLabel->SetText(m_SelectedScene->GetPresetName());

		Vector sceneSizeMeters = m_SelectedScene->GetDimensions() / c_PPM;
		std::string sceneDimensions = "Site Dimensions: " + std::to_string(sceneSizeMeters.GetFloorIntX()) + " x " + std::to_string(sceneSizeMeters.GetFloorIntY()) + " meters";

		m_SceneDescriptionLabel->SetText(m_SelectedScene->GetDescription() + "\n\n" + sceneDimensions);

		ShowSceneCardAnimated(sceneCardWasVisible);
		CalculateLinesToSitePoint();
	} else {
		HideSceneCardAnimated();
		m_LineToSitePoints.clear();
	}
}

void ScenarioGUI::ShowSceneCardAnimated(bool alreadyVisible) {
	if (!m_SceneInfoBox) {
		return;
	}
	// Pick the incoming side based on which half of the planet the selected site is on, so the card always sweeps
	// across from the opposite side (and alternating site taps alternate left/right entrances).
	float direction = -1.0F;
	if (m_SelectedScene) {
		const Vector sitePos = GetSiteScreenPos(m_SelectedScene);
		direction = sitePos.GetX() >= static_cast<float>(g_WindowMan.GetResX()) * 0.5F ? -1.0F : 1.0F;
	}
	m_SceneCardTransition.Clear();
	m_SceneCardTransition.Add(m_SceneInfoBox, m_SceneCardBaseX, m_SceneCardBaseY, 0.0F);
	m_SceneCardTransition.StartShow(Vector((alreadyVisible ? 10.0F : 38.0F) * direction, 0.0F), alreadyVisible ? 0.18F : 0.30F, true);
}

void ScenarioGUI::HideSceneCardAnimated() {
	if (!m_SceneInfoBox) {
		return;
	}
	if (!m_SceneInfoBox->GetVisible()) {
		m_SceneCardTransition.Clear();
		return;
	}
	m_SceneCardTransition.Clear();
	m_SceneCardTransition.Add(m_SceneInfoBox, m_SceneCardBaseX, m_SceneCardBaseY, 0.0F);
	m_SceneCardTransition.StartHide(Vector(-34.0F, 0.0F), 0.14F, [this]() {
		if (!m_SelectedScene && m_SceneInfoBox) {
			m_SceneInfoBox->SetVisible(false);
			m_SceneInfoBox->Move(m_SceneCardBaseX, m_SceneCardBaseY);
		}
	});
}

void ScenarioGUI::UpdateGroupAnimations(float deltaTime) {
	if (m_ActivityPanelTransition.IsActive()) {
		m_ActivityPanelTransition.Update(deltaTime);
	}
	if (!m_SceneCardTransition.IsActive() && !m_SceneCardTransition.IsShowing()) {
		m_SceneCardTransition.Update(deltaTime);
	} else {
		m_SceneCardTransition.Update(deltaTime);
		if (m_SceneInfoBox && m_SceneInfoBox->GetVisible() && m_DrawDefaultScenePreview && m_ScenePreviewImageBox) {
			m_DefaultScenePreview.SetPos(Vector(static_cast<float>(m_ScenePreviewImageBox->GetXPos() + (m_ScenePreviewImageBox->GetWidth() / 2)),
			                                    static_cast<float>(m_ScenePreviewImageBox->GetYPos() + (m_ScenePreviewImageBox->GetHeight() / 2))));
		}
	}
}

void ScenarioGUI::DragBox(int mouseX, int mouseY) {
	if (m_DraggedBox) {
		m_DraggedBox->MoveRelative(mouseX - m_PrevMousePos.GetFloorIntX(), mouseY - m_PrevMousePos.GetFloorIntY());
		m_DraggedBox->SetPositionAbs(std::clamp(m_DraggedBox->GetXPos(), 0, m_RootBox->GetWidth() - m_DraggedBox->GetWidth()), std::clamp(m_DraggedBox->GetYPos(), 0, m_RootBox->GetHeight() - m_DraggedBox->GetHeight()));
		if (m_DraggedBox == m_ActivityInfoBox) {
			// The Activity ComboBox isn't a child of the Activity info box (dirty hack to allow the drop-down list to extend beyond the parent box bounds without clipping) so we need to move as well.
			m_ActivitySelectComboBox->Move(m_ActivityInfoBox->GetXPos() + 8, m_ActivityInfoBox->GetYPos() + 25);
		} else if (m_DraggedBox == m_SceneInfoBox) {
			// The default preview "bitmap" isn't actually a bitmap and isn't a child of the Scene info box so we need to move it as well.
			m_DefaultScenePreview.SetPos(Vector(static_cast<float>(m_ScenePreviewImageBox->GetXPos() + (m_ScenePreviewImageBox->GetWidth() / 2)), static_cast<float>(m_ScenePreviewImageBox->GetYPos() + (m_ScenePreviewImageBox->GetHeight() / 2))));
			CalculateLinesToSitePoint();
		}
	}
}

void ScenarioGUI::FetchActivitiesAndScenesLists() {
	int prevSelectedActivityIndex = m_ActivitySelectComboBox->GetSelectedIndex();
	Scene* prevSelectedScene = m_SelectedScene;

	m_ActivitySelectComboBox->ClearList();
	m_ScenarioActivities.clear();
	m_ActivityScenes = nullptr;

	std::list<Entity*> presetList;
	g_PresetMan.GetAllOfType(presetList, "Scene");
	std::vector<Scene*> filteredScenes;
	for (Entity* presetEntity: presetList) {
		Scene* presetScene = dynamic_cast<Scene*>(presetEntity);
		if (presetScene && !presetScene->GetLocation().IsZero() && !presetScene->IsMetagameInternal() && !presetScene->IsSavedGameInternal() && (presetScene->GetMetasceneParent().empty() || g_SettingsMan.ShowMetascenes())) {
			filteredScenes.emplace_back(presetScene);
		}
	}
	AdjustSitePointOffsetsOnPlanet(filteredScenes);

	// The Scene that was selected may not be listed anymore, in which case there's no selection to go back to.
	if (!m_SiteOffsets.contains(prevSelectedScene)) {
		prevSelectedScene = nullptr;
	}

	presetList.clear();
	g_PresetMan.GetAllOfType(presetList, "Activity");
	int index = 0;
	for (Entity* presetEntity: presetList) {
		if (GameActivity* presetActivity = dynamic_cast<GameActivity*>(presetEntity); presetActivity && presetActivity->GetShowInMenus()) {
			std::pair<Activity*, std::vector<Scene*>> activityAndCompatibleScenes(presetActivity, std::vector<Scene*>());
			for (Scene* filteredScene: filteredScenes) {
				if (presetActivity->SceneIsCompatible(filteredScene)) {
					activityAndCompatibleScenes.second.emplace_back(filteredScene);
				}
			}
			m_ScenarioActivities.insert(activityAndCompatibleScenes);
			// Add to the activity selection ComboBox and attach the activity pointer, not passing in ownership.
			m_ActivitySelectComboBox->AddItem(presetActivity->GetPresetName(), "", nullptr, presetActivity);

			if (prevSelectedActivityIndex < 0 && presetActivity->GetPresetName() == "Tutorial Mission") {
				prevSelectedActivityIndex = index;
				prevSelectedScene = nullptr;
			}
			index++;
		}
	}
	if (prevSelectedActivityIndex >= 0) {
		m_ActivitySelectComboBox->SetSelectedIndex(prevSelectedActivityIndex);
		SetSelectedActivity(dynamic_cast<const Activity*>(m_ActivitySelectComboBox->GetSelectedItem()->m_pEntity));
		if (prevSelectedScene) {
			SetSelectedScene(prevSelectedScene);
		}
	}
}

void ScenarioGUI::AdjustSitePointOffsetsOnPlanet(const std::vector<Scene*>& sceneList) {
	// The offsets live here rather than on the Scenes, which are presets shared with everything else and shouldn't be changed by laying out this menu.
	m_SiteOffsets.clear();

	// For each scene, if it could be on screen in some reasonable resolution, make sure it winds up on screen in all resolutions!
	// Scenes with large location values are probably meant not to appear on screen, so don't make them.
	// Scenes with positions that could wind up on a common display are probably meant to show always.
	int halfMaxScreenWidth(g_WindowMan.GetMaxResX() / 2);
	int halfMaxScreenHeight(g_WindowMan.GetMaxResY() / 2);
	int halfScreenWidth(g_WindowMan.GetResX() / 2);
	int halfScreenHeight(g_WindowMan.GetResY() / 2);

	for (Scene* sceneListEntry: sceneList) {
		Vector sceneLocation(sceneListEntry->GetLocation());
		Vector& sceneOffset = m_SiteOffsets[sceneListEntry]; // Every Scene gets an entry, zero unless moved below.

		if (std::abs(sceneLocation.m_X) < halfMaxScreenWidth && std::abs(sceneLocation.m_Y) < halfMaxScreenHeight) {
			if (sceneLocation.m_X < -halfScreenWidth + 20) {
				sceneOffset.m_X = -halfScreenWidth + 20 - sceneLocation.m_X;
			} else if (sceneLocation.m_X > halfScreenWidth - 20) {
				sceneOffset.m_X = halfScreenWidth - 20 - sceneLocation.m_X;
			}

			if (sceneLocation.m_Y < -halfScreenHeight + 20) {
				sceneOffset.m_Y = -halfScreenHeight + 20 - sceneLocation.m_Y;
			} else if (sceneLocation.m_Y > halfScreenHeight - 20) {
				sceneOffset.m_Y = halfScreenHeight - 20 - sceneLocation.m_Y;
			}
		}
	}

	// Give a good few shots at pushing scenes away from each other. Unified markers are larger than old desktop dots.
	const float requiredDistance = UI::IsTouchInterface() ? 22.0F : 16.0F;
	bool foundOverlap(true);
	short iterations(0);

	while (foundOverlap && ++iterations <= 256) {
		foundOverlap = false;

		for (Scene* sceneToReposition: sceneList) {
			Vector forceAccrued(0, 0);
			Vector currentOffset(m_SiteOffsets.at(sceneToReposition));
			Vector currentPosition(sceneToReposition->GetLocation() + currentOffset);

			for (const Scene* referenceScene: sceneList) {
				if (sceneToReposition != referenceScene) {
					Vector referencePosition(referenceScene->GetLocation() + m_SiteOffsets.at(referenceScene));
					Vector distanceToReference(referencePosition - currentPosition);

					if (distanceToReference.MagnitudeIsLessThan(requiredDistance)) {
						// If we're within pushing distance, push slightly harder than necessary every time.
						distanceToReference.SetMagnitude(distanceToReference.GetMagnitude() + 1.0F);

						// If we're on top of another, push in a "pseudo random" direction.
						// Not actually at all random, but does keep things fairly predictable.
						if (distanceToReference.XIsZero() || distanceToReference.YIsZero()) {
							distanceToReference.RadRotate(iterations);
						}

						forceAccrued -= distanceToReference / 2.0F;
						foundOverlap = true;
					}
				}
			}

			// Update current position and then modify force accrued further to keep ourselves on screen.
			currentPosition += forceAccrued;

			if (currentPosition.m_X < -halfScreenWidth + 20) {
				forceAccrued.m_X += -halfScreenWidth + 20 - currentPosition.m_X;
			} else if (currentPosition.m_X > halfScreenWidth - 20) {
				forceAccrued.m_X += halfScreenWidth - 20 - currentPosition.m_X;
			}

			if (currentPosition.m_Y < -halfScreenHeight + 20) {
				forceAccrued.m_Y += -halfScreenHeight + 20 - currentPosition.m_Y;
			} else if (currentPosition.m_Y > halfScreenHeight - 20) {
				forceAccrued.m_Y += halfScreenHeight - 20 - currentPosition.m_Y;
			}

			m_SiteOffsets[sceneToReposition] = currentOffset + forceAccrued;
		}
	}
}

Vector ScenarioGUI::GetSiteScreenPos(const Scene* scene) const {
	return m_PlanetCenter + m_PlanetViewOffset + (scene->GetLocation() + m_SiteOffsets.at(scene)) * m_PlanetViewZoom;
}

Scene* ScenarioGUI::FindSiteAt(const Vector& pos, float hitRadius) const {
	if (!m_ActivityScenes) {
		return nullptr;
	}
	Scene* candidateScene = nullptr;
	float sqrShortestDistance = hitRadius * hitRadius;
	for (Scene* activityScene: *m_ActivityScenes) {
		const float sqrDistance = (GetSiteScreenPos(activityScene) - pos).GetSqrMagnitude();
		if (sqrDistance < sqrShortestDistance) {
			sqrShortestDistance = sqrDistance;
			candidateScene = activityScene;
		}
	}
	return candidateScene;
}

void ScenarioGUI::CalculateLinesToSitePoint() {
	m_LineToSitePoints.clear();
	if (!m_SelectedScene) {
		return;
	}

	Vector sitePos = GetSiteScreenPos(m_SelectedScene);
	if (m_SceneInfoBox->PointInside(sitePos.GetFloorIntX(), sitePos.GetFloorIntY())) {
		return;
	}

	const int halfBoxHeight = m_SceneInfoBox->GetHeight() / 2;
	const Vector sceneBoxCenter(static_cast<float>(m_SceneInfoBox->GetXPos() + (m_SceneInfoBox->GetWidth() / 2)), static_cast<float>(m_SceneInfoBox->GetYPos() + halfBoxHeight));

	// Unified layout: draw a clean straight leader from the card edge nearest the site.
	const float halfBoxWidth = static_cast<float>(m_SceneInfoBox->GetWidth()) / 2.0F;
	const Vector delta = sitePos - sceneBoxCenter;
	const float absX = std::fabs(delta.GetX());
	const float absY = std::fabs(delta.GetY());
	const float tx = absX > 0.001F ? halfBoxWidth / absX : std::numeric_limits<float>::max();
	const float ty = absY > 0.001F ? static_cast<float>(halfBoxHeight) / absY : std::numeric_limits<float>::max();
	const float exitT = std::min(tx, ty);
	const Vector edgePoint = sceneBoxCenter + delta * exitT;
	m_LineToSitePoints.emplace_back(edgePoint);
	m_LineToSitePoints.emplace_back(sitePos);
}

void ScenarioGUI::ResetPlanetView() {
	const Vector defaultCenter(static_cast<float>(TouchUI::X(662.0F)), static_cast<float>(TouchUI::Y(334.0F)));
	m_PlanetPanTarget = defaultCenter - m_PlanetCenter;
	// The planet scales together with the unified layout so desktop stays compact and Android remains touch-sized.
	m_PlanetZoomTarget = UI::IsTouchInterface() ? kPlanetDefaultZoom : std::clamp(UI::Scale(), 0.45F, 1.0F);
	m_PlanetViewOffset = m_PlanetPanTarget;
	m_PlanetViewZoom = m_PlanetZoomTarget;
	m_PlanetPanVelocity.Reset();
#ifdef __ANDROID__
	m_PlanetTouches.clear();
	m_PinchActive = false;
#endif
	m_LastEmptyTapTimeMs = 0;
	m_PlanetHintDismissed = false;
	m_PlanetGestureActive = false;
	m_DesktopDragging = false;
	m_DesktopDragMoved = false;
	m_DesktopPrevMouse.Reset();
	m_TouchFrameTimer.Reset();
	ClampPlanetView();
}

void ScenarioGUI::ClampPlanetView() {
	m_PlanetViewZoom = std::clamp(m_PlanetViewZoom, kPlanetZoomMin, kPlanetZoomMax);
	const float screenW = static_cast<float>(g_WindowMan.GetResX());
	const float screenH = static_cast<float>(g_WindowMan.GetResY());
	const float minOffsetX = screenW * 0.10F - m_PlanetCenter.GetX();
	const float maxOffsetX = screenW * 0.90F - m_PlanetCenter.GetX();
	const float minOffsetY = screenH * 0.12F - m_PlanetCenter.GetY();
	const float maxOffsetY = screenH * 0.92F - m_PlanetCenter.GetY();
	m_PlanetViewOffset.SetX(std::clamp(m_PlanetViewOffset.GetX(), minOffsetX, maxOffsetX));
	m_PlanetViewOffset.SetY(std::clamp(m_PlanetViewOffset.GetY(), minOffsetY, maxOffsetY));
}

#ifdef __ANDROID__
Vector ScenarioGUI::TouchToLogical(float windowX, float windowY) const {
	return g_WindowMan.WindowToGamePosition(Vector(windowX, windowY));
}
#endif

bool ScenarioGUI::IsTouchOnPlanetStage(const Vector& pos) const {
	if (!m_RootBox || !m_RootBox->GetVisible() || m_ActivityConfigBox->IsEnabled() || m_ActivitySelectComboBox->IsDropped()) {
		return false;
	}
	const int x = pos.GetFloorIntX();
	const int y = pos.GetFloorIntY();
	auto insideRect = [x, y](GUIControl* control) {
		if (!control || !control->GetVisible()) {
			return false;
		}
		int controlX = 0;
		int controlY = 0;
		int controlW = 0;
		int controlH = 0;
		control->GetControlRect(&controlX, &controlY, &controlW, &controlH);
		return x >= controlX && y >= controlY && x < controlX + controlW && y < controlY + controlH;
	};
	if (insideRect(m_ActivityInfoBox) || insideRect(m_SceneInfoBox) || insideRect(m_ActivitySelectComboBox)) {
		return false;
	}
	return !insideRect(m_BackToMainButton) && !insideRect(m_ResumeButton) && !insideRect(m_ZoomInButton) && !insideRect(m_ZoomOutButton) && !insideRect(m_ZoomFitButton);
}

bool ScenarioGUI::SelectSiteAt(const Vector& pos) {
	Scene* candidate = FindSiteAt(pos, 28.0F * TouchUI::Scale());
	if (candidate) {
		g_GUISound.ItemChangeSound()->Play();
		SetSelectedScene(candidate);
		return true;
	}
	return false;
}

void ScenarioGUI::ZoomPlanetAround(float factor, const Vector& focalPoint) {
	const float targetZoom = std::clamp(m_PlanetZoomTarget * factor, kPlanetZoomMin, kPlanetZoomMax);
	// Keep the planet-space point under the focal position anchored while zooming.
	const Vector localPoint = (focalPoint - m_PlanetCenter - m_PlanetViewOffset) / std::max(0.05F, m_PlanetViewZoom);
	Vector targetPan = focalPoint - m_PlanetCenter - localPoint * targetZoom;
	const float screenW = static_cast<float>(g_WindowMan.GetResX());
	const float screenH = static_cast<float>(g_WindowMan.GetResY());
	targetPan.SetX(std::clamp(targetPan.GetX(), screenW * 0.10F - m_PlanetCenter.GetX(), screenW * 0.90F - m_PlanetCenter.GetX()));
	targetPan.SetY(std::clamp(targetPan.GetY(), screenH * 0.12F - m_PlanetCenter.GetY(), screenH * 0.92F - m_PlanetCenter.GetY()));
	m_PlanetZoomTarget = targetZoom;
	m_PlanetPanTarget = targetPan;
	m_PlanetPanVelocity.Reset();
}

void ScenarioGUI::ResetPlanetViewAnimated() {
	const Vector defaultCenter(static_cast<float>(TouchUI::X(662.0F)), static_cast<float>(TouchUI::Y(334.0F)));
	m_PlanetPanTarget = defaultCenter - m_PlanetCenter;
	m_PlanetZoomTarget = kPlanetDefaultZoom;
	m_PlanetPanVelocity.Reset();
	m_PlanetHintDismissed = true;
}

void ScenarioGUI::HandlePlanetTap(const Vector& pos) {
	m_PlanetHintDismissed = true;
	if (SelectSiteAt(pos)) {
		m_LastEmptyTapTimeMs = 0;
		return;
	}
	const uint64_t now = static_cast<uint64_t>(UIAnimation::NowSeconds() * 1000.0);
	const float doubleTapDistance = 52.0F * TouchUI::Scale();
	const bool isDoubleTap = m_LastEmptyTapTimeMs > 0 && (now - m_LastEmptyTapTimeMs) <= 340 && (pos - m_LastEmptyTapPos).GetMagnitude() <= doubleTapDistance;
	if (isDoubleTap) {
		// Double-tapping an empty spot toggles a comfortable zoom step around that point.
		if (m_PlanetZoomTarget > 1.5F) {
			ResetPlanetViewAnimated();
		} else {
			ZoomPlanetAround(1.9F / std::max(0.5F, m_PlanetZoomTarget), pos);
		}
		m_LastEmptyTapTimeMs = 0;
	} else {
		m_LastEmptyTapTimeMs = now;
		m_LastEmptyTapPos = pos;
	}
}

#ifdef __ANDROID__
void ScenarioGUI::UpdatePlanetTouchGestures(float deltaTime) {
	struct RawTouch {
		uint64_t m_ID{0};
		Vector m_Pos;
	};
	std::vector<RawTouch> rawTouches;
	const int touchCount = g_UInputMan.GetActiveTouchCount();
	for (int i = 0; i < touchCount; ++i) {
		uint64_t id = 0;
		float windowX = 0.0F;
		float windowY = 0.0F;
		if (g_UInputMan.GetActiveTouchInfo(i, id, windowX, windowY)) {
			rawTouches.push_back(RawTouch{id, TouchToLogical(windowX, windowY)});
		}
	}

	const uint64_t now = SDL_GetTicks();
	const float slop = 12.0F * TouchUI::Scale();

	// Update existing touches and register new ones. m_PrevPos holds last frame's position for drag deltas.
	for (const RawTouch& raw: rawTouches) {
		PlanetTouchState* existing = nullptr;
		for (PlanetTouchState& state: m_PlanetTouches) {
			if (state.m_ID == raw.m_ID) {
				existing = &state;
				break;
			}
		}
		if (!existing) {
			PlanetTouchState state;
			state.m_ID = raw.m_ID;
			state.m_StartPos = raw.m_Pos;
			state.m_LastPos = raw.m_Pos;
			state.m_PrevPos = raw.m_Pos;
			state.m_StartTimeMs = now;
			state.m_OnPlanet = IsTouchOnPlanetStage(raw.m_Pos);
			m_PlanetTouches.push_back(state);
		} else {
			existing->m_PrevPos = existing->m_LastPos;
			existing->m_LastPos = raw.m_Pos;
			if ((raw.m_Pos - existing->m_StartPos).GetMagnitude() > slop) {
				existing->m_Moved = true;
			}
		}
	}

	// Remove touches that lifted, remembering them so taps/flings can be handled below.
	std::vector<PlanetTouchState> releasedTouches;
	for (auto it = m_PlanetTouches.begin(); it != m_PlanetTouches.end();) {
		bool stillActive = false;
		for (const RawTouch& raw: rawTouches) {
			if (raw.m_ID == it->m_ID) {
				stillActive = true;
				break;
			}
		}
		if (stillActive) {
			++it;
		} else {
			releasedTouches.push_back(*it);
			it = m_PlanetTouches.erase(it);
		}
	}

	// Collect active fingers that started on the planet stage.
	std::vector<PlanetTouchState*> stageTouches;
	for (PlanetTouchState& state: m_PlanetTouches) {
		if (state.m_OnPlanet) {
			stageTouches.push_back(&state);
		}
	}

	m_PlanetGestureActive = false;

	if (stageTouches.size() >= 2) {
		PlanetTouchState* first = stageTouches[0];
		PlanetTouchState* second = stageTouches[1];
		const Vector centroid = (first->m_LastPos + second->m_LastPos) * 0.5F;
		const float distance = (second->m_LastPos - first->m_LastPos).GetMagnitude();
		for (PlanetTouchState* touch: stageTouches) {
			touch->m_SuppressTap = true;
		}
		m_PlanetGestureActive = true;
		m_PlanetHintDismissed = true;
		m_PlanetPanVelocity.Reset();

		if (!m_PinchActive) {
			m_PinchActive = true;
			m_PrevPinchDistance = distance;
			m_PrevPinchCentroid = centroid;
		} else {
			const float oldZoom = std::max(0.05F, m_PlanetViewZoom);
			const float zoomFactor = (m_PrevPinchDistance > 1.0F && distance > 1.0F) ? (distance / m_PrevPinchDistance) : 1.0F;
			const float newZoom = std::clamp(oldZoom * zoomFactor, kPlanetZoomMin, kPlanetZoomMax);
			// The planet-space point under the previous centroid stays under the current centroid while zooming and panning.
			const Vector localPoint = (m_PrevPinchCentroid - m_PlanetCenter - m_PlanetViewOffset) / oldZoom;
			const Vector newPan = centroid - m_PlanetCenter - localPoint * newZoom;
			m_PlanetViewZoom = newZoom;
			m_PlanetViewOffset = newPan;
			ClampPlanetView();
			m_PlanetPanTarget = m_PlanetViewOffset;
			m_PlanetZoomTarget = m_PlanetViewZoom;
			m_PrevPinchDistance = distance;
			m_PrevPinchCentroid = centroid;
		}
	} else if (stageTouches.size() == 1 && !m_PinchActive) {
		PlanetTouchState* touch = stageTouches[0];
		if (touch->m_Moved) {
			const Vector delta = touch->m_LastPos - touch->m_PrevPos;
			if (delta.GetMagnitude() > 0.001F) {
				m_PlanetHintDismissed = true;
				m_PlanetViewOffset += delta;
				ClampPlanetView();
				m_PlanetPanTarget = m_PlanetViewOffset;
				m_PlanetZoomTarget = m_PlanetViewZoom;
				if (deltaTime > 0.0F) {
					const Vector instantVelocity = delta / deltaTime;
					m_PlanetPanVelocity = m_PlanetPanVelocity * 0.25F + instantVelocity * 0.75F;
					m_PlanetPanVelocity.CapMagnitude(2400.0F * TouchUI::Scale());
				}
				m_PlanetGestureActive = true;
			} else {
				m_PlanetPanVelocity *= 0.25F;
			}
		}
	}

	if (!releasedTouches.empty()) {
		const size_t remainingStageTouches = stageTouches.size();
		size_t releasedStageTouchCount = 0;
		for (const PlanetTouchState& released: releasedTouches) {
			if (released.m_OnPlanet) {
				releasedStageTouchCount++;
			}
		}
		for (const PlanetTouchState& released: releasedTouches) {
			if (!released.m_OnPlanet) {
				continue;
			}
			const bool isTap = !released.m_Moved && !released.m_SuppressTap && (now - released.m_StartTimeMs) <= 480 && remainingStageTouches == 0 && releasedStageTouchCount == 1 && !m_PinchActive;
			if (isTap) {
				m_PlanetPanVelocity.Reset();
				HandlePlanetTap(released.m_LastPos);
			}
		}
	}
	if (stageTouches.size() < 2) {
		m_PinchActive = false;
	}
}
#endif

void ScenarioGUI::UpdatePlanetViewSmoothing(float deltaTime) {
	if (deltaTime <= 0.0F) {
		return;
	}
	if (!m_PlanetGestureActive) {
		if (m_PlanetPanVelocity.GetMagnitude() > 4.0F) {
			m_PlanetViewOffset += m_PlanetPanVelocity * deltaTime;
			m_PlanetPanVelocity *= std::exp(-4.2F * deltaTime);
			ClampPlanetView();
			m_PlanetPanTarget = m_PlanetViewOffset;
			m_PlanetZoomTarget = m_PlanetViewZoom;
		} else {
			m_PlanetPanVelocity.Reset();
		}
		const float alpha = 1.0F - std::exp(-14.0F * deltaTime);
		m_PlanetViewZoom += (m_PlanetZoomTarget - m_PlanetViewZoom) * alpha;
		m_PlanetViewOffset += (m_PlanetPanTarget - m_PlanetViewOffset) * alpha;
		ClampPlanetView();
	}
}

#ifdef __ANDROID__
void ScenarioGUI::UpdateTouchSiteLabel() {
	m_HoveredScene = nullptr;
	if (!m_ActivityScenes) {
		if (m_SitePointNameLabel) {
			m_SitePointNameLabel->SetVisible(false);
		}
		return;
	}
	const float pressRadius = 26.0F * TouchUI::Scale();
	for (const PlanetTouchState& touch: m_PlanetTouches) {
		if (touch.m_OnPlanet && !touch.m_SuppressTap && !touch.m_Moved) {
			if (Scene* candidate = FindSiteAt(touch.m_LastPos, pressRadius)) {
				m_HoveredScene = candidate;
				break;
			}
		}
	}
	Scene* labelScene = m_HoveredScene ? m_HoveredScene : m_SelectedScene;
	if (!labelScene || !m_SitePointNameLabel) {
		if (m_SitePointNameLabel) {
			m_SitePointNameLabel->SetVisible(false);
		}
		return;
	}
	m_SitePointNameLabel->SetText(labelScene->GetPresetName());
	const Vector sitePos = GetSiteScreenPos(labelScene);
	const int labelWidth = m_SitePointNameLabel->GetWidth();
	const int labelHeight = m_SitePointNameLabel->GetHeight();
	const int padding = TouchUI::S(8.0F);
	const int markerLift = TouchUI::S(34.0F);
	const float rawX = sitePos.GetX() - static_cast<float>(labelWidth / 2);
	const float rawY = sitePos.GetY() - static_cast<float>(labelHeight + markerLift);
	const int screenW = g_WindowMan.GetResX();
	const int screenH = g_WindowMan.GetResY();
	m_SitePointNameLabel->SetPositionAbs(static_cast<int>(std::clamp(rawX, static_cast<float>(padding), static_cast<float>(screenW - labelWidth - padding))),
	                                     static_cast<int>(std::clamp(rawY, static_cast<float>(padding), static_cast<float>(screenH - labelHeight - padding))));
	m_SitePointNameLabel->SetVisible(true);
}
#endif

ScenarioGUI::ScenarioMenuUpdateResult ScenarioGUI::Update() {
	m_UpdateResult = ScenarioMenuUpdateResult::NoEvent;

	if (g_ConsoleMan.IsEnabled() && !g_ConsoleMan.IsReadOnly()) {
		return m_UpdateResult;
	}
	if (g_UInputMan.KeyPressed(SDLK_ESCAPE)) {
		g_GUISound.BackButtonPressSound()->Play();
		if (m_ActivityConfigBox->IsEnabled()) {
			m_ActivityConfigBox->SetEnabled(false);
		} else {
			return ScenarioMenuUpdateResult::BackToMain;
		}
	}

	int mousePosX;
	int mousePosY;
	m_GUIControlManager->GetManager()->GetInputController()->GetMousePosition(&mousePosX, &mousePosY);
	m_GUIControlManager->Update();

	const float deltaTime = std::clamp(static_cast<float>(m_TouchFrameTimer.GetElapsedRealTimeS()), 0.0F, 0.05F);
	m_TouchFrameTimer.Reset();

	if (!m_ActivityConfigBox->IsEnabled()) {
		m_RootBox->SetVisible(true);
		m_ActivityConfigBoxRootBox->SetVisible(false);

#ifdef __ANDROID__
		UpdatePlanetTouchGestures(deltaTime);
		UpdateTouchSiteLabel();
#else
		UpdateDesktopPlanetControls();
		UpdateHoveredSitePointLabel(mousePosX, mousePosY);
#endif
		UpdatePlanetViewSmoothing(deltaTime);
		if (m_SelectedScene) {
			// The pointer line to the selected site follows the planet while it is panned or zoomed.
			CalculateLinesToSitePoint();
		}
		UpdateGroupAnimations(deltaTime);
		if (m_TouchHintLabel) {
			m_TouchHintLabel->SetVisible(!m_PlanetHintDismissed && !m_SceneInfoBox->GetVisible());
		}
		HandleInputEvents(mousePosX, mousePosY);

		if (m_SceneInfoBox->GetVisible()) {
			m_StartActivityConfigButton->SetText("START HERE");

			if (m_DrawDefaultScenePreview && m_ScenePreviewAnimTimer.GetElapsedRealTimeMS() > m_DefaultScenePreview.GetSpriteAnimDuration() / m_DefaultScenePreview.GetFrameCount()) {
				m_DefaultScenePreview.SetNextFrame();
				m_ScenePreviewAnimTimer.Reset();
			}
		}

		// Only show the resume button if the current Activity is a GameActivity. Editor or Multiplayer Activities are resumed from the main menu, so the resume button shouldn't show for them.
		const GameActivity* currentActivity = dynamic_cast<GameActivity*>(g_ActivityMan.GetActivity());
		m_ResumeButton->SetVisible(currentActivity && (currentActivity->GetActivityState() == Activity::Running || currentActivity->GetActivityState() == Activity::Editing));
	} else {
#ifdef __ANDROID__
		m_PlanetTouches.clear();
		m_PinchActive = false;
#endif
		m_PlanetGestureActive = false;
		m_PlanetPanVelocity.Reset();
		m_DesktopDragging = false;
		if (m_SitePointNameLabel) {
			m_SitePointNameLabel->SetVisible(false);
		}
		m_RootBox->SetVisible(false);
		m_ActivityConfigBoxRootBox->SetVisible(true);

		if (m_ActivityConfigBox->Update(mousePosX, mousePosY)) {
			m_UpdateResult = ScenarioMenuUpdateResult::ActivityStarted;
		}
	}
	return m_UpdateResult;
}

void ScenarioGUI::UpdateHoveredSitePointLabel(int mouseX, int mouseY) {
	bool foundAnyHover = false;
	const Vector mousePos(static_cast<float>(mouseX), static_cast<float>(mouseY));
	if (m_ActivityScenes && !m_DesktopDragging && IsTouchOnPlanetStage(mousePos)) {
		const float siteHitRadius = 22.0F * std::max(0.6F, TouchUI::Scale());
		Scene* candidateScene = FindSiteAt(mousePos, siteHitRadius);
		foundAnyHover = candidateScene != nullptr;
		if (candidateScene && candidateScene != m_HoveredScene) {
			g_GUISound.SelectionChangeSound()->Play();
			m_HoveredScene = candidateScene;
			m_SitePointNameLabel->SetText(m_HoveredScene->GetPresetName());
			Vector sceneLabelPos = GetSiteScreenPos(m_HoveredScene) - Vector(static_cast<float>(m_SitePointNameLabel->GetWidth() / 2), static_cast<float>(m_SitePointNameLabel->GetHeight() * 1.5F));
			const int padding = TouchUI::S(6.0F);
			sceneLabelPos.SetX(static_cast<float>(std::clamp(sceneLabelPos.GetFloorIntX(), padding, g_WindowMan.GetResX() - m_SitePointNameLabel->GetWidth() - padding)));
			sceneLabelPos.SetY(static_cast<float>(std::clamp(sceneLabelPos.GetFloorIntY(), padding, g_WindowMan.GetResY() - m_SitePointNameLabel->GetHeight() - padding)));
			m_SitePointNameLabel->SetPositionAbs(sceneLabelPos.GetFloorIntX(), sceneLabelPos.GetFloorIntY());
			m_SitePointNameLabel->SetVisible(true);
		} else if (candidateScene != m_HoveredScene) {
			m_HoveredScene = candidateScene;
		}
	}
	if (!foundAnyHover) {
		m_HoveredScene = nullptr;
		m_SitePointNameLabel->SetVisible(false);
	}
}

void ScenarioGUI::UpdateDesktopPlanetControls() {
	int mouseX = 0;
	int mouseY = 0;
	m_GUIControlManager->GetManager()->GetInputController()->GetMousePosition(&mouseX, &mouseY);
	const Vector mousePos(static_cast<float>(mouseX), static_cast<float>(mouseY));

	// Mouse wheel zooms around the cursor while hovering the planet stage.
	const int wheel = g_UInputMan.MouseWheelMoved();
	if (wheel != 0 && IsTouchOnPlanetStage(mousePos) && m_ActivityScenes) {
		ZoomPlanetAround(wheel > 0 ? 1.12F : 1.0F / 1.12F, mousePos);
		m_PlanetHintDismissed = true;
	}

	if (g_UInputMan.MenuButtonPressed(UInputMan::MenuCursorButtons::MENU_PRIMARY)) {
		m_DesktopDragging = false;
		m_DesktopDragMoved = false;
		if (IsTouchOnPlanetStage(mousePos) && !m_HoveredScene) {
			m_DesktopDragging = true;
			m_DesktopPrevMouse = mousePos;
			m_PlanetPanVelocity.Reset();
			m_PlanetGestureActive = true;
		}
	}
	if (m_DesktopDragging && g_UInputMan.MenuButtonHeld(UInputMan::MenuCursorButtons::MENU_PRIMARY)) {
		const Vector delta = mousePos - m_DesktopPrevMouse;
		m_DesktopPrevMouse = mousePos;
		if (delta.GetMagnitude() > 0.001F) {
			m_PlanetHintDismissed = true;
			m_PlanetViewOffset += delta;
			ClampPlanetView();
			m_PlanetPanTarget = m_PlanetViewOffset;
			m_PlanetZoomTarget = m_PlanetViewZoom;
			if (delta.GetMagnitude() > 1.5F) {
				m_DesktopDragMoved = true;
			}
		}
	}
	if (g_UInputMan.MenuButtonReleased(UInputMan::MenuCursorButtons::MENU_PRIMARY)) {
		m_DesktopDragging = false;
		m_PlanetGestureActive = false;
	}
}

void ScenarioGUI::HandleInputEvents(int mouseX, int mouseY) {
	GUIEvent guiEvent;
	while (m_GUIControlManager->GetEvent(&guiEvent)) {
		if (guiEvent.GetType() == GUIEvent::Command) {
			if (guiEvent.GetControl() == m_BackToMainButton) {
				g_GUISound.BackButtonPressSound()->Play();
				m_UpdateResult = ScenarioMenuUpdateResult::BackToMain;
			} else if (guiEvent.GetControl() == m_ResumeButton) {
				g_GUISound.BackButtonPressSound()->Play();
				m_UpdateResult = ScenarioMenuUpdateResult::ActivityResumed;
			} else if (guiEvent.GetControl() == m_SceneBoxCloseButton) {
				g_GUISound.ButtonPressSound()->Play();
				SetSelectedScene(nullptr);
			} else if (guiEvent.GetControl() == m_StartActivityConfigButton) {
				g_GUISound.ButtonPressSound()->Play();
				m_ActivityConfigBox->SetEnabled(true, m_SelectedActivity, m_SelectedScene);
			} else if (guiEvent.GetControl() == m_ZoomInButton) {
				g_GUISound.ButtonPressSound()->Play();
				m_PlanetHintDismissed = true;
				ZoomPlanetAround(1.28F, m_PlanetCenter + m_PlanetViewOffset);
			} else if (guiEvent.GetControl() == m_ZoomOutButton) {
				g_GUISound.ButtonPressSound()->Play();
				m_PlanetHintDismissed = true;
				ZoomPlanetAround(1.0F / 1.28F, m_PlanetCenter + m_PlanetViewOffset);
			} else if (guiEvent.GetControl() == m_ZoomFitButton) {
				g_GUISound.ButtonPressSound()->Play();
				ResetPlanetViewAnimated();
			}
		} else if (guiEvent.GetType() == GUIEvent::Notification) {
			if (guiEvent.GetMsg() == GUIButton::Focused && dynamic_cast<const GUIButton*>(guiEvent.GetControl())) {
				g_GUISound.SelectionChangeSound()->Play();
			}

			if (guiEvent.GetMsg() == GUIComboBox::Closed && guiEvent.GetControl() == m_ActivitySelectComboBox) {
				g_GUISound.ItemChangeSound()->Play();
				SetSelectedActivity((m_ActivitySelectComboBox->GetSelectedItem()) ? dynamic_cast<const Activity*>(m_ActivitySelectComboBox->GetSelectedItem()->m_pEntity) : nullptr);
			}
		}
	}
#ifndef __ANDROID__
	// Desktop selects a site on a clean click (not after dragging the planet view).
	if (g_UInputMan.MenuButtonReleased(UInputMan::MenuCursorButtons::MENU_PRIMARY) && !m_DesktopDragMoved && m_HoveredScene) {
		g_GUISound.ItemChangeSound()->Play();
		SetSelectedScene(m_HoveredScene);
	}
#endif
	m_PrevMousePos.SetXY(static_cast<float>(mouseX), static_cast<float>(mouseY));
}

void ScenarioGUI::Draw() const {
	// Early return to avoid single frame flicker before title screen goes into fadeout.
	if (m_UpdateResult == ScenarioMenuUpdateResult::ActivityStarted) {
		return;
	}
	if (!m_ActivityConfigBox->IsEnabled()) {
		if (m_ActivityScenes) {
			drawing_mode(DRAW_MODE_TRANS, nullptr, 0, 0);
			DrawSitePoints(g_FrameMan.GetBackBuffer32());
			if (m_SelectedScene && m_SceneInfoBox->GetVisible()) {
				DrawLinesToSitePoint(g_FrameMan.GetBackBuffer32());
			}
			drawing_mode(DRAW_MODE_SOLID, nullptr, 0, 0);
		}
		m_GUIControlManager->Draw();
		if (m_DrawDefaultScenePreview && m_SceneInfoBox->GetVisible()) {
			m_DefaultScenePreview.Draw(g_FrameMan.GetBackBuffer32());
		}
	} else {
		m_ActivityConfigBox->Draw();
	}
	m_GUIControlManager->DrawMouse();
}

void ScenarioGUI::DrawSitePoints(BITMAP* drawBitmap) const {
	auto getSiteColor = [](const Scene* scenePointer) {
		if (scenePointer->GetModuleID() == g_PresetMan.GetModuleID("Base.rte")) {
			return static_cast<int>(c_GUIColorYellow);
		} else if (scenePointer->GetModuleID() == g_PresetMan.GetModuleID("Missions.rte")) {
			return static_cast<int>(c_GUIColorGreen);
		}
		return static_cast<int>(c_GUIColorCyan);
	};

	const float scale = std::max(0.55F, TouchUI::Scale());
	const int baseRadius = std::max(4, static_cast<int>(std::lround((UI::IsTouchInterface() ? 10.0F : 9.0F) * scale)));
	// Draw unselected markers first, then the selected marker and finally the hovered/pressed marker so highlights stay on top.
	for (int pass = 0; pass < 3; ++pass) {
		for (const Scene* scenePointer: *m_ActivityScenes) {
			const bool isSelected = (scenePointer == m_SelectedScene);
			const bool isPressed = (scenePointer == m_HoveredScene);
			if ((pass == 0 && (isSelected || isPressed)) || (pass == 1 && (!isSelected || isPressed)) || (pass == 2 && !isPressed)) {
				continue;
			}
			const int drawColor = getSiteColor(scenePointer);
			const Vector sitePos = GetSiteScreenPos(scenePointer);
			const int sitePosX = sitePos.GetFloorIntX();
			const int sitePosY = sitePos.GetFloorIntY();
			const int outerRadius = baseRadius + (isSelected || isPressed ? std::max(2, static_cast<int>(std::lround(3.0F * scale))) : 0);

			// Soft, restrained glow halo so dense site clusters stay readable.
			int blendAmount = isSelected ? 80 : (isPressed ? 95 : 45);
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			circlefill(drawBitmap, sitePosX, sitePosY, outerRadius + std::max(3, static_cast<int>(std::lround(4.0F * scale))), drawColor);

			// Solid body.
			blendAmount = isPressed ? 240 : (isSelected ? 220 : 160);
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			circlefill(drawBitmap, sitePosX, sitePosY, outerRadius, drawColor);

			// Bright core.
			blendAmount = 235;
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			circlefill(drawBitmap, sitePosX, sitePosY, std::max(3, static_cast<int>(std::lround(outerRadius * 0.42F))), drawColor);
			circlefill(drawBitmap, sitePosX, sitePosY, std::max(1, static_cast<int>(std::lround(outerRadius * 0.16F))), c_GUIColorWhite);

			if (isSelected || isPressed) {
				// Crisp white ring so the active site stands out from the cluster.
				const int ringRadius = outerRadius + std::max(3, static_cast<int>(std::lround(5.0F * scale)));
				blendAmount = isPressed ? 255 : 235;
				set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
				circle(drawBitmap, sitePosX, sitePosY, ringRadius, c_GUIColorWhite);
				circle(drawBitmap, sitePosX, sitePosY, ringRadius - 1, c_GUIColorWhite);
				blendAmount = 80;
				set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
				circle(drawBitmap, sitePosX, sitePosY, ringRadius + 1, c_GUIColorWhite);
			}
		}
	}
}

void ScenarioGUI::DrawLinesToSitePoint(BITMAP* drawBitmap) const {
	int blendAmount = 0;
	int drawColor = c_GUIColorWhite;

	if (!m_LineToSitePoints.empty()) {
		for (int i = 0; i < m_LineToSitePoints.size() - 1; i++) {
			int lineStartX = m_LineToSitePoints.at(i).GetFloorIntX();
			int lineStartY = m_LineToSitePoints.at(i).GetFloorIntY();
			int lineEndX = m_LineToSitePoints.at(i + 1).GetFloorIntX();
			int lineEndY = m_LineToSitePoints.at(i + 1).GetFloorIntY();

			blendAmount = 195 + g_DrawRandomGenerator.RandomNum(0, 30);
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			line(drawBitmap, lineStartX, lineStartY, lineEndX, lineEndY, drawColor);

			blendAmount = 30 + g_DrawRandomGenerator.RandomNum(0, 50);
			set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
			line(drawBitmap, lineStartX + 1, lineStartY, lineEndX + 1, lineEndY, drawColor);
			line(drawBitmap, lineStartX - 1, lineStartY, lineEndX - 1, lineEndY, drawColor);
			line(drawBitmap, lineStartX, lineStartY + 1, lineEndX, lineEndY + 1, drawColor);
			line(drawBitmap, lineStartX, lineStartY - 1, lineEndX, lineEndY - 1, drawColor);
		}
	}
	const Vector sitePos = GetSiteScreenPos(m_SelectedScene);
	const int sitePosX = sitePos.GetFloorIntX();
	const int sitePosY = sitePos.GetFloorIntY();
	const int circleRadius = std::max(6, TouchUI::S(16.0F));

	blendAmount = 195 + g_DrawRandomGenerator.RandomNum(0, 30);
	set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
	circle(drawBitmap, sitePosX, sitePosY, circleRadius, drawColor);

	blendAmount = 120 + g_DrawRandomGenerator.RandomNum(0, 50);
	set_screen_blender(blendAmount, blendAmount, blendAmount, blendAmount);
	circle(drawBitmap, sitePosX, sitePosY, circleRadius - 1, drawColor);
}
