#pragma once

#include "ScenarioActivityConfigGUI.h"
#include "UIGroupAnimation.h"
#include "MOSParticle.h"
#include "Timer.h"

#include <cstdint>

namespace RTE {

	class Activity;
	class Scene;
	class AllegroScreen;
	class GUIInputWrapper;
	class AllegroBitmap;
	class GUIControlManager;
	class GUICollectionBox;
	class GUIComboBox;
	class GUIButton;
	class GUILabel;

	/// Handling for the scenario menu screen composition and sub-menu interaction.
	class ScenarioGUI {

	public:
		/// Enumeration for the results of the ScenarioGUI input and event update.
		enum class ScenarioMenuUpdateResult {
			NoEvent,
			BackToMain,
			ActivityResumed,
			ActivityStarted
		};

#pragma region Creation
		/// Constructor method used to instantiate this ScenarioGUI object in system memory.
		/// @param guiScreen Pointer to a GUIScreen interface that will be used by this ScenarioGUI's GUIControlManager. Ownership is NOT transferred!
		/// @param guiInput Pointer to a GUIInput interface that will be used by this ScenarioGUI's GUIControlManager. Ownership is NOT transferred!
		ScenarioGUI(AllegroScreen* guiScreen, GUIInputWrapper* guiInput) {
			Clear();
			Create(guiScreen, guiInput);
		}

		/// Makes the ScenarioGUI object ready for use.
		/// @param guiScreen Pointer to a GUIScreen interface that will be used by this ScenarioGUI's GUIControlManager. Ownership is NOT transferred!
		/// @param guiInput Pointer to a GUIInput interface that will be used by this ScenarioGUI's GUIControlManager. Ownership is NOT transferred!
		void Create(AllegroScreen* guiScreen, GUIInputWrapper* guiInput);
#pragma endregion

#pragma region Setters
		/// Enables the GUI elements for the menu, sets the planet coordinates on the screen so the menu can properly overlay it, and fetches the Scenes and Activities lists.
		/// @param center The absolute screen coordinates of the planet's center.
		/// @param radius The radius, in screen pixel units, of the planet.
		void SetEnabled(const Vector& center, float radius);

		/// Applies the touch-first Android layout to the scenario selection screen.
		void ApplyTouchLayout();

		/// Gets the pan offset currently applied to the planet view (logical pixels relative to the base planet center).
		Vector GetPlanetViewOffset() const { return m_PlanetViewOffset; }

		/// Gets the zoom multiplier currently applied to the planet view.
		float GetPlanetViewZoom() const { return m_PlanetViewZoom; }
#pragma endregion

#pragma region Concrete Methods
		/// Updates the ScenarioGUI state.
		/// @return The result of the ScenarioGUI input and event update. See ScenarioMenuUpdateResult enumeration.
		ScenarioMenuUpdateResult Update();

		/// Draws the ScenarioGUI to the screen.
		void Draw() const;
#pragma endregion

	private:
		int m_RootBoxMaxWidth; //!< The maximum width the root CollectionBox that holds all this menu's GUI elements. This is to constrain this menu to the primary window's display (left-most) while in multi-display fullscreen, otherwise positioning can get stupid.

		std::unique_ptr<GUIControlManager> m_GUIControlManager; //!< The GUIControlManager which owns all the GUIControls of the ScenarioGUI.
		ScenarioMenuUpdateResult m_UpdateResult; //!< The result of the ScenarioGUI update. See ScenarioMenuUpdateResult enumeration.

		std::map<Activity*, std::vector<Scene*>> m_ScenarioActivities; //!< The map of Activities and the Scenes compatible with each, neither of which are owned here.
		const Activity* m_SelectedActivity; //!< The currently selected Activity. Not owned.

		std::vector<Scene*>* m_ActivityScenes; //!< Pointer to the current set of Scenes being displayed. Not owned, and neither are the Scenes.
		Scene* m_SelectedScene; //!< The scene preset currently selected. Not owned.
		Scene* m_HoveredScene; //!< The scene preset currently hovered. Not owned.

		std::map<const Scene*, Vector> m_SiteOffsets; //!< How far each Scene's site point is moved from its location on the planet. Kept here so the Scene presets themselves aren't changed.

		Vector m_PlanetCenter; //!< The absolute screen position of the planet center.
		float m_PlanetRadius; //!< The screen radius of the planet.
		std::vector<Vector> m_LineToSitePoints; //!< Collection of points that form lines from a screen point to the selected site point.

