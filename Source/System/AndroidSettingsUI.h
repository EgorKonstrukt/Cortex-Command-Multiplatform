#pragma once

#ifdef __ANDROID__

#include <SDL3/SDL_events.h>

#include <vector>

#include "GUI/imgui/imgui.h"

namespace RTE {

	/// Touch-friendly settings interface rendered with ImGui at native resolution on Android.
	class AndroidSettingsUI {
	public:
		/// Gets the singleton instance.
		static AndroidSettingsUI& Instance();

		/// Loads the high-resolution UI fonts. Called once during WindowMan initialization, before the first ImGui frame.
		void InitializeFonts();

		/// Whether the settings interface is currently visible.
		bool IsOpen() const { return m_Open; }

		/// Updates the settings interface state while the settings screen is active. Opens it on first call.
		/// @return True if the player requested to leave the settings screen.
		bool Update();

		/// Closes the settings interface and saves settings.
		void Close();

		/// Draws the settings interface. Called from WindowMan::UploadFrame before ImGui::Render.
		void DrawImGui();

		/// Feeds a raw SDL finger event into the settings interface.
		void HandleFingerEvent(const SDL_Event& event);

	private:
		AndroidSettingsUI() = default;

		enum SettingsTab {
			TabDisplay = 0,
			TabAudio,
			TabControls,
			TabGameplay,
			TabCount
		};

		struct ResolutionOption {
			int Width;
			int Height;
			int Scale;
		};

		void Open();
		void BuildResolutionOptions();
		int FindCurrentResolutionOption() const;

		void DrawDisplayTab(ImDrawList* drawList, float x, float y, float width, float scale);
		void DrawAudioTab(ImDrawList* drawList, float x, float y, float width, float scale);
		void DrawControlsTab(ImDrawList* drawList, float x, float y, float width, float scale);
		void DrawGameplayTab(ImDrawList* drawList, float x, float y, float width, float scale);

		bool DrawTabButton(const char* id, ImVec2 min, ImVec2 size, const char* label, bool selected, float scale);
		bool DrawToggleRow(const char* id, float x, float y, float width, const char* label, bool value, float scale);
		bool DrawSliderRow(const char* id, float x, float y, float width, const char* label, const char* valueText, float& value, float minimum, float maximum, float step, float scale);
		bool DrawAccentButton(const char* id, float x, float y, float width, float height, const char* label, float scale);

		bool m_Open{false};
		int m_TabIndex{TabDisplay};
		bool m_RequestClose{false};
		bool m_FlushSettings{false};
		bool m_ApplyResolutionRequested{false};
		int m_PendingResolutionIndex{-1};

		bool m_TouchActive{false};
		SDL_FingerID m_TouchFingerId{0};
		bool m_TouchDown{false};

		std::vector<ResolutionOption> m_ResolutionOptions;
		ImFont* m_FontRegular{nullptr};
		ImFont* m_FontSemiBold{nullptr};
		ImFont* m_FontSmall{nullptr};
		ImFont* m_FontTitle{nullptr};
		float m_FontScale{1.0F};
	};
} // namespace RTE

#endif
