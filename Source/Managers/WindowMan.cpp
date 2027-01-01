#include "WindowMan.h"
#include "RTEError.h"
#include "SDL3/SDL.h"
#include "SettingsMan.h"
#include "FrameMan.h"
#include "ActivityMan.h"
#include "UInputMan.h"
#include "ConsoleMan.h"
#include "PresetMan.h"
#include "PostProcessMan.h"
#include "MenuMan.h"
#include "RenderTarget.h"
#include "GLResourceMan.h"
#include "System.h"
#include "Profiler.h"

#include <algorithm>
#include <cmath>

#include "GLCheck.h"
#include <SDL3/SDL.h>
#include "GLHeader.h"
#include "raylib/raylib.h"
#include "raylib/rlgl.h"
#include "Shader.h"
#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/epsilon.hpp"
#include "tracy/Tracy.hpp"
#include "tracy/TracyOpenGL.hpp"

#include "GUI/imgui/imgui.h"
#include "GUI/imgui/backends/imgui_impl_sdl3.h"
#include "GUI/imgui/backends/imgui_impl_opengl3.h"
#ifdef __ANDROID__
#include <filesystem>
namespace {
	// ImGui is only used as a lightweight 2D draw list for the gameplay touch overlay; menus and settings are native CCCP GUI.
	void InitializeTouchOverlayFont() {
		ImGuiIO& io = ImGui::GetIO();
		int windowWidth = RTE::WindowMan::Instance().GetWindowResX();
		int windowHeight = RTE::WindowMan::Instance().GetWindowResY();
		if (windowWidth <= 0 || windowHeight <= 0) {
			windowWidth = 1920;
			windowHeight = 1080;
		}
		const float fontScale = std::clamp(std::min(static_cast<float>(windowWidth) / 1920.0F, static_cast<float>(windowHeight) / 1080.0F), 0.4F, 2.5F);
		const std::string regularPath = "Data/Base.rte/GUIs/Fonts/Inter-Regular.ttf";
		ImFont* font = nullptr;
		if (std::filesystem::exists(regularPath)) {
			ImFontConfig config;
			config.OversampleH = 2;
			config.OversampleV = 2;
			font = io.Fonts->AddFontFromFileTTF(regularPath.c_str(), 30.0F * fontScale, &config);
		}
		if (!font) {
			font = io.Fonts->AddFontDefault();
		}
		io.FontDefault = font;
	}
} // namespace
#endif

#ifdef __linux__
#include "Resources/cccp.xpm"
#include <SDL3_image/SDL_image.h>
#endif

using namespace RTE;

void SDLWindowDeleter::operator()(SDL_Window* window) const { SDL_DestroyWindow(window); }
void SDLRendererDeleter::operator()(SDL_Renderer* renderer) const { SDL_DestroyRenderer(renderer); }
void SDLTextureDeleter::operator()(SDL_Texture* texture) const { SDL_DestroyTexture(texture); }

void SDLContextDeleter::operator()(SDL_GLContext context) const { SDL_GL_DestroyContext(context); }

void WindowMan::Clear() {
	m_EventQueue.clear();
	m_FocusEventsDispatchedByMovingBetweenWindows = false;
	m_FocusEventsDispatchedByDisplaySwitchIn = false;

	m_PrimaryWindow.reset();
	m_BackBuffer32Texture = 0;
	m_HighResMenuTexture = 0;
	m_HighResMenuTextureWidth = 0;
	m_HighResMenuTextureHeight = 0;
	m_GlassBlurCacheValid = false;
	m_GlassBlurCacheSerial = 0;
	m_GlassBlurCacheSourceTextureId = 0;
	m_GlassBlurCacheSourceWidth = 0;
	m_GlassBlurCacheSourceHeight = 0;
	m_ScreenVAO = 0;
	m_ScreenVBO = 0;
	ClearMultiDisplayData();

	m_AnyWindowHasFocus = false;
	m_ResolutionChanged = false;

	m_NumDisplays = 0;
	m_MaxResX = 0;
	m_MaxResY = 0;
	m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.clear();
	m_CanMultiDisplayFullscreen = false;
	m_DisplayArrangmentLeftMostDisplayIndex = -1;
	m_DisplayArrangementLeftMostOffset = 0;
	m_DisplayArrangementTopMostOffset = 0;

	m_PrimaryWindowDisplayIndex = 0;
	m_PrimaryWindowDisplayWidth = 0;
	m_PrimaryWindowDisplayHeight = 0;
	m_ResX = c_DefaultResX;
	m_ResY = c_DefaultResY;
	m_ResMultiplier = 1;
	m_Fullscreen = false;
	m_EnableVSync = true;
	m_ReportedSwapIntervalFailure = false;
	m_ScreenScalingFilter = ScreenScalingFilter::Nearest;
	m_UseMultiDisplays = false;
	m_LaunchMinimised = false;
	m_DrawPostProcessBuffer = false;

	m_RenderResX = c_DefaultResX;
	m_RenderResY = c_DefaultResY;
	m_RenderScale = 1.0F;
	m_RenderScaleSetting = 0.0F;
	m_ViewportLeftOffset = 0;
	m_ViewportTopOffset = 0;
}

void WindowMan::ClearMultiDisplayData() {
	m_MultiDisplayTextureOffsets.clear();
	m_MultiDisplayProjections.clear();
	m_MultiDisplayWindows.clear();
}

WindowMan::WindowMan() {
	Clear();
}

WindowMan::~WindowMan() = default;

void WindowMan::Destroy() {
	ImGui_ImplOpenGL3_Shutdown();
	ImGui_ImplSDL3_Shutdown();
	ImGui::DestroyContext();
	GL_CHECK(glDeleteTextures(1, &m_BackBuffer32Texture));
	if (m_HighResMenuTexture) {
		GL_CHECK(glDeleteTextures(1, &m_HighResMenuTexture));
		m_HighResMenuTexture = 0;
		m_HighResMenuTextureWidth = 0;
		m_HighResMenuTextureHeight = 0;
	}
	GL_CHECK(glDeleteBuffers(1, &m_ScreenVBO));
	GL_CHECK(glDeleteVertexArrays(1, &m_ScreenVAO));
}

