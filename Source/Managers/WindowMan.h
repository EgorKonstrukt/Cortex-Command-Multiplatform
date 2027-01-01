#pragma once

#include "Singleton.h"
#include "Vector.h"
#include "glm/fwd.hpp"
#include "GLHeader.h"

#include <cstdint>
#include <memory>
#include <vector>

#define g_WindowMan WindowMan::Instance()

extern "C" {
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Rect;
struct SDL_GLContextState;
union SDL_Event;
}

namespace RTE {

	class Shader;
	class RenderTarget;

	struct SDLWindowDeleter {
		void operator()(SDL_Window* window) const;
	};

	struct SDLRendererDeleter {
		void operator()(SDL_Renderer* renderer) const;
	};

	struct SDLTextureDeleter {
		void operator()(SDL_Texture* texture) const;
	};

	struct SDLContextDeleter {
		void operator()(SDL_GLContextState* context) const;
	};

	/// The singleton manager over the game window and display of frames.
	class WindowMan : public Singleton<WindowMan> {
		friend class SettingsMan;

	public:
#pragma region Creation
		/// Constructor method used to instantiate a WindowMan object in system memory. Initialize() should be called before using the object.
		WindowMan();

		/// Makes the WindowMan object ready for use.
		void Initialize();
#pragma endregion

#pragma region Destruction
		/// Destructor method used to clean up a WindowMan object before deletion from system memory.
		~WindowMan();

		/// Clean up GL pointers.
		void Destroy();
#pragma endregion

#pragma region Getters and Setters
		/// Gets a pointer to the primary game window. OWNERSHIP IS NOT TRANSFERRED!
		/// @return Pointer to the primary game window.
		SDL_Window* GetWindow() const { return m_PrimaryWindow.get(); }

		/// Gets whether any of the game windows is currently in focus.
		/// @return Whether any of the game windows is currently in focus.
		bool AnyWindowHasFocus() const { return m_AnyWindowHasFocus; }

		/// Gets the maximum horizontal resolution the game can be resized to.
		/// @return The maximum horizontal resolution the game can be resized to.
		int GetMaxResX() const { return m_MaxResX; }

		/// Gets the maximum vertical resolution the game can be resized to.
		/// @return The maximum vertical resolution the game can be resized to.
		int GetMaxResY() const { return m_MaxResY; }

		/// Gets the horizontal resolution the game is currently sized at.
		/// @return The horizontal resolution the game is currently sized at, in pixels.
		int GetResX() const { return m_ResX; }

		/// Gets the vertical resolution the game is currently sized at.
		/// @return The vertical resolution the game is currently sized at, in pixels.
		int GetResY() const { return m_ResY; }

		/// Gets the horizontal resolution the game window is currently sized at, in pixels.
		/// @return The horizontal resolution the game window is currently sized at, in pixels.
		int GetWindowResX();

		/// Gets the vertical resolution the game window is currently sized at, in pixels.
		/// @return The vertical resolution the game window is currently sized at, in pixels.
		int GetWindowResY();

		/// Gets how many times the game resolution is currently being multiplied and the backbuffer stretched across for better readability.
		/// @return What multiple the game resolution is currently sized at.
		float GetResMultiplier() const { return m_ResMultiplier; }

		/// Gets the horizontal size of the actual render surface used for the game frame.
		/// The frame is rendered at this resolution instead of the logical game resolution, keeping the same visual scale.
		/// @return The horizontal render resolution in pixels.
		int GetRenderResX() const { return m_RenderResX; }

		/// Gets the vertical size of the actual render surface used for the game frame.
		/// @return The vertical render resolution in pixels.
		int GetRenderResY() const { return m_RenderResY; }

		/// Gets how many render pixels there are per logical game pixel in each axis.
		/// @return The render scale, at least 1.
		float GetRenderScale() const { return m_RenderScale; }

		/// Gets the configured render scale setting. 0 means Auto (follows the presentation fit, capped at 2x).
		/// @return The render scale setting.
		float GetRenderScaleSetting() const { return m_RenderScaleSetting; }

		/// Resolves the render scale that should be used for the current setting and presentation fit.
		/// Explicit settings snap to 1, 1.5, 2, 3, or 4; Auto follows the presentation fit clamped to 1..2 (the primary window pixel fit,
		/// or the combined multi-display arrangement fit while multi-display fullscreen is active or pending), falling back to the
		/// presentation multiplier.
		/// @return The resolved render scale.
		float ResolveRenderScale() const;

