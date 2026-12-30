#pragma once

#include "WindowMan.h"
#include "SettingsMan.h"
#include "UIAnimation.h"

#include <algorithm>
#include <cmath>

namespace RTE::UI {

	// Unified CCCP menu UI framework shared by Android and desktop.
	// Layouts are authored on a 960x600 logical canvas and uniformly scaled into the current logical resolution.
	// Android uses the full touch-sized canvas; desktop uses a compact factor (0.78) multiplied by the user's UI scale setting.
	inline constexpr float kCanvasWidth = 960.0F;
	inline constexpr float kCanvasHeight = 600.0F;

#ifdef __ANDROID__
	inline constexpr bool kTouchInterface = true;
	inline constexpr float kDesktopCompactFactor = 1.0F;
#else
	inline constexpr bool kTouchInterface = false;
	inline constexpr float kDesktopCompactFactor = 0.78F;
#endif

	/// Whether the current platform uses touch-first controls and gestures.
	inline bool IsTouchInterface() {
		return kTouchInterface;
	}

	/// Collected style constants for the unified glass UI.
	struct Style {
		static constexpr unsigned char GlassPanelAlpha = 166;
		static constexpr unsigned char GlassButtonAlpha = 150;
		static constexpr unsigned char GlassSelectedAlpha = 176;
		static constexpr unsigned char GlassListAlpha = 158;
		static constexpr float ButtonSlideDistance = 58.0F;
		static constexpr float PanelSlideDistance = 34.0F;
	};

	/// Fit scale of the 960x600 layout canvas into the current logical resolution.
	inline float FitScale() {
		const float sx = static_cast<float>(g_WindowMan.GetResX()) / kCanvasWidth;
		const float sy = static_cast<float>(g_WindowMan.GetResY()) / kCanvasHeight;
		return std::max(0.35F, std::min(sx, sy));
	}

	/// User-adjustable UI scale (desktop setting; touch platforms use their dedicated scaling controls).
	inline float UserScale() {
		if (IsTouchInterface()) {
			return 1.0F;
		}
		return std::clamp(g_SettingsMan.GetUIMenuScale(), 0.65F, 1.25F);
	}

	/// Uniform logical scale applied to all modern UI layout metrics.
	inline float Scale() {
		const float fit = FitScale();
		if (IsTouchInterface()) {
			return fit;
		}
		// Keep the compact desktop canvas always inside the logical frame, even at the largest user scale.
		return std::min(fit * 0.975F, std::max(0.3F, fit * kDesktopCompactFactor * UserScale()));
	}

	/// Scale applied to TTF touch fonts so typography follows the unified UI scale.
	inline float FontScale() {
		return Scale();
	}

	inline int S(float value) {
		return static_cast<int>(std::lround(value * Scale()));
	}

	inline int X(float value) {
		const int scaledWidth = S(kCanvasWidth);
		return (g_WindowMan.GetResX() - scaledWidth) / 2 + S(value);
	}

	inline int Y(float value) {
		const int scaledHeight = S(kCanvasHeight);
		return (g_WindowMan.GetResY() - scaledHeight) / 2 + S(value);
	}

	/// Native CCCP skin used by both platforms for the unified glass menu design.
	inline constexpr const char* MenuSkin() {
		return "TouchSkin.ini";
	}

	/// Shared layout helpers built on the unified canvas system.
	namespace Layout {
		/// Computes the centered X position for a control of the given width inside a parent rectangle.
		inline int CenterX(int parentX, int parentWidth, int controlWidth) {
			return parentX + (parentWidth - controlWidth) / 2;
		}

		/// Computes the centered Y position for a control of the given height inside a parent rectangle.
		inline int CenterY(int parentY, int parentHeight, int controlHeight) {
			return parentY + (parentHeight - controlHeight) / 2;
		}

		/// Computes a comfortable vertical stack start Y and returns the next Y after a row.
		inline int StackNext(int currentY, int rowHeight, int gap) {
			return currentY + rowHeight + gap;
		}
	}

} // namespace RTE::UI

// Backwards-compatible alias for existing layout code written before the framework was unified.
namespace RTE {
	namespace TouchUI = UI;
}