void WindowMan::Initialize() {
	// Loaded from SettingsMan before WindowMan initializes; 0 = Auto (follows presentation fit up to 2x), otherwise explicit scale.
	m_RenderScaleSetting = g_SettingsMan.GetRenderScale();

	SDL_free(SDL_GetDisplays(&m_NumDisplays));

	m_PrimaryWindowDisplayIndex = SDL_GetPrimaryDisplay();
	if (m_PrimaryWindowDisplayIndex == 0) {
		g_ConsoleMan.PrintString("ERROR: Failed to get primary display!" + std::string(SDL_GetError()));
		int count{0};
		SDL_DisplayID* displays = SDL_GetDisplays(&count);
		if (displays) {
			m_PrimaryWindowDisplayIndex = displays[0];
		} else {
			RTEAbort("No displays detetected somehow! " + std::string(SDL_GetError()));
		}
		SDL_free(displays);
	}

	SDL_Rect currentDisplayBounds{};
	SDL_GetDisplayBounds(m_PrimaryWindowDisplayIndex, &currentDisplayBounds);

	m_PrimaryWindowDisplayWidth = currentDisplayBounds.w;
	m_PrimaryWindowDisplayHeight = currentDisplayBounds.h;

	MapDisplays(false);

#ifdef __ANDROID__
	// The game is landscape-only; some devices report the display bounds in the current (possibly rotated) orientation.
	if (m_PrimaryWindowDisplayWidth < m_PrimaryWindowDisplayHeight) {
		std::swap(m_PrimaryWindowDisplayWidth, m_PrimaryWindowDisplayHeight);
	}
	if (m_MaxResX < m_MaxResY) {
		std::swap(m_MaxResX, m_MaxResY);
		m_MaxResMultiplier = std::min<float>(m_MaxResX / static_cast<float>(c_MinResX), m_MaxResY / static_cast<float>(c_MinResY));
	}
#endif

	ValidateResolution(m_ResX, m_ResY, m_ResMultiplier);
#ifdef __ANDROID__
	// Android apps are always fullscreen; SDL toggles the immersive sticky system UI mode for fullscreen windows.
	m_Fullscreen = true;

	// Match the default logical resolution to the device's aspect ratio at 2x scale so the frame fills the screen and renders at native resolution.
	if (m_ResX == c_DefaultResX && m_ResY == c_DefaultResY) {
		const int halfWidth = m_PrimaryWindowDisplayWidth / 2;
		const int halfHeight = m_PrimaryWindowDisplayHeight / 2;
		if (halfWidth >= c_MinResX && halfHeight >= c_MinResY && (halfWidth != m_ResX || halfHeight != m_ResY)) {
			m_ResX = halfWidth;
			m_ResY = halfHeight;
			m_ResMultiplier = 2.0F;
			g_SettingsMan.SetSettingsNeedOverwrite();
			g_ConsoleMan.PrintString("SYSTEM: Adjusted Android resolution to " + std::to_string(m_ResX) + "x" + std::to_string(m_ResY) + " (2x).");
		}
	}
#endif

	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#ifdef __ANDROID__
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
	CreatePrimaryWindow();
	InitializeOpenGL();

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
#ifndef __ANDROID__
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
#endif
	io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;

	ImGui::StyleColorsDark();
#ifdef __ANDROID__
	InitializeTouchOverlayFont();
#endif
	ImGui_ImplSDL3_InitForOpenGL(m_PrimaryWindow.get(), m_GLContext.get());
#ifdef __ANDROID__
	ImGui_ImplOpenGL3_Init("#version 300 es");
#else
	ImGui_ImplOpenGL3_Init("#version 330 core");
#endif
	ImGui_ImplOpenGL3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();

	CreateBackBufferTexture();
	m_ScreenBlitShader = std::make_unique<Shader>(g_PresetMan.GetFullModulePath("Base.rte/Shaders/ScreenBlit.vert"), g_PresetMan.GetFullModulePath("Base.rte/Shaders/ScreenBlit.frag"));
	m_ScreenUpscaleShader = std::make_unique<Shader>(g_PresetMan.GetFullModulePath("Base.rte/Shaders/ScreenUpscale.vert"), g_PresetMan.GetFullModulePath("Base.rte/Shaders/ScreenUpscale.frag"));
	m_GlassBlurShader = std::make_unique<Shader>(g_PresetMan.GetFullModulePath("Base.rte/Shaders/ScreenBlit.vert"), g_PresetMan.GetFullModulePath("Base.rte/Shaders/GlassBlur.frag"));

	// SDL is kinda dumb about the taskbar icon so we need to poll after creating the window for it to show up, otherwise there's no icon till it starts polling in the main menu loop.
	SDL_PollEvent(nullptr);

	m_PrimaryWindowDisplayIndex = SDL_GetDisplayForWindow(m_PrimaryWindow.get());

	if (FullyCoversAllDisplays()) {
		ChangeResolutionToMultiDisplayFullscreen(m_ResMultiplier);
	} else {
		SetViewportLetterboxed();
	}

	SDL_AddEventWatch((SDL_EventFilter)WindowMan::HandleWindowExposedEvent, nullptr);
}

void WindowMan::CreatePrimaryWindow() {
	std::string windowTitle = "Cortex Command Multiplatform";

#ifdef DEBUG_BUILD
	windowTitle += " (Full Debug)";
#elif MIN_DEBUG_BUILD
	windowTitle += " (Min Debug)";
#elif DEBUG_RELEASE_BUILD
	windowTitle += " (Debug Release)";
#elif PROFILING_BUILD
	windowTitle += " (Profiling)";
#endif

#ifdef TARGET_MACHINE_X86
	windowTitle += " (x86)";
#endif

	int windowPosX = (m_ResX * m_ResMultiplier <= m_PrimaryWindowDisplayWidth) ? SDL_WINDOWPOS_CENTERED : (m_MaxResX - (m_ResX * m_ResMultiplier)) / 2;
	int windowPosY = SDL_WINDOWPOS_CENTERED;

	SDL_PropertiesID windowProps = SDL_CreateProperties();
	RTEAssert(windowProps, "Unable to create window properties! " + std::string(SDL_GetError()));
	SDL_SetStringProperty(windowProps, SDL_PROP_WINDOW_CREATE_TITLE_STRING, windowTitle.c_str());
	SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, true);
	SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
	SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, m_Fullscreen);
	SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, System::IsInHeadlessMode());
	SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_MINIMIZED_BOOLEAN, m_LaunchMinimised);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_X_NUMBER, windowPosX);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_Y_NUMBER, windowPosY);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, m_ResX * m_ResMultiplier);
	SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, m_ResY * m_ResMultiplier);
	m_PrimaryWindow = std::shared_ptr<SDL_Window>(SDL_CreateWindowWithProperties(windowProps), SDLWindowDeleter());
	if (!m_PrimaryWindow) {
		RTEError::ShowMessageBox("Unable to create window because:\n" + std::string(SDL_GetError()) + "!\n\nTrying to revert to defaults!");

		m_ResX = c_DefaultResX;
		m_ResY = c_DefaultResY;
		m_ResMultiplier = 1;
		g_SettingsMan.SetSettingsNeedOverwrite();

		m_PrimaryWindow = std::shared_ptr<SDL_Window>(SDL_CreateWindow(windowTitle.c_str(), m_ResX * m_ResMultiplier, m_ResY * m_ResMultiplier, SDL_WINDOW_OPENGL), SDLWindowDeleter());
		if (!m_PrimaryWindow) {
			RTEAbort("Failed to create window because:\n" + std::string(SDL_GetError()));
		}
	}

	SDL_SetWindowMinimumSize(m_PrimaryWindow.get(), c_MinResX, c_MinResY);
#ifdef __ANDROID__
	SDL_SetWindowFullscreen(m_PrimaryWindow.get(), true);
#else
	SDL_GL_SwapWindow(m_PrimaryWindow.get());
#endif
	SDL_SetCursor(NULL);

	// Maximising a minimised window would bring it back up.
	if (!m_Fullscreen && !m_LaunchMinimised && IsResolutionMaximized(m_ResX, m_ResY, m_ResMultiplier)) {
		SDL_MaximizeWindow(m_PrimaryWindow.get());
	}

#if defined(__linux__) && !defined(__ANDROID__)
	SDL_Surface* iconSurface = IMG_ReadXPMFromArray(ccicon);
	if (iconSurface) {
		SDL_SetWindowIcon(m_PrimaryWindow.get(), iconSurface);
		SDL_DestroySurface(iconSurface);
	}
#endif
}