		Vector m_PlanetViewOffset; //!< Pan offset of the planet view relative to m_PlanetCenter.
		float m_PlanetViewZoom; //!< Zoom multiplier of the planet view.
		Vector m_PlanetPanTarget; //!< Target pan offset used for smooth button/double-tap transitions.
		float m_PlanetZoomTarget; //!< Target zoom used for smooth button/double-tap transitions.
		Vector m_PlanetPanVelocity; //!< Inertia velocity while flinging the planet view.
		bool m_PlanetGestureActive; //!< Whether a finger is currently driving pan/zoom directly.
		bool m_PlanetHintDismissed{false}; //!< Hidden once the player starts interacting with the planet view.
		bool m_DesktopDragging{false}; //!< Whether the left mouse button is dragging the planet on desktop.
		bool m_DesktopDragMoved{false}; //!< Whether the current desktop drag moved far enough to suppress site selection.
		Vector m_DesktopPrevMouse; //!< Previous mouse position for desktop planet dragging.
		uint64_t m_LastEmptyTapTimeMs{0}; //!< Timestamp of the last empty-stage tap, used for double-tap detection.
		Vector m_LastEmptyTapPos; //!< Position of the last empty-stage tap, used for double-tap detection.
		Timer m_TouchFrameTimer; //!< Frame delta timer for inertia and view smoothing.
		GUIButton* m_ZoomInButton{nullptr};
		GUIButton* m_ZoomOutButton{nullptr};
		GUIButton* m_ZoomFitButton{nullptr};
		GUILabel* m_TouchHintLabel{nullptr};

		// Procedural group transitions for cards and panels.
		RTE::UIAnimation::GroupTransition m_SceneCardTransition;
		RTE::UIAnimation::GroupTransition m_ActivityPanelTransition;
		int m_SceneCardBaseX{0};
		int m_SceneCardBaseY{0};
		int m_ActivityBaseX{0};
		int m_ActivityBaseY{0};
		int m_ActivityComboBaseX{0};
		int m_ActivityComboBaseY{0};

#ifdef __ANDROID__
		struct PlanetTouchState {
			uint64_t m_ID{0};
			Vector m_StartPos;
			Vector m_LastPos;
			Vector m_PrevPos;
			uint64_t m_StartTimeMs{0};
			bool m_OnPlanet{false};
			bool m_Moved{false};
			bool m_SuppressTap{false};
		};
		std::vector<PlanetTouchState> m_PlanetTouches; //!< Fingers tracked by the planet pan/zoom gesture handler.
		bool m_PinchActive{false};
		float m_PrevPinchDistance{0.0F};
		Vector m_PrevPinchCentroid;
#endif

		/// Starts the procedural scene card entrance (or a small nudge when already visible).
		void ShowSceneCardAnimated(bool alreadyVisible);

		/// Starts the procedural scene card exit, hiding it when finished.
		void HideSceneCardAnimated();

		/// Advances group entrance/exit transitions on the scenario screen.
		void UpdateGroupAnimations(float deltaTime);

		GUICollectionBox* m_DraggedBox; //!< Currently dragged GUI box.
		Vector m_PrevMousePos; //!< Previous position of the mouse to calculate dragging.

		Timer m_BlinkTimer; //!< Timer for blinking the resume and config start buttons.
		Timer m_ScenePreviewAnimTimer; //!< Timer for animating the Scene preview image.

		MOSParticle m_DefaultScenePreview; //!< MOSParticle that acts as the default Scene preview image, to avoid having to animate manually.
		bool m_DrawDefaultScenePreview; //!< Whether the default Scene preview should be drawn or not.

		std::unique_ptr<ScenarioActivityConfigGUI> m_ActivityConfigBox; //!< The Activity configuration box.

		/// GUI elements that compose the scenario menu screen.
		GUICollectionBox* m_RootBox;
		GUICollectionBox* m_ActivityConfigBoxRootBox;
		GUIButton* m_BackToMainButton;
		GUIButton* m_ResumeButton;
		GUICollectionBox* m_ActivityInfoBox;
		GUIComboBox* m_ActivitySelectComboBox;
		GUILabel* m_ActivityDescriptionLabel;
		GUICollectionBox* m_SceneInfoBox;
		GUIButton* m_SceneBoxCloseButton;
		GUILabel* m_SceneNameLabel;
		GUILabel* m_SceneDescriptionLabel;
		GUICollectionBox* m_ScenePreviewImageBox;
		std::unique_ptr<AllegroBitmap> m_ScenePreviewBitmap;
		GUIButton* m_StartActivityConfigButton;
		GUILabel* m_SitePointNameLabel;

#pragma region Create Breakdown
		/// Creates all the elements that compose the Activity info box.
		void CreateActivityInfoBox();