		/// Determines whether render targets (back buffers, GUI screens, and Activity-cached GUI resources) may be safely rebuilt now.
		/// @return False while the game is in an Activity or an Activity exists that has not ended (running, paused, editing, or pre-game);
		/// true otherwise (menus with no Activity or after the Activity is Over).
		bool CanRebuildRenderTargets() const;

		/// Applies a render scale setting immediately by recreating the render targets, without changing the window size or presentation fit.
		/// @param setting 0 for Auto, otherwise an explicit scale snapped to 1, 1.5, 2, 3, or 4.
		/// @return Whether the render scale was applied. Returns false and changes nothing while an Activity exists that has not ended
		/// (see CanRebuildRenderTargets); only menus with no Activity or after the Activity is Over may rebuild.
		bool ApplyRenderScale(float setting);

		/// Gets whether VSync is enabled.
		/// @return Whether VSync is enabled.
		bool GetVSyncEnabled() const { return m_EnableVSync; }

		/// Sets whether the legacy EnableVSync setting is enabled. Pacing itself is controlled by SettingsMan::GetFrameLimitMode(); this refreshes the swap interval request.
		/// @param enable Whether to enable VSync.
		void SetVSyncEnabled(bool enable);

		/// Applies the GL swap interval for the current SettingsMan frame limit mode. FrameLimit is authoritative for pacing:
		/// 60 (swap interval 0 + sleep limiter in Main.cpp), Display (swap interval 1 / VSync), Unlimited (swap interval 0, no limiter).
		/// The legacy EnableVSync setting is kept for Settings.ini compatibility only; windowed VSync is honored on Windows too.
		void ApplySwapInterval();

		/// How the final screen buffer is scaled to the window.
		enum ScreenScalingFilter {
			Nearest = 0, //!< Crisp pixels, current default.
			Bilinear, //!< Smooth but blurry everywhere.
			SharpBilinear, //!< Smooth only at texel edges, keeps texel centers sharp.
			ScreenScalingFilterCount
		};

		/// Gets the filter used for the final screen upscale.
		/// @return The active screen scaling filter.
		int GetScreenScalingFilter() const { return m_ScreenScalingFilter; }

		/// Sets the filter used for the final screen upscale and applies it immediately.
		/// @param filter One of ScreenScalingFilter.
		void SetScreenScalingFilter(int filter);

		/// Gets whether the game window is currently in fullscreen.
		/// @return Whether the game window is currently in fullscreen.
		bool IsFullscreen() { return m_Fullscreen; }

		/// Gets whether the multi-display arrangement should be used or whether only the display the main window is currently positioned at should be used for fullscreen.
		/// @return Whether the multi-display arrangement is used.
		bool GetUseMultiDisplays() const { return m_UseMultiDisplays; }

		/// Sets whether the multi-display arrangement should be used or whether only the display the main window is currently positioned at should be used for fullscreen.
		/// @param use Whether the multi-display arrangement should be used
		void SetUseMultiDisplays(bool use) { m_UseMultiDisplays = use; }

		/// Checks whether the current resolution settings fully cover all the available displays.
		/// @return Whether the current resolution settings fully cover all the available displays.
		bool FullyCoversAllDisplays() const { return m_NumDisplays > 1 && (m_ResX * m_ResMultiplier == m_MaxResX) && (m_ResY * m_ResMultiplier == m_MaxResY); }

		/// Gets the absolute left-most position in the OS display arrangement. Used for correcting mouse position in multi-display fullscreen when the left-most display is not primary.
		/// @return The absolute left-most position in the OS display arrangement.
		int GetDisplayArrangementAbsOffsetX() const { return std::abs(m_DisplayArrangementLeftMostOffset); }

		/// Gets the absolute top-most position in the OS display arrangement. Used for correcting mouse position in multi-display fullscreen when the left-most display is not primary.
		/// @return The absolute top-most position in the OS display arrangement.
		int GetDisplayArrangementAbsOffsetY() const { return std::abs(m_DisplayArrangementTopMostOffset); }

		/// Get the screen buffer texture.
		/// @return The screen buffer texture.
		std::shared_ptr<RenderTarget> GetScreenBuffer() const { return m_ScreenBuffer; }

		void RefocusWindow() const;