void WindowMan::InitializeOpenGL() {
	m_GLContext = std::unique_ptr<SDL_GLContextState, SDLContextDeleter>(SDL_GL_CreateContext(m_PrimaryWindow.get()));

	if (!m_GLContext) {
		RTEAbort("Failed to create OpenGL context because:\n" + std::string(SDL_GetError()));
	}

	if (!GLAD_LOAD_GL_FUNCTIONS((GLADloadfunc)SDL_GL_GetProcAddress)) {
		RTEAbort("Failed to load GL functions!");
	}

	ApplySwapInterval();

	rlLoadExtensions((void*)SDL_GL_GetProcAddress);
	rlglInit(m_ResX, m_ResY);

	GL_CHECK(glEnable(GL_BLEND));
	GL_CHECK(glEnable(GL_DEPTH_TEST));
	GL_CHECK(glGenBuffers(1, &m_ScreenVBO));
	GL_CHECK(glGenVertexArrays(1, &m_ScreenVAO));
	GL_CHECK(glBindVertexArray(m_ScreenVAO));
	GL_CHECK(glGenTextures(1, &m_BackBuffer32Texture));
	TracyGpuContext;
	Texture2D shapesTexture = {rlGetTextureIdDefault(), 1, 1, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
	SetShapesTexture(shapesTexture, {0.0f, 0.0f, 1.0f, 1.0f});
}

bool WindowMan::CanRebuildRenderTargets() const {
	if (g_ActivityMan.IsInActivity()) {
		return false;
	}
	const Activity* activity = g_ActivityMan.GetActivity();
	return activity == nullptr || activity->IsOver();
}

float WindowMan::ResolveRenderScale() const {
	if (m_RenderScaleSetting > 0.0F) {
		return std::clamp(m_RenderScaleSetting, 1.0F, 4.0F);
	}

	// Auto: follow the presentation fit of the game canvas, capped at 2x to bound memory use. Multi-display fullscreen presents the
	// canvas across the combined display arrangement (m_MaxResX x m_MaxResY), so the fit must be computed from that combined size
	// instead of the primary window's single display; this also covers the pending state during Initialize, before
	// ChangeResolutionToMultiDisplayFullscreen creates the additional windows. Single-display presentation uses the primary window's
	// pixel size directly (the same letterboxed fit as SetViewportLetterboxed), because CreateBackBufferTexture runs before
	// SetViewportLetterboxed during Initialize. Deliberate resolution applies and explicit render-scale applies (including
	// re-selecting Auto) re-resolve it; single-display live window resizes and fullscreen toggles stay render-neutral; switching
	// multi-display fullscreen re-resolves Auto only when no non-ended Activity exists.
	const bool multiDisplayFullscreen = !m_MultiDisplayWindows.empty() || FullyCoversAllDisplays();
	float presentationFit = 0.0F;
	if (multiDisplayFullscreen) {
		if (m_MaxResX > 0 && m_MaxResY > 0 && m_ResX > 0 && m_ResY > 0) {
			const double aspectRatio = m_ResX / static_cast<double>(m_ResY);
			int width = m_MaxResX;
			int height = static_cast<int>(m_MaxResX / aspectRatio + 0.5);
			if (height > m_MaxResY) {
				height = m_MaxResY;
				width = static_cast<int>(height * aspectRatio + 0.5);
			}
			presentationFit = width / static_cast<float>(m_ResX);
		}
	} else if (m_PrimaryWindow) {
		int windowW = 0;
		int windowH = 0;
		SDL_GetWindowSizeInPixels(m_PrimaryWindow.get(), &windowW, &windowH);
		if (windowW > 0 && windowH > 0 && m_ResX > 0 && m_ResY > 0) {
			const double aspectRatio = m_ResX / static_cast<double>(m_ResY);
			int width = windowW;
			int height = static_cast<int>(windowW / aspectRatio + 0.5);
			if (height > windowH) {
				height = windowH;
				width = static_cast<int>(height * aspectRatio + 0.5);
			}
			presentationFit = width / static_cast<float>(m_ResX);
		}
	}
	if (presentationFit <= 0.0F) {
		presentationFit = m_ResMultiplier;
	}
	return std::clamp(presentationFit, 1.0F, 2.0F);
}

bool WindowMan::ApplyRenderScale(float setting) {
	// Render target rebuilds are only safe when no Activity exists that could still hold GUI resources caching render/HUD buffers
	// (the Display tab is hidden in pause for this reason); see CanRebuildRenderTargets.
	if (!m_PrimaryWindow || !m_GLContext || !CanRebuildRenderTargets() || m_ResX <= 0 || m_ResY <= 0) {
		return false;
	}
	const float normalizedSetting = SettingsMan::NormalizeRenderScale(setting);

	m_RenderScaleSetting = normalizedSetting;
	g_SettingsMan.SetRenderScale(normalizedSetting);

	// Skip the rebuild when the resolved render scale and render dimensions are already in effect (for example when a preset only changes glass/HUD/frame limit, or Auto resolves to the current explicit scale).
	const float resolvedScale = ResolveRenderScale();
	const int resolvedResX = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_ResX) * resolvedScale)));
	const int resolvedResY = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_ResY) * resolvedScale)));
	if (m_ScreenBuffer && m_CompositeBuffer && resolvedScale == m_RenderScale && resolvedResX == m_RenderResX && resolvedResY == m_RenderResY) {
		return true;
	}

	// Multi-display fullscreen can leave another window's context current, so make the primary context current before rebuilding GL resources.
	SDL_GL_MakeCurrent(m_PrimaryWindow.get(), m_GLContext.get());
	CreateBackBufferTexture();
	g_FrameMan.CreateBackBuffers();
	g_PostProcessMan.CreateGLBackBuffers();
	// Lets RunMenuLoop rebuild menus/console/loading splash on the next update, matching the ChangeResolution flow.
	m_ResolutionChanged = true;
	return true;
}

void WindowMan::CreateBackBufferTexture() {
	// Render the whole game frame at the resolved render scale, independent of the presentation window fit (m_ResMultiplier).
	// Fractional scales (such as 1.5x) are supported; explicit settings snap to 1/1.5/2/3/4 and Auto resolves to 1..2.
	m_RenderScale = ResolveRenderScale();
	m_RenderResX = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_ResX) * m_RenderScale)));
	m_RenderResY = std::max(1, static_cast<int>(std::lround(static_cast<float>(m_ResY) * m_RenderScale)));

	// These 2D composition targets never use depth; skip their depth attachments. All render passes into them run with depth testing disabled.
	m_ScreenBuffer = std::make_unique<RenderTarget>(FloatRect(0, 0, m_RenderResX, m_RenderResY), FloatRect(0, 0, m_RenderResX, m_RenderResY),
	                                                32, Texture2D{0, 0, 0, 0, -1}, false, FloatRect(0, 0, m_ResX, m_ResY), false);
	m_CompositeBuffer = std::make_unique<RenderTarget>(FloatRect(0, 0, m_RenderResX, m_RenderResY), FloatRect(0, 0, m_RenderResX, m_RenderResY),
	                                                   32, Texture2D{0, 0, 0, 0, -1}, false, FloatRect(0, 0, m_ResX, m_ResY), false);

	// The screen buffer is displayed at 1:1 (or gently downscaled), so bilinear is the right filter here; the ScreenBlit
	// pass also enables its anti-aliased sampling, which keeps the upscaled menu (base includes the render-scale buffer) smooth.
	GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_ScreenBuffer->GetColorTexture().id));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR));

	GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_BackBuffer32Texture));
	GL_CHECK(glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, m_ResX, m_ResY, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR));
}

int WindowMan::GetWindowResX() {
	int w, h;
	SDL_GetWindowSizeInPixels(m_PrimaryWindow.get(), &w, &h);
	return w;
}

int WindowMan::GetWindowResY() {
	int w, h;
	SDL_GetWindowSizeInPixels(m_PrimaryWindow.get(), &w, &h);
	return h;
}

void WindowMan::SetScreenScalingFilter(int filter) {
	m_ScreenScalingFilter = std::clamp(filter, 0, static_cast<int>(ScreenScalingFilter::ScreenScalingFilterCount) - 1);
	if (m_ScreenBuffer) {
		GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_ScreenBuffer->GetColorTexture().id));
		// The frame is rendered at its own resolution now, so the buffer only ever needs a plain resample (usually 1:1).
		GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR));
		GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR));
	}
}

void WindowMan::SetVSyncEnabled(bool enable) {
	m_EnableVSync = enable;
	// Legacy EnableVSync property: kept read/written for Settings.ini compatibility. FrameLimit is authoritative for pacing, so just refresh the interval request.
	ApplySwapInterval();
}

void WindowMan::ApplySwapInterval() {
	// FrameLimit controls pacing: Display -> VSync (interval 1); 60 -> interval 0 plus the sleep limiter in Main.cpp; Unlimited -> interval 0, no limiter.
	// Windowed VSync is honored on every platform; the old Windows windowed interval-0 workaround (DWM stutter, SDL issue #5797) is gone because FrameLimit 60 is the default.
	const bool displaySync = g_SettingsMan.GetFrameLimitMode() == SettingsMan::FrameLimitDisplay;
	const int swapInterval = displaySync ? 1 : 0;
	if (!SDL_GL_SetSwapInterval(swapInterval) && !m_ReportedSwapIntervalFailure) {
		m_ReportedSwapIntervalFailure = true;
		const std::string errorDetail = SDL_GetError();
		std::string message = "WARNING: Failed to set GL swap interval to " + std::to_string(swapInterval) + " (" + (errorDetail.empty() ? "unknown error" : errorDetail) + ").";
		if (displaySync) {
			message += " Display (VSync) pacing may run uncapped.";
		} else {
			message += " Frame pacing continues via the frame limiter.";
		}
		g_ConsoleMan.PrintString(message);
	}
}

void WindowMan::RefocusWindow() const {
	SDL_RaiseWindow(m_PrimaryWindow.get());
}

void WindowMan::UpdatePrimaryDisplayInfo() {
	m_PrimaryWindowDisplayIndex = SDL_GetDisplayForWindow(m_PrimaryWindow.get());

	SDL_Rect currentDisplayBounds;
	SDL_GetDisplayBounds(m_PrimaryWindowDisplayIndex, &currentDisplayBounds);

	m_PrimaryWindowDisplayWidth = currentDisplayBounds.w;
	m_PrimaryWindowDisplayHeight = currentDisplayBounds.h;
}