		/// Creates all the elements that compose the Scene info box.
		void CreateSceneInfoBox();
#pragma endregion

#pragma region Scenario Menu Handling
		/// Sets the CollectionBox that is currently being dragged, if applicable.
		/// @param mouseX Mouse X position.
		/// @param mouseY Mouse Y position.
		void SetDraggedBox(int mouseX, int mouseY);

		/// Sets the selected Activity, refreshes the compatible Scenes on the planet and updates the Activity info box appropriately.
		/// @param newSelectedActivity The new selected Activity.
		void SetSelectedActivity(const Activity* newSelectedActivity);

		/// Sets the currently selected Scene and updates the Scene info box appropriately.
		/// @param newSelectedScene The new selected Scene.
		void SetSelectedScene(Scene* newSelectedScene);

		/// Moves the CollectionBox that is selected as being dragged, if any.
		/// @param mouseX Mouse X position to calculate box position.
		/// @param mouseY Mouse Y position to calculate box position.
		void DragBox(int mouseX, int mouseY);

		/// Fetches all the available Scenes and Activity presets from PresetMan.
		void FetchActivitiesAndScenesLists();

		/// Adjusts the positions of the site points on the planet if they don't fit the screen or overlap.
		/// @param sceneList Vector of Scenes to adjust positions for.
		void AdjustSitePointOffsetsOnPlanet(const std::vector<Scene*>& sceneList);

		/// Calculates how to draw lines from the Scene info box to the selected site point on the planet.
		void CalculateLinesToSitePoint();

		/// Gets the current screen position of a site point on the planet, including the touch pan/zoom transform.
		/// @param scene The Scene whose site point to get.
		/// @return The screen position of the site point.
		Vector GetSiteScreenPos(const Scene* scene) const;

		/// Finds the closest visible site point within the given radius.
		/// @param pos Position to search around, in logical screen coordinates.
		/// @param hitRadius Hit radius in logical pixels.
		/// @return The closest Scene within range, or nullptr if none.
		Scene* FindSiteAt(const Vector& pos, float hitRadius) const;

		/// Resets the planet view to its default position and zoom.
		void ResetPlanetView();

		/// Clamps the planet view pan offset and zoom to keep the planet reachable.
		void ClampPlanetView();

		/// Handles desktop mouse drag-panning and mouse-wheel zooming on the planet stage.
		void UpdateDesktopPlanetControls();

#ifdef __ANDROID__
		/// Converts a window-pixel touch position into logical game coordinates.
		Vector TouchToLogical(float windowX, float windowY) const;

		/// Handles multi-touch panning, pinching and tapping on the planet stage.
		void UpdatePlanetTouchGestures(float deltaTime);

		/// Updates the site name label for the selected site / finger press preview.
		void UpdateTouchSiteLabel();
#endif

		/// Whether a touch at the given logical position starts on the interactive planet stage (outside the GUI panels and buttons).
		bool IsTouchOnPlanetStage(const Vector& pos) const;

		/// Smooths the planet view toward its target and applies release inertia.
		void UpdatePlanetViewSmoothing(float deltaTime);

		/// Handles a tap on the planet stage: selects a site under the tap or toggles zoom around an empty spot.
		void HandlePlanetTap(const Vector& pos);

		/// Selects the site under the given position if one is within the generous touch hit radius.
		bool SelectSiteAt(const Vector& pos);

		/// Animates a zoom step around a focal point.
		void ZoomPlanetAround(float factor, const Vector& focalPoint);

		/// Smoothly returns to the default planet view.
		void ResetPlanetViewAnimated();
#pragma endregion

#pragma region Update Breakdown
		/// Displays the site name label if the mouse is over a site point.
		/// @param mouseX Mouse X position.
		/// @param mouseY Mouse Y position.
		void UpdateHoveredSitePointLabel(int mouseX, int mouseY);

		/// Handles the player interaction with the ScenarioGUI GUI elements.
		/// @param mouseX Mouse X position.
		/// @param mouseY Mouse Y position.
		void HandleInputEvents(int mouseX, int mouseY);
#pragma endregion

#pragma region Draw Breakdown
		/// Draws the site points on top of the planet.
		/// @param drawBitmap The bitmap to draw on.
		void DrawSitePoints(BITMAP* drawBitmap) const;

		/// Draws fancy thick flickering lines from the Scene info box to the selected scene point on the planet.
		/// @param drawBitmap The bitmap to draw to.
		void DrawLinesToSitePoint(BITMAP* drawBitmap) const;
#pragma endregion

		/// Clears all the member variables of this ScenarioGUI, effectively resetting the members of this object.
		void Clear();

		// Disallow the use of some implicit methods.
		ScenarioGUI(const ScenarioGUI& reference) = delete;
		ScenarioGUI& operator=(const ScenarioGUI& rhs) = delete;
	};
} // namespace RTE
