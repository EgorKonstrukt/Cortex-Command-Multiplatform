#include "AndroidSettingsUI.h"

#ifdef __ANDROID__

#include "SettingsMan.h"
#include "WindowMan.h"
#include "AudioMan.h"
#include "CameraMan.h"
#include "System.h"
#include "Constants.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

using namespace RTE;

namespace {
	constexpr float kFontRegularSize = 28.0F;
	constexpr float kFontSemiBoldSize = 28.0F;
	constexpr float kFontSmallSize = 21.0F;
	constexpr float kFontTabSize = 25.0F;
	constexpr float kFontTitleSize = 40.0F;

	const ImU32 kBackdrop = IM_COL32(5, 8, 14, 225);
	const ImU32 kPanel = IM_COL32(23, 30, 45, 252);
	const ImU32 kPanelBorder = IM_COL32(87, 108, 145, 255);
	const ImU32 kContentPanel = IM_COL32(15, 21, 33, 190);
	const ImU32 kRow = IM_COL32(34, 45, 65, 235);
	const ImU32 kRowHover = IM_COL32(46, 61, 88, 250);
	const ImU32 kTrack = IM_COL32(52, 66, 91, 255);
	const ImU32 kAccent = IM_COL32(245, 176, 65, 255);
	const ImU32 kAccentHover = IM_COL32(255, 195, 92, 255);
	const ImU32 kAccentPressed = IM_COL32(214, 146, 44, 255);
	const ImU32 kAccentDim = IM_COL32(245, 176, 65, 55);
	const ImU32 kText = IM_COL32(238, 242, 249, 255);
	const ImU32 kMuted = IM_COL32(158, 172, 196, 255);
	const ImU32 kDarkText = IM_COL32(20, 24, 33, 255);
	const ImU32 kGreen = IM_COL32(76, 195, 134, 255);
	const ImU32 kSwitchOff = IM_COL32(71, 84, 108, 255);
	const ImU32 kTabBase = IM_COL32(34, 45, 65, 255);
	const ImU32 kTabHover = IM_COL32(50, 66, 96, 255);
	const ImU32 kTabHeld = IM_COL32(62, 82, 118, 255);

	void DrawCenteredText(ImDrawList* drawList, ImFont* font, float fontSize, float centerX, float centerY, ImU32 color, const char* text) {
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, text);
		drawList->AddText(font, fontSize, ImVec2(centerX - textSize.x * 0.5F, centerY - textSize.y * 0.5F), color, text);
	}

	void DrawRightText(ImDrawList* drawList, ImFont* font, float fontSize, float rightX, float topY, ImU32 color, const char* text) {
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, text);
		drawList->AddText(font, fontSize, ImVec2(rightX - textSize.x, topY), color, text);
	}
}

AndroidSettingsUI& AndroidSettingsUI::Instance() {
	static AndroidSettingsUI instance;
	return instance;
}

void AndroidSettingsUI::InitializeFonts() {
	if (m_FontRegular) {
		return;
	}

	ImGuiIO& io = ImGui::GetIO();
	int windowWidth = g_WindowMan.GetWindowResX();
	int windowHeight = g_WindowMan.GetWindowResY();
	if (windowWidth <= 0 || windowHeight <= 0) {
		windowWidth = 1920;
		windowHeight = 1080;
	}
	m_FontScale = std::clamp(std::min(static_cast<float>(windowWidth) / 1920.0F, static_cast<float>(windowHeight) / 1080.0F), 0.4F, 2.5F);

	const std::string fontDir = "Data/Base.rte/GUIs/Fonts/";
	const std::string regularPath = fontDir + "Inter-Regular.ttf";
	const std::string semiBoldPath = std::filesystem::exists(fontDir + "Inter-SemiBold.ttf") ? (fontDir + "Inter-SemiBold.ttf") : regularPath;

	if (std::filesystem::exists(regularPath)) {
		ImFontConfig config;
		config.OversampleH = 2;
		config.OversampleV = 2;
		m_FontRegular = io.Fonts->AddFontFromFileTTF(regularPath.c_str(), kFontRegularSize * m_FontScale, &config);
		m_FontSemiBold = io.Fonts->AddFontFromFileTTF(semiBoldPath.c_str(), kFontSemiBoldSize * m_FontScale, &config);
		m_FontSmall = io.Fonts->AddFontFromFileTTF(regularPath.c_str(), kFontSmallSize * m_FontScale, &config);
		m_FontTitle = io.Fonts->AddFontFromFileTTF(semiBoldPath.c_str(), kFontTitleSize * m_FontScale, &config);
	}

	if (!m_FontRegular) {
		m_FontRegular = io.Fonts->AddFontDefault();
	}
	if (!m_FontSemiBold) {
		m_FontSemiBold = m_FontRegular;
	}
	if (!m_FontSmall) {
		m_FontSmall = m_FontRegular;
	}
	if (!m_FontTitle) {
		m_FontTitle = m_FontSemiBold;
	}
	io.FontDefault = m_FontRegular;
}