SDL_Rect WindowMan::GetUsableBoundsWithDecorations(int display) {
	if (m_Fullscreen) {
		SDL_Rect displayBounds;
		SDL_GetDisplayBounds(display, &displayBounds);
		return displayBounds;
	}
	SDL_Rect displayBounds;
	SDL_GetDisplayUsableBounds(display, &displayBounds);

	int top, left, bottom, right;
	SDL_GetWindowBordersSize(m_PrimaryWindow.get(), &top, &left, &bottom, &right);
	displayBounds.x += left;
	displayBounds.y += top;
	displayBounds.w -= left + right;
	displayBounds.h -= top + bottom;
	return displayBounds;
}

bool WindowMan::IsResolutionMaximized(int resX, int resY, float resMultiplier) {
	SDL_Rect displayBounds = GetUsableBoundsWithDecorations(m_PrimaryWindowDisplayIndex);
	if (resMultiplier == 1) {
		return (resX == displayBounds.w) && (resY == displayBounds.h);
	} else {
		return glm::epsilonEqual<float>(resX * resMultiplier, displayBounds.w, resMultiplier) && glm::epsilonEqual<float>(resY * resMultiplier, displayBounds.h, resMultiplier);
	}
}

void WindowMan::MapDisplays(bool updatePrimaryDisplayInfo) {
	auto setSingleDisplayMode = [this](const std::string& errorMsg = "") {
		m_MaxResX = m_PrimaryWindowDisplayWidth;
		m_MaxResY = m_PrimaryWindowDisplayHeight;
		m_MaxResMultiplier = std::min<float>(m_MaxResX / static_cast<float>(c_MinResX), m_MaxResY / static_cast<float>(c_MinResY));
		m_NumDisplays = 1;
		m_DisplayArrangementLeftMostOffset = -1;
		m_DisplayArrangementTopMostOffset = -1;
		m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.clear();
		m_CanMultiDisplayFullscreen = false;
		m_UseMultiDisplays = false;
		if (!errorMsg.empty()) {
			RTEError::ShowMessageBox("Failed to map displays for multi-display fullscreen because:\n\n" + errorMsg + "!\n\nFullscreen will be limited to the display the window is positioned at!");
		}
	};

	if (updatePrimaryDisplayInfo) {
		UpdatePrimaryDisplayInfo();
	}

	SDL_DisplayID* displays = SDL_GetDisplays(&m_NumDisplays);

#ifdef __ANDROID__
	// Android apps always own the single activity surface; multi-display window arrangements do not apply.
	m_UseMultiDisplays = false;
#endif
	if (!m_UseMultiDisplays || m_NumDisplays == 1) {
		setSingleDisplayMode();
		return;
	}

	m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.clear();

	int leftMostOffset = 0;
	int topMostOffset = std::numeric_limits<int>::max();
	int maxHeight = std::numeric_limits<int>::min();
	int totalWidth = 0;

	for (int i = 0; i < m_NumDisplays; ++i) {
		SDL_Rect displayBounds;
		if (SDL_GetDisplayBounds(displays[i], &displayBounds)) {
			m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.emplace_back(displays[i], displayBounds);

			leftMostOffset = std::min(leftMostOffset, displayBounds.x);
			topMostOffset = std::min(topMostOffset, displayBounds.y);
			maxHeight = std::max(maxHeight, displayBounds.h);

			totalWidth += displayBounds.w;
		} else {
			setSingleDisplayMode("Failed to get resolution of display " + std::to_string(displays[i]) + "!");
			return;
		}
	}

	if (m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.size() == 1) {
		setSingleDisplayMode("Somehow ended up with only one valid display even though " + std::to_string(m_NumDisplays) + " are available!");
		return;
	}

	std::stable_sort(m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.begin(), m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen.end(),
	                 [](auto left, auto right) {
		                 return left.second.x < right.second.x;
	                 });

	for (const auto& [displayIndex, displayBounds]: m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen) {
		// Translate display offsets to backbuffer offsets, where the top left corner is (0,0) to figure out if the display arrangement is unreasonable garbage, i.e not top or bottom edge aligned.
		// If any of the translated offsets ends up negative, or over-positive for the Y offset, disallow going into multi-display fullscreen
		// because we'll just end up with an access violation when trying to read from the backbuffer pixel array during rendering.
		// In odd display size arrangements this is valid as long as the misaligned display is somewhere between the top and bottom edge of the tallest display, as the translated offset will remain in bounds.
		int translatedOffsetX = (displayBounds.x - leftMostOffset);
		int translatedOffsetY = (displayBounds.y - topMostOffset);
		if (translatedOffsetX < 0 || translatedOffsetY < 0 || translatedOffsetY + displayBounds.h > maxHeight) {
			setSingleDisplayMode("Bad display alignment detected!\nMulti-display fullscreen currently supports only horizontal arrangements where all displays are either top or bottom edge aligned!");
			return;
		}
	}

	for (const auto& [displayIndex, displayBounds]: m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen) {
#if SDL_VERSION_ATLEAST(2, 24, 0)
		m_DisplayArrangmentLeftMostDisplayIndex = SDL_GetDisplayForRect(&displayBounds);
		if (m_DisplayArrangmentLeftMostDisplayIndex >= 0) {
#else
		// This doesn't return the nearest display index to the point but should still be reliable enough for reasonable display arrangements.
		SDL_Point testPoint = {leftMostOffset + 1, topMostOffset + 1};
		if (SDL_PointInRect(&testPoint, &displayBounds) == true) {
#endif
			m_DisplayArrangmentLeftMostDisplayIndex = displayIndex;
			break;
		}
	}

	if (m_DisplayArrangmentLeftMostDisplayIndex >= 0) {
		m_MaxResX = totalWidth;
		m_MaxResY = maxHeight;
		m_MaxResMultiplier = std::min<float>(m_MaxResX / static_cast<float>(c_MinResX), m_MaxResY / static_cast<float>(c_MinResY));
		m_DisplayArrangementLeftMostOffset = leftMostOffset;
		m_DisplayArrangementTopMostOffset = topMostOffset;
		m_CanMultiDisplayFullscreen = true;
	} else {
		setSingleDisplayMode("Unable to determine left-most display index!");
	}
}

void WindowMan::ValidateResolution(int& resX, int& resY, float& resMultiplier) const {
#ifdef __ANDROID__
	// Never show blocking desktop message boxes on Android; silently clamp invalid values instead.
	if (resX < resY) {
		std::swap(resX, resY);
		g_SettingsMan.SetSettingsNeedOverwrite();
	}
	if (resX < c_MinResX || resY < c_MinResY) {
		resX = std::max(resX, c_MinResX);
		resY = std::max(resY, c_MinResY);
		g_SettingsMan.SetSettingsNeedOverwrite();
	}
	const float maxMultiplier = std::max(1.0F, m_MaxResMultiplier);
	if (resMultiplier > maxMultiplier) {
		resMultiplier = std::min(2.0F, maxMultiplier);
		g_SettingsMan.SetSettingsNeedOverwrite();
	}
	return;
#endif
	if (resX < c_MinResX || resY < c_MinResY) {
		resX = c_MinResX;
		resY = c_MinResY;
		resMultiplier = 1.0f;
		RTEError::ShowMessageBox("Resolution too low, overriding to fit!");
		g_SettingsMan.SetSettingsNeedOverwrite();
	} else if (resMultiplier > m_MaxResMultiplier) {
		resMultiplier = 1.0f;
		RTEError::ShowMessageBox("Resolution multiplier too high, overriding to fit!");
		g_SettingsMan.SetSettingsNeedOverwrite();
	}
}

void WindowMan::SetViewportLetterboxed() {
	int windowW, windowH;
	SDL_GetWindowSizeInPixels(m_PrimaryWindow.get(), &windowW, &windowH);
	double aspectRatio = m_ResX / static_cast<double>(m_ResY);
	int width = windowW;
	int height = (windowW / aspectRatio) + 0.5F;

	if (height > windowH) {
		height = windowH;
		width = (height * aspectRatio) + 0.5F;
	}

	m_ResMultiplier = width / static_cast<float>(m_ResX);

	int offsetX = (windowW / 2) - (width / 2);
	int offsetY = (windowH / 2) - (height / 2);
	m_PrimaryWindowViewport = std::make_unique<SDL_Rect>(offsetX, windowH - offsetY - height, width, height);
	m_ViewportLeftOffset = offsetX;
	m_ViewportTopOffset = offsetY;
}

Vector WindowMan::WindowToGamePosition(const Vector& windowPosition) const {
	const float multiplier = std::max(0.001F, m_ResMultiplier);
	return Vector((windowPosition.GetX() - static_cast<float>(m_ViewportLeftOffset)) / multiplier,
	              (windowPosition.GetY() - static_cast<float>(m_ViewportTopOffset)) / multiplier);
}

Vector WindowMan::GameToWindowPosition(const Vector& gamePosition) const {
	return Vector(gamePosition.GetX() * m_ResMultiplier + static_cast<float>(m_ViewportLeftOffset),
	              gamePosition.GetY() * m_ResMultiplier + static_cast<float>(m_ViewportTopOffset));
}

void WindowMan::AttemptToRevertToPreviousResolution(bool revertToDefaults) {
	auto setDefaultResSettings = [this]() {
		m_ResX = c_DefaultResX;
		m_ResY = c_DefaultResY;
		m_ResMultiplier = 1;
		g_SettingsMan.UpdateSettingsFile();
	};

	bool fullscreen = true;

	if ((m_ResX * m_ResMultiplier >= m_MaxResX) && (m_ResY * m_ResMultiplier >= m_MaxResY)) {
		setDefaultResSettings();
		fullscreen = false;
	}
	SDL_SetWindowSize(m_PrimaryWindow.get(), m_ResX * m_ResMultiplier, m_ResY * m_ResMultiplier);

	if (!m_Fullscreen) {
		fullscreen = false;
		SDL_SetWindowBordered(m_PrimaryWindow.get(), true);
		SDL_SetWindowPosition(m_PrimaryWindow.get(), SDL_WINDOWPOS_CENTERED_DISPLAY(m_PrimaryWindowDisplayIndex), SDL_WINDOWPOS_CENTERED_DISPLAY(m_PrimaryWindowDisplayIndex));
	}

	bool result = SDL_SetWindowFullscreen(m_PrimaryWindow.get(), fullscreen) == 0;
	if (!result && !revertToDefaults) {
		RTEError::ShowMessageBox("Failed to revert to previous resolution settings!\nAttempting to revert to defaults!");
		setDefaultResSettings();
		AttemptToRevertToPreviousResolution(true);
	} else if (!result) {
		RTEAbort("Failed to revert to previous resolution or defaults because: \n" + std::string(SDL_GetError()) + "!");
	}
}

void WindowMan::ChangeResolution(int newResX, int newResY, float newResMultiplier, bool fullscreen, bool displaysAlreadyMapped) {

	if (m_ResX == newResX && m_ResY == newResY && glm::epsilonEqual(m_ResMultiplier, newResMultiplier, glm::epsilon<float>()) && m_Fullscreen == fullscreen) {
		return;
	}

#ifdef __ANDROID__
	// The Android surface size is controlled by the system; only the logical game resolution and render buffers change.
	ValidateResolution(newResX, newResY, newResMultiplier);
	m_ResX = newResX;
	m_ResY = newResY;
	m_Fullscreen = true;
	m_ResolutionChanged = true;
	SetViewportLetterboxed();
	CreateBackBufferTexture();
	g_FrameMan.CreateBackBuffers();
	g_PostProcessMan.CreateGLBackBuffers();
	ApplySwapInterval();
	g_SettingsMan.UpdateSettingsFile();
	return;
#endif

	bool onlyResMultiplierChange = (m_ResX == newResX) && (m_ResY == newResY);

	SDL_GL_MakeCurrent(m_PrimaryWindow.get(), m_GLContext.get());
	ClearMultiDisplayData();

	if (!displaysAlreadyMapped) {
		MapDisplays();
	}
	ValidateResolution(newResX, newResY, newResMultiplier);

	bool newResFullyCoversAllDisplays = fullscreen && m_UseMultiDisplays && m_CanMultiDisplayFullscreen && (m_NumDisplays > 1);

	bool recoveredToPreviousSettings = false;

	if ((newResFullyCoversAllDisplays && !ChangeResolutionToMultiDisplayFullscreen(newResMultiplier)) || (fullscreen && !SDL_SetWindowFullscreen(m_PrimaryWindow.get(), true))) {
		RTEError::ShowMessageBox("Failed to switch to new resolution!\nAttempting to revert to previous settings!");
		AttemptToRevertToPreviousResolution();
		recoveredToPreviousSettings = true;
	} else if (!fullscreen && !newResFullyCoversAllDisplays) {
		SDL_SetWindowFullscreen(m_PrimaryWindow.get(), 0);
		if (IsResolutionMaximized(newResX, newResY, newResMultiplier)) {
			SDL_MaximizeWindow(m_PrimaryWindow.get());
		} else {
			SDL_RestoreWindow(m_PrimaryWindow.get());
			SDL_GL_SwapWindow(m_PrimaryWindow.get());
		}
		SDL_SetWindowSize(m_PrimaryWindow.get(), newResX * newResMultiplier, newResY * newResMultiplier);
		SDL_SetWindowBordered(m_PrimaryWindow.get(), true);
		SDL_SetWindowPosition(m_PrimaryWindow.get(), SDL_WINDOWPOS_CENTERED_DISPLAY(m_PrimaryWindowDisplayIndex), SDL_WINDOWPOS_CENTERED_DISPLAY(m_PrimaryWindowDisplayIndex));
		SDL_SetWindowMinimumSize(m_PrimaryWindow.get(), c_MinResX, c_MinResY);
	}
	if (!recoveredToPreviousSettings) {
		m_ResX = newResX;
		m_ResY = newResY;
		m_ResMultiplier = newResMultiplier;
		m_Fullscreen = fullscreen;
		g_SettingsMan.UpdateSettingsFile();
	}

	if (onlyResMultiplierChange) {
		if (!newResFullyCoversAllDisplays) {
			m_ResolutionChanged = true;
			SetViewportLetterboxed();
			CreateBackBufferTexture();
			g_FrameMan.CreateBackBuffers();
			g_PostProcessMan.CreateGLBackBuffers();
		} else if (!recoveredToPreviousSettings && m_RenderScaleSetting <= 0.0F && ResolveRenderScale() != m_RenderScale && CanRebuildRenderTargets()) {
			// Multi-display fullscreen keeps the logical resolution, but Auto follows the combined multi-display presentation fit,
			// so switching into it can change the resolved render scale even without a logical resolution change. While a non-ended
			// Activity exists, skip the rebuild (render targets stay unchanged; Auto re-resolves on the next allowed apply).
			m_ResolutionChanged = true;
			CreateBackBufferTexture();
			g_FrameMan.CreateBackBuffers();
			g_PostProcessMan.CreateGLBackBuffers();
		}
		g_ConsoleMan.PrintString("SYSTEM: Switched to different resolution multiplier.");
	} else {
		m_ResolutionChanged = true;
		SetViewportLetterboxed();
		CreateBackBufferTexture();
		g_FrameMan.CreateBackBuffers();
		g_PostProcessMan.CreateGLBackBuffers();
	}
	ApplySwapInterval();
	g_ConsoleMan.PrintString("SYSTEM: " + std::string(!recoveredToPreviousSettings ? "Switched to different resolution." : "Failed to switch to different resolution. Reverted to previous settings."));
}

void WindowMan::ToggleFullscreen() {
#ifdef __ANDROID__
	// Android windows are always fullscreen.
	SetViewportLetterboxed();
	return;
#endif
	bool fullscreen = !m_Fullscreen;

	MapDisplays();

	if (fullscreen && m_UseMultiDisplays && m_CanMultiDisplayFullscreen && (m_NumDisplays > 1)) {
		double aspectRatio = m_ResX / static_cast<double>(m_ResY);
		double maxAspectRatio = m_MaxResX / static_cast<double>(m_MaxResY);
		if (glm::epsilonNotEqual(aspectRatio, maxAspectRatio, glm::epsilon<double>())) {
			RTEError::ShowMessageBox("Switching to multi display fullscreen would result in letterboxing, please disable multiple displays in settings or switch to fullscreen manually!");
			return;
		}
		ChangeResolution(m_ResX, m_ResY, m_ResMultiplier, fullscreen, true);
	}

	if (!fullscreen) {
		SDL_SetWindowFullscreen(m_PrimaryWindow.get(), 0);
		SDL_SetWindowMinimumSize(m_PrimaryWindow.get(), c_MinResX, c_MinResY);
	} else {
		SDL_SetWindowFullscreen(m_PrimaryWindow.get(), true);
	}
	m_Fullscreen = fullscreen;

	ApplySwapInterval();
	SetViewportLetterboxed();
}

bool WindowMan::ChangeResolutionToMultiDisplayFullscreen(float resMultiplier) {
	if (!m_CanMultiDisplayFullscreen) {
		return false;
	}
	int windowPrevPositionX = 0;
	int windowPrevPositionY = 0;
	SDL_GetWindowPosition(m_PrimaryWindow.get(), &windowPrevPositionX, &windowPrevPositionY);

	// Move the window to the detected leftmost display to avoid all the headaches.
	if (m_PrimaryWindowDisplayIndex != m_DisplayArrangmentLeftMostDisplayIndex) {
		SDL_SetWindowPosition(m_PrimaryWindow.get(), SDL_WINDOWPOS_CENTERED_DISPLAY(m_DisplayArrangmentLeftMostDisplayIndex), SDL_WINDOWPOS_CENTERED_DISPLAY(m_DisplayArrangmentLeftMostDisplayIndex));
		m_PrimaryWindowDisplayIndex = m_DisplayArrangmentLeftMostDisplayIndex;
	}

	bool errorSettingFullscreen = false;

	for (const auto& [displayIndex, displayBounds]: m_ValidDisplayIndicesAndBoundsForMultiDisplayFullscreen) {
		int displayOffsetX = displayBounds.x;
		int displayOffsetY = displayBounds.y;
		int displayWidth = displayBounds.w;
		int displayHeight = displayBounds.h;

		SDL_PropertiesID windowProps = SDL_CreateProperties();
		RTEAssert(windowProps, "Failed to create properties!" + std::string(SDL_GetError()));
		if (displayIndex == m_PrimaryWindowDisplayIndex) {
			m_MultiDisplayWindows.emplace_back(m_PrimaryWindow);
		} else {
			SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_X_NUMBER, displayOffsetX);
			SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_Y_NUMBER, displayOffsetY);
			SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, displayHeight);
			SDL_SetNumberProperty(windowProps, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, displayWidth);
			SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, true);
			SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, true);
			SDL_SetBooleanProperty(windowProps, SDL_PROP_WINDOW_CREATE_UTILITY_BOOLEAN, true);

			m_MultiDisplayWindows.emplace_back(SDL_CreateWindowWithProperties(windowProps), SDLWindowDeleter());
			if (m_MultiDisplayWindows.back()) {
			} else {
				errorSettingFullscreen = true;
			}
			if (errorSettingFullscreen) {
				break;
			}
		}

		int textureOffsetX = (displayOffsetX - m_DisplayArrangementLeftMostOffset);
		int textureOffsetY = (displayOffsetY - m_DisplayArrangementTopMostOffset);

		glm::mat4 textureOffset = glm::translate(glm::mat4(1), {m_DisplayArrangementLeftMostOffset, m_DisplayArrangementTopMostOffset, 0.0f});
		textureOffset = glm::scale(textureOffset, {m_MaxResX * 0.5f, m_MaxResY * 0.5f, 1.0f});
		textureOffset = glm::translate(textureOffset, {1.0f, 1.0f, 0.0f}); // Shift the quad so we're scaling from top left instead of center.

		m_MultiDisplayTextureOffsets.emplace_back(textureOffset);
		glm::mat4 projection = glm::ortho(static_cast<float>(textureOffsetX), static_cast<float>(textureOffsetX + displayWidth), static_cast<float>(textureOffsetY), static_cast<float>(textureOffsetY + displayHeight), -1.0f, 1.0f);
		m_MultiDisplayProjections.emplace_back(projection);
	}

	if (errorSettingFullscreen) {
		ClearMultiDisplayData();
		SDL_SetWindowPosition(m_PrimaryWindow.get(), windowPrevPositionX, windowPrevPositionY);
		return false;
	}

	SDL_SetWindowFullscreen(m_PrimaryWindow.get(), true);
	return true;
}