		/// Converts a window pixel position (SDL coordinates, top-left origin) to logical game coordinates, accounting for the letterboxed viewport.
		Vector WindowToGamePosition(const Vector& windowPosition) const;

		/// Converts logical game coordinates to a window pixel position (SDL coordinates, top-left origin), accounting for the letterboxed viewport.
		Vector GameToWindowPosition(const Vector& gamePosition) const;
#pragma endregion

#pragma region Resolution Change Handling
		/// Attempts to figure our what the hell the OS display arrangement is and what are the resolution capabilities for single or multi-display fullscreen.
		/// @param updatePrimaryDisplayInfo Whether to update the stored info of the display the primary window is currently positioned at.
		void MapDisplays(bool updatePrimaryDisplayInfo = true);

		/// Gets the horizontal resolution of the display the primary game window is currently positioned at.
		/// @return The horizontal resolution of the display the primary game window is currently positioned at.
		int GetPrimaryWindowDisplayWidth() const { return m_PrimaryWindowDisplayWidth; }

		/// Gets the vertical resolution of the display the primary game window is currently positioned at.
		/// @return The vertical resolution of the display the primary game window is currently positioned at.
		int GetPrimaryWindowDisplayHeight() const { return m_PrimaryWindowDisplayHeight; }

		/// Gets whether the game resolution was changed.
		/// @return Whether the game resolution was changed.
		bool ResolutionChanged() const { return m_ResolutionChanged; }

		/// Switches the game resolution to the specified dimensions.
		/// @param newResX New width to resize to.
		/// @param newResY New height to resize to.
		/// @param upscaled Whether the new resolution should be upscaled.
		/// @param displaysAlreadyMapped Whether to skip mapping displays because they were already mapped elsewhere.
		void ChangeResolution(int newResX, int newResY, float newResMultiplier = 1.0f, bool fullscreen = false, bool displaysAlreadyMapped = false);

		/// Toggles between windowed and fullscreen mode (single display).
		void ToggleFullscreen();

		/// Completes the resolution change by resetting the flag.
		void CompleteResolutionChange() { m_ResolutionChanged = false; }
#pragma endregion

#pragma region Concrete Methods
		/// SDL_EventFilter to handle window exposed events for live resize.
		static bool HandleWindowExposedEvent(void* userdata, SDL_Event* event);

		/// Adds an SDL_Event to the Event queue for processing on Update.
		/// @param windowEvent The SDL window event to queue.
		void QueueWindowEvent(const SDL_Event& windowEvent);

		/// Updates the state of this WindowMan.
		void Update();

		/// Clears the window framebuffer (FBO0).
		void ClearBackbuffer(bool clearFrameMan = true);

		/// Set this Frame to draw the game. To be set before UploadFrame. Resets on ClearBackbuffer.
		void DrawPostProcessBuffer() { m_DrawPostProcessBuffer = true; }

		/// Copies the BackBuffer32 content to GPU and shows it on screen.
		void UploadFrame();

		void Present();
#pragma endregion

	private:
		std::vector<SDL_Event> m_EventQueue; //!< List of incoming window events.

		bool m_FocusEventsDispatchedByMovingBetweenWindows; //!< Whether queued events were dispatched due to raising windows when moving between windows in multi-display fullscreen in the previous update.
		bool m_FocusEventsDispatchedByDisplaySwitchIn; //!< Whether queued events were dispatched due to raising windows when taking focus of any game window in the previous update.

		std::shared_ptr<SDL_Window> m_PrimaryWindow; //!< The main window.
		GLuint m_BackBuffer32Texture; //!< Streaming texture for the software rendered stuff.
		GLuint m_HighResMenuTexture; //!< Streaming texture for the high resolution menu frame buffer.
		int m_HighResMenuTextureWidth; //!< Width of the high resolution menu texture.
		int m_HighResMenuTextureHeight; //!< Height of the high resolution menu texture.

		std::shared_ptr<RenderTarget> m_ScreenBuffer{};
		std::shared_ptr<RenderTarget> m_CompositeBuffer{}; //!< Final composited frame (world/menu + low-res GUI overlay); separate target avoids sampling the render target being written.
		int m_ViewportLeftOffset; //!< Left letterbox offset of the game viewport in window pixels.
		int m_ViewportTopOffset; //!< Top letterbox offset of the game viewport in window pixels.
		std::unique_ptr<SDL_Rect> m_PrimaryWindowViewport; //!< Viewport for the main window.