void AndroidSettingsUI::Open() {
	m_Open = true;
	m_TabIndex = TabDisplay;
	m_RequestClose = false;
	m_FlushSettings = false;
	m_ApplyResolutionRequested = false;
	m_PendingResolutionIndex = -1;
	m_TouchActive = false;
	m_TouchDown = false;
	BuildResolutionOptions();
	m_PendingResolutionIndex = FindCurrentResolutionOption();
}

void AndroidSettingsUI::Close() {
	if (!m_Open) {
		return;
	}
	m_Open = false;
	m_RequestClose = false;
	m_ApplyResolutionRequested = false;
	m_TouchActive = false;
	m_TouchDown = false;
	m_FlushSettings = false;
	if (ImGui::GetCurrentContext() != nullptr) {
		ImGuiIO& io = ImGui::GetIO();
		io.AddMouseButtonEvent(0, false);
	}
	g_SettingsMan.UpdateSettingsFile();
}

void AndroidSettingsUI::BuildResolutionOptions() {
	m_ResolutionOptions.clear();

	int physicalWidth = g_WindowMan.GetWindowResX();
	int physicalHeight = g_WindowMan.GetWindowResY();
	if (physicalWidth <= 0 || physicalHeight <= 0) {
		physicalWidth = g_WindowMan.GetMaxResX();
		physicalHeight = g_WindowMan.GetMaxResY();
	}

	for (int scale = 2; scale <= 4; ++scale) {
		const int logicalWidth = physicalWidth / scale;
		const int logicalHeight = physicalHeight / scale;
		if (logicalWidth >= c_MinResX && logicalHeight >= 480) {
			m_ResolutionOptions.push_back({logicalWidth, logicalHeight, scale});
		}
	}

	const int currentWidth = g_WindowMan.GetResX();
	const int currentHeight = g_WindowMan.GetResY();
	const bool hasCurrent = std::any_of(m_ResolutionOptions.begin(), m_ResolutionOptions.end(), [currentWidth, currentHeight](const ResolutionOption& option) {
		return option.Width == currentWidth && option.Height == currentHeight;
	});
	if (!hasCurrent) {
		const int scale = std::max(1, static_cast<int>(std::lround(g_WindowMan.GetResMultiplier())));
		m_ResolutionOptions.insert(m_ResolutionOptions.begin(), {currentWidth, currentHeight, scale});
	}
}

int AndroidSettingsUI::FindCurrentResolutionOption() const {
	const int currentWidth = g_WindowMan.GetResX();
	const int currentHeight = g_WindowMan.GetResY();
	for (size_t i = 0; i < m_ResolutionOptions.size(); ++i) {
		if (m_ResolutionOptions[i].Width == currentWidth && m_ResolutionOptions[i].Height == currentHeight) {
			return static_cast<int>(i);
		}
	}
	return 0;
}

bool AndroidSettingsUI::Update() {
	if (!m_Open) {
		Open();
		return false;
	}

	if (m_ApplyResolutionRequested) {
		m_ApplyResolutionRequested = false;
		if (m_PendingResolutionIndex >= 0 && m_PendingResolutionIndex < static_cast<int>(m_ResolutionOptions.size())) {
			const ResolutionOption option = m_ResolutionOptions[m_PendingResolutionIndex];
			g_WindowMan.ChangeResolution(option.Width, option.Height, static_cast<float>(option.Scale), true, false);
			g_SettingsMan.UpdateSettingsFile();
			m_PendingResolutionIndex = FindCurrentResolutionOption();
		}
	}

	if (m_FlushSettings && !m_TouchDown) {
		m_FlushSettings = false;
		g_SettingsMan.UpdateSettingsFile();
	}

	if (m_RequestClose) {
		m_RequestClose = false;
		return true;
	}
	return false;
}