void WindowMan::DisplaySwitchIn(SDL_Window* windowThatShouldTakeInputFocus) const {
	g_UInputMan.DisableMouseMoving(false);
	g_UInputMan.DisableKeys(false);

	if (!m_MultiDisplayWindows.empty()) {
		for (const auto& window: m_MultiDisplayWindows) {
			SDL_RaiseWindow(window.get());
		}
		SDL_RaiseWindow(windowThatShouldTakeInputFocus);
	} else {
		SDL_RaiseWindow(m_PrimaryWindow.get());
	}

	SDL_HideCursor();
}

void WindowMan::DisplaySwitchOut() const {
	g_UInputMan.DisableMouseMoving(true);
	g_UInputMan.DisableKeys(true);

	SDL_ShowCursor();
	// Sometimes the cursor will not be visible after disabling relative mode. Setting it to nullptr forces it to redraw, though this doesn't always work either.
	SDL_SetCursor(nullptr);
}

bool WindowMan::HandleWindowExposedEvent(void* userdata, SDL_Event* event) {
	if (event->type == SDL_EVENT_WINDOW_EXPOSED) {
		g_WindowMan.SetViewportLetterboxed();
		g_WindowMan.ClearBackbuffer(false);
		g_WindowMan.UploadFrame();
	}

	return true;
}