		std::vector<std::shared_ptr<SDL_Window>> m_MultiDisplayWindows; //!< Additional windows for multi-display fullscreen.
		std::vector<glm::mat4> m_MultiDisplayProjections; //!< Projection Matrices for MultiDisplay.
		std::vector<glm::mat4> m_MultiDisplayTextureOffsets; //!< Texture offsets for multi-display fullscreen.

		std::unique_ptr<SDL_GLContextState, SDLContextDeleter> m_GLContext; //!< OpenGL context.
		GLuint m_ScreenVAO; //!< Vertex Array Object for the screen quad.
		GLuint m_ScreenVBO; //!< Vertex Buffer Object for the screen quad.

		std::unique_ptr<Shader> m_ScreenBlitShader; //!< Blit shader to combine the menu layer and post process layers and show them on screen.
		std::unique_ptr<Shader> m_GlassBlurShader; //!< Separable Gaussian blur shader used to build the frosted glass backdrop texture.
		std::shared_ptr<RenderTarget> m_GlassBlurBufferA; //!< Quarter-resolution ping-pong buffer A for the frosted glass blur.
		std::shared_ptr<RenderTarget> m_GlassBlurBufferB; //!< Quarter-resolution ping-pong buffer B for the frosted glass blur.
		int m_GlassBlurWidth{0}; //!< Width of the current frosted glass blur buffers.
		int m_GlassBlurHeight{0}; //!< Height of the current frosted glass blur buffers.
		bool m_GlassBlurCacheValid{false}; //!< Whether m_GlassBlurBufferA already holds the blur for the cached inputs.
		uint64_t m_GlassBlurCacheSerial{0}; //!< Source content serial the cached glass blur was computed from.
		unsigned int m_GlassBlurCacheSourceTextureId{0}; //!< Source texture id the cached glass blur was computed from.
		int m_GlassBlurCacheSourceWidth{0}; //!< Source width the cached glass blur was computed from.
		int m_GlassBlurCacheSourceHeight{0}; //!< Source height the cached glass blur was computed from.
		std::unique_ptr<Shader> m_ScreenUpscaleShader; //!< Shader used for the sharp-bilinear upscale of the screen buffer to the window.

		bool m_AnyWindowHasFocus; //!< Whether any game window has focus.
		bool m_ResolutionChanged; //!< Whether the resolution was changed through the settings.

		int m_NumDisplays; //!< Number of physical displays.
		int m_MaxResX; //!< Maximum width the game window can be (desktop width).
		int m_MaxResY; //!< Maximum height the game window can be (desktop height).
		std::vector<std::pair<int, SDL_Rect>> m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen; //!< Display indices and bounds that can be used for multi-display fullscreen.
		bool m_CanMultiDisplayFullscreen; //!< Whether the display arrangement allows switching to multi-display fullscreen.

		int m_DisplayArrangmentLeftMostDisplayIndex; //!< The index of the left-most screen in the OS display arrangement.
		int m_DisplayArrangementLeftMostOffset; //!< The left-most position in the OS display arrangement.
		int m_DisplayArrangementTopMostOffset; //!< The top-most position in the OS display arrangement.

		int m_PrimaryWindowDisplayIndex; //!< The index of the display the main window is currently positioned at.
		int m_PrimaryWindowDisplayWidth; //!< The width of the display the main window is currently positioned at.
		int m_PrimaryWindowDisplayHeight; //!< The height of the display the main window is currently positioned at.

		int m_ResX; //!< Game window width.
		int m_ResY; //!< Game window height.
		float m_ResMultiplier; //!< The number of times the game window and image should be multiplied and stretched across for better visibility.
		float m_MaxResMultiplier; //!< The maximum resolution multiplier before the game starts breaking.

		bool m_Fullscreen; //!< Whether the game window is currently in fullscreen.

		bool m_EnableVSync; //!< Whether vertical synchronization is enabled.
		bool m_ReportedSwapIntervalFailure; //!< Whether a failed SDL_GL_SetSwapInterval call has already been logged, to avoid spamming.
		int m_ScreenScalingFilter; //!< Filter used when the screen buffer is scaled to the window, one of ScreenScalingFilter.
		bool m_UseMultiDisplays; //!< Whether the multi-display arrangement should be ignored and only the display the main window is currently positioned at should be used for fullscreen.
		bool m_LaunchMinimised; //!< Whether the game window starts out minimised, so that launching the game doesn't take input focus or cover other windows.