void AndroidSettingsUI::HandleFingerEvent(const SDL_Event& event) {
	if (!m_Open || ImGui::GetCurrentContext() == nullptr) {
		return;
	}

	const int windowWidth = g_WindowMan.GetWindowResX();
	const int windowHeight = g_WindowMan.GetWindowResY();
	if (windowWidth <= 0 || windowHeight <= 0) {
		return;
	}

	const SDL_TouchFingerEvent& finger = event.tfinger;
	const float x = finger.x * static_cast<float>(windowWidth);
	const float y = finger.y * static_cast<float>(windowHeight);
	ImGuiIO& io = ImGui::GetIO();

	switch (event.type) {
		case SDL_EVENT_FINGER_DOWN:
			if (!m_TouchActive) {
				m_TouchActive = true;
				m_TouchDown = true;
				m_TouchFingerId = finger.fingerID;
				io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
				io.AddMousePosEvent(x, y);
				io.AddMouseButtonEvent(0, true);
			}
			break;
		case SDL_EVENT_FINGER_MOTION:
			if (m_TouchActive && finger.fingerID == m_TouchFingerId) {
				io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
				io.AddMousePosEvent(x, y);
			}
			break;
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED:
			if (m_TouchActive && finger.fingerID == m_TouchFingerId) {
				m_TouchActive = false;
				m_TouchDown = false;
				io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
				io.AddMousePosEvent(x, y);
				io.AddMouseButtonEvent(0, false);
				m_FlushSettings = true;
			}
			break;
		default:
			break;
	}
}

bool AndroidSettingsUI::DrawTabButton(const char* id, ImVec2 min, ImVec2 size, const char* label, bool selected, float scale) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	ImVec2 max(min.x + size.x, min.y + size.y);
	ImGui::SetCursorScreenPos(min);
	const bool clicked = ImGui::InvisibleButton(id, size);
	const bool hovered = ImGui::IsItemHovered();
	const bool held = ImGui::IsItemActive();

	const ImU32 background = selected ? kAccent : (held ? kTabHeld : (hovered ? kTabHover : kTabBase));
	drawList->AddRectFilled(min, max, background, 14.0F * scale);
	if (!selected) {
		drawList->AddRect(min, max, IM_COL32(92, 114, 150, 200), 14.0F * scale, 0, 2.0F * scale);
	}
	DrawCenteredText(drawList, m_FontSemiBold, kFontTabSize * scale, (min.x + max.x) * 0.5F, (min.y + max.y) * 0.5F, selected ? kDarkText : kText, label);
	return clicked;
}

bool AndroidSettingsUI::DrawToggleRow(const char* id, float x, float y, float width, const char* label, bool value, float scale) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float rowHeight = 70.0F * scale;
	const ImVec2 min(x, y);
	const ImVec2 max(x + width, y + rowHeight);

	ImGui::SetCursorScreenPos(min);
	const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, rowHeight));
	const bool hovered = ImGui::IsItemHovered();
	const bool held = ImGui::IsItemActive();

	drawList->AddRectFilled(min, max, (hovered || held) ? kRowHover : kRow, 14.0F * scale);
	if (held) {
		drawList->AddRect(min, max, kAccent, 14.0F * scale, 0, 2.0F * scale);
	}

	const float fontSize = kFontRegularSize * scale;
	const ImVec2 textSize = m_FontRegular->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, label);
	drawList->AddText(m_FontRegular, fontSize, ImVec2(min.x + 22.0F * scale, min.y + (rowHeight - textSize.y) * 0.5F), kText, label);

	const float switchWidth = 88.0F * scale;
	const float switchHeight = 46.0F * scale;
	const float switchX = max.x - 22.0F * scale - switchWidth;
	const float switchY = min.y + (rowHeight - switchHeight) * 0.5F;
	drawList->AddRectFilled(ImVec2(switchX, switchY), ImVec2(switchX + switchWidth, switchY + switchHeight), value ? kGreen : kSwitchOff, switchHeight * 0.5F);
	const float knobRadius = 17.0F * scale;
	const float knobX = value ? (switchX + switchWidth - switchHeight * 0.5F) : (switchX + switchHeight * 0.5F);
	const float knobY = switchY + switchHeight * 0.5F;
	drawList->AddCircleFilled(ImVec2(knobX, knobY), knobRadius + 2.0F * scale, IM_COL32(0, 0, 0, 70), 32);
	drawList->AddCircleFilled(ImVec2(knobX, knobY), knobRadius, IM_COL32(247, 250, 254, 255), 32);
	return clicked;
}