void WindowMan::QueueWindowEvent(const SDL_Event& windowEvent) {
	m_EventQueue.emplace_back(windowEvent);
}

void WindowMan::Update() {
	PROFILE_SCOPE("WindowMan Update");
	// Some bullshit we have to deal with to correctly focus windows in multi-display fullscreen so mouse binding/unbinding works correctly. Not relevant for single window.
	// This is SDL's fault for not having handling to raise a window so it's top-most without taking focus of it.
	// Don't process any focus events this update if either of these has been set in the previous one.
	// Having two flags is a bit redundant but better be safe than recursively raising windows and taking focus and pretty much locking up your whole shit so the only thing you can do about it is sign out to terminate this.
	// Clearing the queue here is just us not handling the events on our end. Whatever they are and do and wherever they propagate to is handled by SDL_PollEvent earlier.
	if (m_FocusEventsDispatchedByDisplaySwitchIn || m_FocusEventsDispatchedByMovingBetweenWindows) {
		m_EventQueue.clear();

		m_FocusEventsDispatchedByDisplaySwitchIn = false;
		m_FocusEventsDispatchedByMovingBetweenWindows = false;
		return;
	}

	SDL_Event windowEvent;
	for (std::vector<SDL_Event>::const_iterator eventIterator = m_EventQueue.begin(); eventIterator != m_EventQueue.end(); eventIterator++) {
		windowEvent = *eventIterator;
		int windowID = windowEvent.window.windowID;

		switch (windowEvent.type) {
			case SDL_EVENT_WINDOW_MOUSE_ENTER:
				if (SDL_GetWindowID(SDL_GetMouseFocus()) > 0 && m_AnyWindowHasFocus && FullyCoversAllDisplays()) {
					for (const auto& window: m_MultiDisplayWindows) {
						SDL_RaiseWindow(window.get());
					}
					SDL_RaiseWindow(SDL_GetWindowFromID(windowID));
					m_AnyWindowHasFocus = true;
					m_FocusEventsDispatchedByMovingBetweenWindows = true;
				}
				break;
			case SDL_EVENT_WINDOW_FOCUS_GAINED:
				DisplaySwitchIn(SDL_GetWindowFromID(windowID));
				m_AnyWindowHasFocus = true;
				m_FocusEventsDispatchedByDisplaySwitchIn = true;
				break;
			case SDL_EVENT_WINDOW_FOCUS_LOST:
				DisplaySwitchOut();
				m_AnyWindowHasFocus = false;
				m_FocusEventsDispatchedByDisplaySwitchIn = false;
				m_FocusEventsDispatchedByMovingBetweenWindows = false;
				break;
			case SDL_EVENT_WINDOW_RESIZED:
			case SDL_WINDOW_MAXIMIZED:
				SetViewportLetterboxed();
				break;
			default:
				break;
		}
	}
	m_EventQueue.clear();
}

void WindowMan::ClearBackbuffer(bool clearFrameMan) {
	GL_CHECK(glBindFramebuffer(GL_FRAMEBUFFER, 0));
	GL_CHECK(glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT));
	if (clearFrameMan) {
		g_FrameMan.ClearBackBuffer32();
	}
	GL_CHECK(glActiveTexture(GL_TEXTURE0));
	GL_CHECK(glBindTexture(GL_TEXTURE_2D, 0));
	GL_CHECK(glActiveTexture(GL_TEXTURE1));
	GL_CHECK(glBindTexture(GL_TEXTURE_2D, 0));
	m_DrawPostProcessBuffer = false;
}