		bool m_DrawPostProcessBuffer = false; //!< Whether to draw the PostProcessBuffer while not in Activity. Resets on Frame Clear.

		int m_RenderResX; //!< Horizontal resolution the game frame is actually rendered at.
		int m_RenderResY; //!< Vertical resolution the game frame is actually rendered at.
		float m_RenderScale; //!< How many render pixels per logical game pixel.
		float m_RenderScaleSetting; //!< Render scale setting: 0 = Auto (follows presentation fit up to 2x, including combined multi-display fullscreen fit), otherwise one of 1, 1.5, 2, 3, 4. Independent of m_ResMultiplier (presentation fit).

#pragma region Initialize Breakdown
		/// Creates the main game window.
		void CreatePrimaryWindow();

		/// Initializes all opengl objects (textures, vbo, vao, and fbo).
		void InitializeOpenGL();

		/// Creates the main game window renderer's drawing surface.
		void CreateBackBufferTexture();

		/// Renders the quarter-resolution separable Gaussian blur used by frosted glass touch menus.
		/// @param sourceTextureId OpenGL texture id of the scene texture to blur.
		/// @param sourceWidth Width of the source texture in pixels.
		/// @param sourceHeight Height of the source texture in pixels.
		/// @param contentSerial Monotonic serial of the source content; 0 means the source is animated and must not be cached.
		void RenderGlassBlur(unsigned int sourceTextureId, int sourceWidth, int sourceHeight, uint64_t contentSerial);
#pragma endregion

#pragma region Resolution Handling
		void SetViewportLetterboxed();

		/// Updates the stored info of the display the primary window is currently positioned at.
		void UpdatePrimaryDisplayInfo();

		/// Gets the maximum available window bounds for a decorated window on the specified display.
		/// May not provide accurate results if the window is in fullscreen or has just been created.
		/// @param display The display to get the bounds for.
		/// @return The maximum available window bounds for a decorated window on the specified display.
		SDL_Rect GetUsableBoundsWithDecorations(int display);

		/// Calculates whether the given resolution and multiplier would create a maximized window.
		/// @param resX Game window width to check.
		/// @param resY Game window height to check.
		/// @param resMultiplier Game window resolution multiplier to check.
		/// @return Whether the given resolution and multiplier create a maximized window.
		bool IsResolutionMaximized(int resX, int resY, float resMultiplier);

		/// Checks whether the passed in resolution settings make sense. If not, overrides them to prevent crashes or unexpected behavior.
		/// @param resX Game window width to check.
		/// @param resY Game window height to check.
		/// @param resMultiplier Game window resolution multiplier to check.
		void ValidateResolution(int& resX, int& resY, float& resMultiplier) const;

		/// Attempts to revert to the previous resolution settings if the new ones failed for whatever reason. Will recursively attempt to revert to defaults if previous settings fail as well.
		/// @param revertToDefaults Whether to attempt to revert to defaults. Will be set by this.
		void AttemptToRevertToPreviousResolution(bool revertToDefaults = false);
#pragma endregion

#pragma region Multi-Display Handling
		/// Clears all the multi-display data, resetting the game to a single-window-single-display state.
		void ClearMultiDisplayData();

		/// Resize the window to enable fullscreen on multiple displays, using the arrangement info gathered during display mapping.
		/// @param resMultiplier Requested resolution multiplier.
		/// @return Whether all displays were created successfully.
		bool ChangeResolutionToMultiDisplayFullscreen(float resMultiplier);
#pragma endregion

#pragma region Display Switch Handling
		/// Handles focus gain when switching back to the game window.
		/// @param windowThatShouldTakeInputFocus The window that should take focus of input after all the windows are raised. This is only relevant in multi-display fullscreen.
		void DisplaySwitchIn(SDL_Window* windowThatShouldTakeInputFocus) const;

		/// Handles focus loss when switching away from the game window.
		/// Will temporarily disable positioning of the mouse so that when focus is switched back to the game window, the game window won't fly away because the user clicked the title bar of the window.
		void DisplaySwitchOut() const;
#pragma endregion

		/// Clears all the member variables of this WindowMan, effectively resetting the members of this abstraction level only.
		void Clear();

		// Disallow the use of some implicit methods.
		WindowMan(const WindowMan& reference) = delete;
		WindowMan& operator=(const WindowMan& rhs) = delete;
	};
} // namespace RTE