bool AndroidSettingsUI::DrawSliderRow(const char* id, float x, float y, float width, const char* label, const char* valueText, float& value, float minimum, float maximum, float step, float scale) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float rowHeight = 88.0F * scale;
	const ImVec2 min(x, y);
	const ImVec2 max(x + width, y + rowHeight);

	ImGui::SetCursorScreenPos(min);
	ImGui::InvisibleButton(id, ImVec2(width, rowHeight));
	const bool hovered = ImGui::IsItemHovered();
	const bool held = ImGui::IsItemActive();

	const float trackLeft = min.x + 24.0F * scale;
	const float trackRight = max.x - 24.0F * scale;
	const float oldValue = value;
	if (held) {
		const float t = std::clamp((ImGui::GetIO().MousePos.x - trackLeft) / std::max(1.0F, trackRight - trackLeft), 0.0F, 1.0F);
		float newValue = minimum + (maximum - minimum) * t;
		if (step > 0.0F) {
			newValue = std::round(newValue / step) * step;
		}
		value = std::clamp(newValue, minimum, maximum);
	}

	drawList->AddRectFilled(min, max, (hovered || held) ? kRowHover : kRow, 14.0F * scale);
	if (held) {
		drawList->AddRect(min, max, kAccent, 14.0F * scale, 0, 2.0F * scale);
	}

	const float fontSize = kFontRegularSize * scale;
	drawList->AddText(m_FontRegular, fontSize, ImVec2(min.x + 22.0F * scale, min.y + 10.0F * scale), kText, label);
	DrawRightText(drawList, m_FontSemiBold, fontSize, max.x - 22.0F * scale, min.y + 10.0F * scale, kAccent, valueText);

	const float trackHeight = 12.0F * scale;
	const float trackY = min.y + 55.0F * scale;
	const float t = (value - minimum) / std::max(1e-6F, maximum - minimum);
	const float knobX = trackLeft + (trackRight - trackLeft) * t;
	drawList->AddRectFilled(ImVec2(trackLeft, trackY), ImVec2(trackRight, trackY + trackHeight), kTrack, trackHeight * 0.5F);
	drawList->AddRectFilled(ImVec2(trackLeft, trackY), ImVec2(knobX, trackY + trackHeight), kAccent, trackHeight * 0.5F);
	const float knobRadius = 17.0F * scale;
	const float knobY = trackY + trackHeight * 0.5F;
	drawList->AddCircleFilled(ImVec2(knobX, knobY), knobRadius + 2.0F * scale, IM_COL32(0, 0, 0, 80), 32);
	drawList->AddCircleFilled(ImVec2(knobX, knobY), knobRadius, kAccent, 32);
	drawList->AddCircle(ImVec2(knobX, knobY), knobRadius, IM_COL32(255, 245, 225, 200), 32, 2.0F * scale);
	return std::fabs(value - oldValue) > 1e-5F;
}

bool AndroidSettingsUI::DrawAccentButton(const char* id, float x, float y, float width, float height, const char* label, float scale) {
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ImVec2 min(x, y);
	const ImVec2 max(x + width, y + height);
	ImGui::SetCursorScreenPos(min);
	const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height));
	const bool hovered = ImGui::IsItemHovered();
	const bool held = ImGui::IsItemActive();
	const ImU32 background = held ? kAccentPressed : (hovered ? kAccentHover : kAccent);
	const float rounding = 14.0F * scale;
	drawList->AddRectFilled(min, max, background, rounding);
	DrawCenteredText(drawList, m_FontSemiBold, kFontSemiBoldSize * scale, (min.x + max.x) * 0.5F, (min.y + max.y) * 0.5F, kDarkText, label);
	return clicked;
}