void WindowMan::RenderGlassBlur(unsigned int sourceTextureId, int sourceWidth, int sourceHeight, uint64_t contentSerial) {
	if (!m_GlassBlurShader || sourceTextureId == 0 || sourceWidth <= 0 || sourceHeight <= 0) {
		return;
	}
	const int blurWidth = std::max(1, sourceWidth / 4);
	const int blurHeight = std::max(1, sourceHeight / 4);
	const bool buffersMatch = m_GlassBlurBufferA && m_GlassBlurBufferB && m_GlassBlurWidth == blurWidth && m_GlassBlurHeight == blurHeight;
	if (!buffersMatch) {
		const FloatRect blurRect(0.0F, 0.0F, static_cast<float>(blurWidth), static_cast<float>(blurHeight));
		// Depthless: the blur passes draw full opaque quads with depth testing and blending disabled.
		m_GlassBlurBufferA = std::make_shared<RenderTarget>(blurRect, blurRect, 32, Texture2D{0, 0, 0, 0, -1}, false, FloatRect(), false);
		m_GlassBlurBufferB = std::make_shared<RenderTarget>(blurRect, blurRect, 32, Texture2D{0, 0, 0, 0, -1}, false, FloatRect(), false);
		m_GlassBlurWidth = blurWidth;
		m_GlassBlurHeight = blurHeight;
		m_GlassBlurCacheValid = false;
		for (const std::shared_ptr<RenderTarget>& buffer: {m_GlassBlurBufferA, m_GlassBlurBufferB}) {
			GL_CHECK(glBindTexture(GL_TEXTURE_2D, buffer->GetColorTexture().id));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE));
		}
		GL_CHECK(glBindTexture(GL_TEXTURE_2D, 0));
	}

	// Reuse the previous blur when the source buffer content is unchanged (e.g. a paused match whose post-process output is static).
	// Animated sources pass serial 0 and are never cached.
	if (contentSerial != 0 && m_GlassBlurCacheValid && m_GlassBlurCacheSerial == contentSerial && m_GlassBlurCacheSourceTextureId == sourceTextureId &&
	    m_GlassBlurCacheSourceWidth == sourceWidth && m_GlassBlurCacheSourceHeight == sourceHeight) {
		return;
	}

	rlDisableDepthTest();
	rlDisableColorBlend();

	Texture2D inputTexture{};
	inputTexture.id = sourceTextureId;
	inputTexture.width = sourceWidth;
	inputTexture.height = sourceHeight;
	inputTexture.mipmaps = 1;
	inputTexture.format = 0;

	const float blurSpread = sourceWidth >= 1600 ? 1.0F : 0.5F;
	auto runBlurPass = [&](RenderTarget& target, const Texture2D& input, const glm::vec2& step, int mode) {
		// Full-target opaque quad with blending and depth disabled, so no clear is needed.
		target.Begin(false);
		m_GlassBlurShader->Begin();
		m_GlassBlurShader->SetInt("rteBlurMode", mode);
		m_GlassBlurShader->SetFloat("rteBlurSpread", blurSpread);
		m_GlassBlurShader->SetVector2f("rteBlurStep", step);
		DrawTexturePro(input, {0.0F, 0.0F, static_cast<float>(input.width), -static_cast<float>(input.height)},
		               {0.0F, 0.0F, static_cast<float>(target.GetSize().w), static_cast<float>(target.GetSize().h)}, {0.0F, 0.0F}, 0.0F, {255, 255, 255, 255});
		rlDrawRenderBatchActive();
		m_GlassBlurShader->End();
		target.End();
	};

	// 1) 4x4 box downsample to quarter resolution. 2) Horizontal Gaussian. 3) Vertical Gaussian back into buffer A.
	runBlurPass(*m_GlassBlurBufferA, inputTexture, glm::vec2(1.0F / static_cast<float>(sourceWidth), 1.0F / static_cast<float>(sourceHeight)), 0);
	runBlurPass(*m_GlassBlurBufferB, m_GlassBlurBufferA->GetColorTexture(), glm::vec2(1.0F / static_cast<float>(blurWidth), 0.0F), 1);
	runBlurPass(*m_GlassBlurBufferA, m_GlassBlurBufferB->GetColorTexture(), glm::vec2(0.0F, 1.0F / static_cast<float>(blurHeight)), 1);

	if (contentSerial != 0) {
		m_GlassBlurCacheValid = true;
		m_GlassBlurCacheSerial = contentSerial;
		m_GlassBlurCacheSourceTextureId = sourceTextureId;
		m_GlassBlurCacheSourceWidth = sourceWidth;
		m_GlassBlurCacheSourceHeight = sourceHeight;
	} else {
		m_GlassBlurCacheValid = false;
	}
}