void AndroidSettingsUI::DrawDisplayTab(ImDrawList* drawList, float x, float y, float width, float scale) {
	const int currentIndex = FindCurrentResolutionOption();
	if (m_PendingResolutionIndex < 0 || m_PendingResolutionIndex >= static_cast<int>(m_ResolutionOptions.size())) {
		m_PendingResolutionIndex = currentIndex;
	}
	const int selectedIndex = std::clamp(m_PendingResolutionIndex, 0, static_cast<int>(m_ResolutionOptions.size()) - 1);
	const ResolutionOption& option = m_ResolutionOptions[selectedIndex];

	// Resolution card with large previous/next buttons.
	const float rowHeight = 104.0F * scale;
	const ImVec2 min(x, y);
	const ImVec2 max(x + width, y + rowHeight);
	drawList->AddRectFilled(min, max, kRow, 14.0F * scale);

	const bool hasMultipleOptions = m_ResolutionOptions.size() > 1;
	const float arrowSize = 68.0F * scale;
	const float arrowY = min.y + (rowHeight - arrowSize) * 0.5F;
	const ImVec2 leftMin(min.x + 14.0F * scale, arrowY);
	const ImVec2 rightMin(max.x - 14.0F * scale - arrowSize, arrowY);

	if (hasMultipleOptions) {
		ImGui::SetCursorScreenPos(leftMin);
		const bool prevClicked = ImGui::InvisibleButton("##ResPrev", ImVec2(arrowSize, arrowSize));
		const bool prevHovered = ImGui::IsItemHovered();
		drawList->AddRectFilled(leftMin, ImVec2(leftMin.x + arrowSize, leftMin.y + arrowSize), prevHovered ? kRowHover : kTrack, 12.0F * scale);
		DrawCenteredText(drawList, m_FontSemiBold, kFontSemiBoldSize * scale, leftMin.x + arrowSize * 0.5F, leftMin.y + arrowSize * 0.5F, kText, "<");

		ImGui::SetCursorScreenPos(rightMin);
		const bool nextClicked = ImGui::InvisibleButton("##ResNext", ImVec2(arrowSize, arrowSize));
		const bool nextHovered = ImGui::IsItemHovered();
		drawList->AddRectFilled(rightMin, ImVec2(rightMin.x + arrowSize, rightMin.y + arrowSize), nextHovered ? kRowHover : kTrack, 12.0F * scale);
		DrawCenteredText(drawList, m_FontSemiBold, kFontSemiBoldSize * scale, rightMin.x + arrowSize * 0.5F, rightMin.y + arrowSize * 0.5F, kText, ">");

		if (prevClicked) {
			m_PendingResolutionIndex = (selectedIndex + static_cast<int>(m_ResolutionOptions.size()) - 1) % static_cast<int>(m_ResolutionOptions.size());
		}
		if (nextClicked) {
			m_PendingResolutionIndex = (selectedIndex + 1) % static_cast<int>(m_ResolutionOptions.size());
		}
	}

	char valueBuffer[96];
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%d x %d  (%dx scale)", option.Width, option.Height, option.Scale);
	const float centerX = hasMultipleOptions ? (leftMin.x + arrowSize + rightMin.x) * 0.5F : (min.x + max.x) * 0.5F;
	DrawCenteredText(drawList, m_FontSemiBold, kFontSemiBoldSize * scale, centerX, min.y + 38.0F * scale, kText, valueBuffer);

	char detailBuffer[96];
	std::snprintf(detailBuffer, sizeof(detailBuffer), "Native render  %d x %d", option.Width * option.Scale, option.Height * option.Scale);
	DrawCenteredText(drawList, m_FontSmall, kFontSmallSize * scale, centerX, min.y + 72.0F * scale, kMuted, detailBuffer);

	float cursorY = y + rowHeight + 14.0F * scale;
	if (m_PendingResolutionIndex != currentIndex) {
		if (DrawAccentButton("##ApplyResolution", x, cursorY, std::min(width, 360.0F * scale), 62.0F * scale, "Apply resolution", scale)) {
			m_ApplyResolutionRequested = true;
		}
		cursorY += 76.0F * scale;
	}

	const bool vsync = g_WindowMan.GetVSyncEnabled();
	if (DrawToggleRow("##VSync", x, cursorY, width, "Enable VSync", vsync, scale)) {
		g_WindowMan.SetVSyncEnabled(!vsync);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 12.0F * scale;

	// Short note so the player knows why high-res options are the default.
	drawList->AddText(m_FontSmall, kFontSmallSize * scale, ImVec2(x + 8.0F * scale, cursorY + 4.0F * scale), kMuted,
	                  "The game renders UI text and HUD natively at full screen resolution.");
}

void AndroidSettingsUI::DrawAudioTab(ImDrawList* drawList, float x, float y, float width, float scale) {
	float cursorY = y;
	char valueBuffer[32];

	float master = g_AudioMan.GetMasterVolume() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", master);
	if (DrawSliderRow("##MasterVolume", x, cursorY, width, "Master volume", valueBuffer, master, 0.0F, 100.0F, 1.0F, scale)) {
		g_AudioMan.SetMasterVolume(master / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	const bool muteMaster = g_AudioMan.GetMasterMuted();
	if (DrawToggleRow("##MuteMaster", x, cursorY, width, "Mute master audio", muteMaster, scale)) {
		g_AudioMan.SetMasterMuted(!muteMaster);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 18.0F * scale;

	float music = g_AudioMan.GetMusicVolume() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", music);
	if (DrawSliderRow("##MusicVolume", x, cursorY, width, "Music volume", valueBuffer, music, 0.0F, 100.0F, 1.0F, scale)) {
		g_AudioMan.SetMusicVolume(music / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	const bool muteMusic = g_AudioMan.GetMusicMuted();
	if (DrawToggleRow("##MuteMusic", x, cursorY, width, "Mute music", muteMusic, scale)) {
		g_AudioMan.SetMusicMuted(!muteMusic);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 18.0F * scale;

	float effects = g_AudioMan.GetSoundsVolume() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", effects);
	if (DrawSliderRow("##EffectsVolume", x, cursorY, width, "Effects volume", valueBuffer, effects, 0.0F, 100.0F, 1.0F, scale)) {
		g_AudioMan.SetSoundsVolume(effects / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	const bool muteEffects = g_AudioMan.GetSoundsMuted();
	if (DrawToggleRow("##MuteEffects", x, cursorY, width, "Mute sound effects", muteEffects, scale)) {
		g_AudioMan.SetSoundsMuted(!muteEffects);
		m_FlushSettings = true;
	}
}

void AndroidSettingsUI::DrawControlsTab(ImDrawList* drawList, float x, float y, float width, float scale) {
	float cursorY = y;
	char valueBuffer[32];

	bool autoFire = g_SettingsMan.TouchAutoFireEnabled();
	if (DrawToggleRow("##TouchAutoFire", x, cursorY, width, "Auto-fire when aiming at enemy", autoFire, scale)) {
		g_SettingsMan.SetTouchAutoFireEnabled(!autoFire);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 12.0F * scale;

	bool leftHanded = g_SettingsMan.TouchControlsLeftHanded();
	if (DrawToggleRow("##TouchLeftHanded", x, cursorY, width, "Left-handed layout (mirror)", leftHanded, scale)) {
		g_SettingsMan.SetTouchControlsLeftHanded(!leftHanded);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 16.0F * scale;

	float controlsScale = g_SettingsMan.GetTouchControlsScale() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", controlsScale);
	if (DrawSliderRow("##TouchScale", x, cursorY, width, "Controls size", valueBuffer, controlsScale, 70.0F, 140.0F, 5.0F, scale)) {
		g_SettingsMan.SetTouchControlsScale(controlsScale / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	float opacity = g_SettingsMan.GetTouchControlsOpacity() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", opacity);
	if (DrawSliderRow("##TouchOpacity", x, cursorY, width, "Controls opacity", valueBuffer, opacity, 30.0F, 100.0F, 5.0F, scale)) {
		g_SettingsMan.SetTouchControlsOpacity(opacity / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	float aimSensitivity = g_SettingsMan.GetTouchAimSensitivity() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", aimSensitivity);
	if (DrawSliderRow("##TouchAimSensitivity", x, cursorY, width, "Aim sensitivity", valueBuffer, aimSensitivity, 50.0F, 160.0F, 5.0F, scale)) {
		g_SettingsMan.SetTouchAimSensitivity(aimSensitivity / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	float deadzone = g_SettingsMan.GetTouchStickDeadzone() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", deadzone);
	if (DrawSliderRow("##TouchDeadzone", x, cursorY, width, "Stick dead zone", valueBuffer, deadzone, 3.0F, 30.0F, 1.0F, scale)) {
		g_SettingsMan.SetTouchStickDeadzone(deadzone / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 16.0F * scale;

	if (DrawAccentButton("##ResetTouchControls", x, cursorY, std::min(width, 360.0F * scale), 58.0F * scale, "Reset controls", scale)) {
		g_SettingsMan.SetTouchControlsScale(1.0F);
		g_SettingsMan.SetTouchControlsOpacity(0.85F);
		g_SettingsMan.SetTouchAimSensitivity(1.0F);
		g_SettingsMan.SetTouchStickDeadzone(0.14F);
		g_SettingsMan.SetTouchAutoFireEnabled(true);
		g_SettingsMan.SetTouchControlsLeftHanded(false);
		m_FlushSettings = true;
	}
}

void AndroidSettingsUI::DrawGameplayTab(ImDrawList* drawList, float x, float y, float width, float scale) {
	float cursorY = y;
	char valueBuffer[48];

	bool showEnemyHud = g_SettingsMan.ShowEnemyHUD();
	if (DrawToggleRow("##ShowEnemyHUD", x, cursorY, width, "Show enemy HUD", showEnemyHud, scale)) {
		g_SettingsMan.SetShowEnemyHUD(!showEnemyHud);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 10.0F * scale;

	bool smartBuy = g_SettingsMan.SmartBuyMenuNavigationEnabled();
	if (DrawToggleRow("##SmartBuy", x, cursorY, width, "Smart buy menu navigation", smartBuy, scale)) {
		g_SettingsMan.SetSmartBuyMenuNavigation(!smartBuy);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 10.0F * scale;

	bool showForeign = g_SettingsMan.ShowForeignItems();
	if (DrawToggleRow("##ShowForeignItems", x, cursorY, width, "Show foreign items", showForeign, scale)) {
		g_SettingsMan.SetShowForeignItems(!showForeign);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 10.0F * scale;

	bool flashBrain = g_SettingsMan.FlashOnBrainDamage();
	if (DrawToggleRow("##FlashOnBrainDamage", x, cursorY, width, "Flash on brain damage", flashBrain, scale)) {
		g_SettingsMan.SetFlashOnBrainDamage(!flashBrain);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 10.0F * scale;

	bool blipUnseen = g_SettingsMan.BlipOnRevealUnseen();
	if (DrawToggleRow("##BlipOnRevealUnseen", x, cursorY, width, "Blip on reveal unseen", blipUnseen, scale)) {
		g_SettingsMan.SetBlipOnRevealUnseen(!blipUnseen);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 10.0F * scale;

	bool alwaysUnheld = g_SettingsMan.AlwaysDisplayUnheldItemsInStrategicMode();
	if (DrawToggleRow("##AlwaysShowUnheldHUD", x, cursorY, width, "Always show unheld item HUD", alwaysUnheld, scale)) {
		g_SettingsMan.SetAlwaysDisplayUnheldItemsInStrategicMode(!alwaysUnheld);
		m_FlushSettings = true;
	}
	cursorY += 70.0F * scale + 14.0F * scale;

	float screenShake = g_CameraMan.GetScreenShakeStrength() * 100.0F;
	std::snprintf(valueBuffer, sizeof(valueBuffer), "%.0f%%", screenShake);
	if (DrawSliderRow("##ScreenShake", x, cursorY, width, "Screen shake", valueBuffer, screenShake, 0.0F, 200.0F, 5.0F, scale)) {
		g_CameraMan.SetScreenShakeStrength(screenShake / 100.0F);
		m_FlushSettings = true;
	}
	cursorY += 88.0F * scale + 12.0F * scale;

	const float displayRange = g_SettingsMan.GetUnheldItemsHUDDisplayRange();
	float rangeValue = displayRange < 0.0F ? 51.0F : (displayRange <= 0.0F ? 0.0F : std::clamp(std::round(displayRange / static_cast<float>(c_PPM)), 3.0F, 50.0F));
	const int rangeInt = static_cast<int>(rangeValue);
	if (rangeInt == 0) {
		std::snprintf(valueBuffer, sizeof(valueBuffer), "Hidden");
	} else if (rangeInt > 50) {
		std::snprintf(valueBuffer, sizeof(valueBuffer), "Unlimited");
	} else {
		std::snprintf(valueBuffer, sizeof(valueBuffer), "Up to %d m", rangeInt);
	}
	if (DrawSliderRow("##UnheldHudRange", x, cursorY, width, "Unheld item HUD range", valueBuffer, rangeValue, 0.0F, 51.0F, 1.0F, scale)) {
		const int newValue = static_cast<int>(std::lround(rangeValue));
		if (newValue <= 0) {
			g_SettingsMan.SetUnheldItemsHUDDisplayRange(0.0F);
		} else if (newValue > 50) {
			g_SettingsMan.SetUnheldItemsHUDDisplayRange(-1.0F);
		} else {
			g_SettingsMan.SetUnheldItemsHUDDisplayRange(static_cast<float>(newValue) * c_PPM);
		}
		m_FlushSettings = true;
	}
}

void AndroidSettingsUI::DrawImGui() {
	if (!m_Open || ImGui::GetCurrentContext() == nullptr) {
		return;
	}
	if (!m_FontRegular) {
		InitializeFonts();
	}

	ImGuiIO& io = ImGui::GetIO();
	const float displayWidth = io.DisplaySize.x;
	const float displayHeight = io.DisplaySize.y;
	if (displayWidth <= 1.0F || displayHeight <= 1.0F) {
		return;
	}
	const float scale = std::clamp(std::min(displayWidth / 1920.0F, displayHeight / 1080.0F), 0.4F, 2.5F);

	// Dim backdrop and rounded main panel behind the window.
	ImDrawList* backgroundDrawList = ImGui::GetBackgroundDrawList();
	backgroundDrawList->AddRectFilled(ImVec2(0.0F, 0.0F), ImVec2(displayWidth, displayHeight), kBackdrop);

	const float panelWidth = std::min(displayWidth - 60.0F * scale, 1460.0F * scale);
	const float panelHeight = std::min(displayHeight - 50.0F * scale, 1010.0F * scale);
	const ImVec2 panelMin((displayWidth - panelWidth) * 0.5F, (displayHeight - panelHeight) * 0.5F);
	const ImVec2 panelMax(panelMin.x + panelWidth, panelMin.y + panelHeight);
	backgroundDrawList->AddRectFilled(panelMin, panelMax, kPanel, 24.0F * scale);
	backgroundDrawList->AddRect(panelMin, panelMax, kPanelBorder, 24.0F * scale, 0, 2.5F * scale);

	const float padding = 34.0F * scale;
	const float contentX = panelMin.x + padding;
	const float contentWidth = panelWidth - padding * 2.0F;

	// Fullscreen transparent ImGui window used only for widget interaction and text rendering.
	ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F));
	ImGui::SetNextWindowSize(ImVec2(displayWidth, displayHeight));
	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0F);
	ImGui::Begin("##AndroidSettingsOverlay", nullptr,
	             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
	                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoNav |
	                 ImGuiWindowFlags_NoBringToFrontOnFocus);
	ImDrawList* drawList = ImGui::GetWindowDrawList();

	// Header.
	drawList->AddText(m_FontTitle, kFontTitleSize * scale, ImVec2(contentX, panelMin.y + 28.0F * scale), kAccent, "SETTINGS");
	const char* subtitle = "Touch friendly Android configuration";
	DrawRightText(drawList, m_FontSmall, kFontSmallSize * scale, panelMax.x - padding, panelMin.y + 46.0F * scale, kMuted, subtitle);

	// Tabs.
	const float tabTop = panelMin.y + 102.0F * scale;
	const float tabHeight = 62.0F * scale;
	const float tabGap = 12.0F * scale;
	const float tabWidth = (contentWidth - tabGap * static_cast<float>(TabCount - 1)) / static_cast<float>(TabCount);
	const char* tabLabels[TabCount] = {"DISPLAY", "AUDIO", "CONTROLS", "GAMEPLAY"};
	for (int tab = 0; tab < TabCount; ++tab) {
		char tabId[32];
		std::snprintf(tabId, sizeof(tabId), "##SettingsTab%d", tab);
		const float tabX = contentX + static_cast<float>(tab) * (tabWidth + tabGap);
		if (DrawTabButton(tabId, ImVec2(tabX, tabTop), ImVec2(tabWidth, tabHeight), tabLabels[tab], m_TabIndex == tab, scale)) {
			if (m_TabIndex != tab) {
				m_TabIndex = tab;
				m_FlushSettings = true;
			}
		}
	}

	// Content panel.
	const float contentTop = tabTop + tabHeight + 20.0F * scale;
	const float footerHeight = 86.0F * scale;
	const float contentBottom = panelMax.y - footerHeight;
	drawList->AddRectFilled(ImVec2(contentX, contentTop), ImVec2(contentX + contentWidth, contentBottom), kContentPanel, 18.0F * scale);

	const float innerPadding = 22.0F * scale;
	const float tabContentX = contentX + innerPadding;
	const float tabContentY = contentTop + innerPadding;
	const float tabContentWidth = contentWidth - innerPadding * 2.0F;

	switch (m_TabIndex) {
		case TabDisplay:
			DrawDisplayTab(drawList, tabContentX, tabContentY, tabContentWidth, scale);
			break;
		case TabAudio:
			DrawAudioTab(drawList, tabContentX, tabContentY, tabContentWidth, scale);
			break;
		case TabControls:
			DrawControlsTab(drawList, tabContentX, tabContentY, tabContentWidth, scale);
			break;
		case TabGameplay:
			DrawGameplayTab(drawList, tabContentX, tabContentY, tabContentWidth, scale);
			break;
		default:
			break;
	}

	// Footer.
	const float footerY = panelMax.y - footerHeight + 8.0F * scale;
	drawList->AddText(m_FontSmall, kFontSmallSize * scale, ImVec2(contentX + 4.0F * scale, footerY + 20.0F * scale), kMuted, "Changes are saved automatically.");
	const float doneWidth = std::min(280.0F * scale, contentWidth * 0.4F);
	const float doneHeight = 60.0F * scale;
	if (DrawAccentButton("##SettingsDone", panelMax.x - padding - doneWidth, footerY, doneWidth, doneHeight, "Done", scale)) {
		m_RequestClose = true;
		m_FlushSettings = true;
	}

	ImGui::End();
	ImGui::PopStyleVar(3);
	ImGui::PopStyleColor();
}

#endif