void WindowMan::UploadFrame() {
	PROFILE_SCOPE("WindowMan UploadFrame");
	// The final blits below assume the default framebuffer is bound; flush any pending batch (recorded against the previous
	// target) and unbind a render target that a caller may have left bound (e.g. the ScreenBuffer) so nothing draws into itself.
	rlDrawRenderBatchActive();
	rlDisableFramebuffer();

	BITMAP* highResMenu = (g_MenuMan.GetIsInMenuScreen() && g_MenuMan.IsHighResMenuActive()) ? g_MenuMan.GetHighResMenuBitmap() : nullptr;
	BITMAP* highResHud = (!g_MenuMan.GetIsInMenuScreen() && g_ActivityMan.IsInActivity()) ? g_FrameMan.GetHighResHUDBitmap() : nullptr;

	rlDisableDepthTest();
	rlDisableColorBlend();

	BITMAP* highResGui = highResMenu ? highResMenu : highResHud;
	if (highResGui) {
		if (!m_HighResMenuTexture || m_HighResMenuTextureWidth != highResGui->w || m_HighResMenuTextureHeight != highResGui->h) {
			if (m_HighResMenuTexture) {
				GL_CHECK(glDeleteTextures(1, &m_HighResMenuTexture));
			}
			GL_CHECK(glGenTextures(1, &m_HighResMenuTexture));
			GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_HighResMenuTexture));
			GL_CHECK(glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, highResGui->w, highResGui->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR));
			GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR));
			m_HighResMenuTextureWidth = highResGui->w;
			m_HighResMenuTextureHeight = highResGui->h;
		}
		GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_HighResMenuTexture));
		GL_CHECK(glPixelStorei(GL_UNPACK_ALIGNMENT, 4));
		GL_CHECK(glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, highResGui->w, highResGui->h, GL_RGBA, GL_UNSIGNED_BYTE, highResGui->line[0]));
	}

	GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_BackBuffer32Texture));
	GL_CHECK(glPixelStorei(GL_UNPACK_ALIGNMENT, 4));
	GL_CHECK(glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_FrameMan.GetBackBuffer32()->w, g_FrameMan.GetBackBuffer32()->h, GL_RGBA, GL_UNSIGNED_BYTE, g_FrameMan.GetBackBuffer32()->line[0]));

	// Central base-source selection. All candidate textures are top-down render targets sampled with a flipped source rect
	// ({0, 0, w, -h}), so the FrameMan backbuffer is orientation-identical to the post-process copy when effects were skipped.
	// The returned serial is nonzero only when the content is immutable until the serial changes (cacheable).
	auto resolveBaseTexture = [this](uint64_t* contentSerial) -> const Texture2D& {
		if (contentSerial) {
			*contentSerial = 0;
		}
		if (m_DrawPostProcessBuffer) {
			if (g_PostProcessMan.HasPostProcessOutput()) {
				if (contentSerial) {
					*contentSerial = g_PostProcessMan.GetOutputSerial();
				}
				return g_PostProcessMan.GetPostProcessColorBuffer()->GetColorTexture();
			}
			// PostProcess() skipped its copy this frame; the FrameMan backbuffer holds the same content.
			return g_FrameMan.GetBackBuffer()->GetColorTexture();
		}
		return m_ScreenBuffer->GetColorTexture();
	};

	const bool glassActive = highResMenu != nullptr && g_SettingsMan.GetUIFrostedGlassEnabled();
	const float uiAnimationTime = static_cast<float>(SDL_GetTicks()) * 0.001F;
	unsigned int glassBlurTextureId = 0;
	if (glassActive) {
		uint64_t glassSourceSerial = 0;
		const Texture2D& sourceTexture = resolveBaseTexture(&glassSourceSerial);
		RenderGlassBlur(sourceTexture.id, sourceTexture.width, sourceTexture.height, glassSourceSerial);
		glassBlurTextureId = m_GlassBlurBufferA ? m_GlassBlurBufferA->GetColorTexture().id : 0;
	}
	// Only enable the glass shader branch when the blur sampler it reads is actually bound.
	const bool glassEnabled = glassActive && glassBlurTextureId != 0;

	// Single-display paths below merge the low-res GUI composite directly into the final ScreenBlit/upscale pass, so the
	// composite buffer only needs to be produced for multi-display presentation.
	if (!highResMenu && !m_MultiDisplayWindows.empty()) {
		// Composite the base frame (post-processed world, or the menu rendered into the screen buffer) with the low-res GUI overlay
		// into a separate target, so the source texture is never also the active render target (undefined on strict GLES drivers).
		const Texture2D& baseTexture = resolveBaseTexture(nullptr);
		// The ScreenBlit quad below covers the full target with blending and depth test disabled, so no clear is needed.
		m_CompositeBuffer->Begin(false);

		m_ScreenBlitShader->Begin();
		m_ScreenBlitShader->SetInt("rteUseLowGui", 0);
		m_ScreenBlitShader->SetInt("rteGlassEnabled", 0);
		m_ScreenBlitShader->SetFloat("rteUITime", uiAnimationTime);
		const bool compositeExact = baseTexture.width == m_RenderResX && baseTexture.height == m_RenderResY && m_ResX == m_RenderResX && m_ResY == m_RenderResY;
		m_ScreenBlitShader->SetInt("rteAA", compositeExact ? 0 : 1);
		rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteGUITexture"), m_BackBuffer32Texture);
		DrawTexturePro(baseTexture,
		               {0.0f, 0.0f, static_cast<float>(baseTexture.width), -static_cast<float>(baseTexture.height)},
		               {0.0f, 0.0f, static_cast<float>(m_ResX), static_cast<float>(m_ResY)},
		               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
		m_ScreenBlitShader->End();
		m_CompositeBuffer->End();
	}

	rlDisableColorBlend();
	if (m_MultiDisplayWindows.empty()) {
		rlMatrixMode(RL_PROJECTION);
		rlLoadIdentity();
		rlOrtho(0, m_ResX, m_ResY, 0, 0.0, 1.0);
		rlMatrixMode(RL_MODELVIEW);
		rlLoadIdentity();
		GL_CHECK(glViewport(m_PrimaryWindowViewport->x, m_PrimaryWindowViewport->y, m_PrimaryWindowViewport->w, m_PrimaryWindowViewport->h));
		const int viewportWidth = m_PrimaryWindowViewport->w;
		const int viewportHeight = m_PrimaryWindowViewport->h;
		const Texture2D& baseTexture = resolveBaseTexture(nullptr);
		const bool baseMatchesViewport = baseTexture.width == viewportWidth && baseTexture.height == viewportHeight;
		const bool lowGuiMatchesViewport = m_ResX == viewportWidth && m_ResY == viewportHeight;
		const bool highResGuiMatchesViewport = m_HighResMenuTextureWidth == viewportWidth && m_HighResMenuTextureHeight == viewportHeight;
		if (highResMenu || highResHud) {
			m_ScreenBlitShader->Begin();
			// Both high-resolution paths blend the base, the low-resolution GUI overlay, and the high-resolution bitmap in one pass;
			// this matches the previous composite-then-final blendOver order (base -> lowGui -> highResGui) without the intermediate target.
			m_ScreenBlitShader->SetInt("rteUseLowGui", 1);
			m_ScreenBlitShader->SetInt("rteGlassEnabled", glassEnabled ? 1 : 0);
			m_ScreenBlitShader->SetFloat("rteUITime", uiAnimationTime);
			m_ScreenBlitShader->SetInt("rteAA", (baseMatchesViewport && lowGuiMatchesViewport && highResGuiMatchesViewport) ? 0 : 1);
			rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteLowGuiTexture"), m_BackBuffer32Texture);
			if (glassEnabled) {
				rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteBlurTexture"), glassBlurTextureId);
			}
			rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteGUITexture"), m_HighResMenuTexture);
			DrawTexturePro(baseTexture,
			               {0.0f, 0.0f, static_cast<float>(baseTexture.width), -static_cast<float>(baseTexture.height)},
			               {0.0f, 0.0f, static_cast<float>(m_ResX), static_cast<float>(m_ResY)},
			               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
			rlDrawRenderBatchActive();
			m_ScreenBlitShader->End();
		} else {
			// Direct final blit of the base frame with the low-res GUI overlay blended in one pass (merges the old composite + plain blit).
			m_ScreenBlitShader->Begin();
			m_ScreenBlitShader->SetInt("rteUseLowGui", 0);
			m_ScreenBlitShader->SetInt("rteGlassEnabled", 0);
			m_ScreenBlitShader->SetFloat("rteUITime", uiAnimationTime);
			m_ScreenBlitShader->SetInt("rteAA", (baseMatchesViewport && lowGuiMatchesViewport) ? 0 : 1);
			rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteGUITexture"), m_BackBuffer32Texture);
			DrawTexturePro(baseTexture,
			               {0.0f, 0.0f, static_cast<float>(baseTexture.width), -static_cast<float>(baseTexture.height)},
			               {0.0f, 0.0f, static_cast<float>(m_ResX), static_cast<float>(m_ResY)},
			               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
			rlDrawRenderBatchActive();
			m_ScreenBlitShader->End();
		}
	} else {
		for (size_t i = 0; i < m_MultiDisplayWindows.size(); ++i) {
			SDL_GL_MakeCurrent(m_MultiDisplayWindows.at(i).get(), m_GLContext.get());
			int windowW, windowH;

			SDL_GetWindowSizeInPixels(m_MultiDisplayWindows.at(i).get(), &windowW, &windowH);
			GL_CHECK(glViewport(0, 0, windowW, windowH));

			rlMatrixMode(RL_PROJECTION);
			rlLoadIdentity();
			rlOrtho(0, m_ResX, m_ResY, 0, -1.0, 1.0);

			const Texture2D& screenTexture = highResMenu ? m_ScreenBuffer->GetColorTexture() : m_CompositeBuffer->GetColorTexture();
			if (highResMenu || highResHud) {
				m_ScreenBlitShader->Begin();
				m_ScreenBlitShader->SetInt("rteUseLowGui", highResMenu ? 1 : 0);
				m_ScreenBlitShader->SetInt("rteGlassEnabled", glassEnabled ? 1 : 0);
				m_ScreenBlitShader->SetFloat("rteUITime", uiAnimationTime);
				// Multi-display windows present arbitrary per-display sizes; keep seam-safe sampling enabled.
				m_ScreenBlitShader->SetInt("rteAA", 1);
				if (highResMenu) {
					rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteLowGuiTexture"), m_BackBuffer32Texture);
				}
				if (glassEnabled) {
					rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteBlurTexture"), glassBlurTextureId);
				}
				rlSetUniformSampler(m_ScreenBlitShader->GetUniformLocation("rteGUITexture"), m_HighResMenuTexture);
				DrawTexturePro(screenTexture,
				               {0.0f, 0.0f, static_cast<float>(screenTexture.width), -static_cast<float>(screenTexture.height)},
				               {0.0f, 0.0f, static_cast<float>(m_ResX), static_cast<float>(m_ResY)},
				               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
				rlDrawRenderBatchActive();
				m_ScreenBlitShader->End();
			} else {
				DrawTexturePro(screenTexture,
				               {0.0f, 0.0f, static_cast<float>(screenTexture.width), -static_cast<float>(screenTexture.height)},
				               {0.0f, 0.0f, static_cast<float>(m_ResX), static_cast<float>(m_ResY)},
				               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
			}
			rlDrawRenderBatchActive();
		}
	}
#ifdef __ANDROID__
	g_UInputMan.DrawTouchControls();
#endif
	ImGui::Render();
	ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
	Present();
	TracyGpuCollect;
	FrameMark;
	ImGui_ImplOpenGL3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
}

void WindowMan::Present() {
	if (m_MultiDisplayWindows.empty()) {
		SDL_GL_SwapWindow(m_PrimaryWindow.get());
	} else {
		for (size_t i = 0; i < m_MultiDisplayWindows.size(); ++i) {
			SDL_GL_MakeCurrent(m_MultiDisplayWindows.at(i).get(), m_GLContext.get());
			SDL_GL_SwapWindow(m_MultiDisplayWindows.at(i).get());
		}
	}
}
