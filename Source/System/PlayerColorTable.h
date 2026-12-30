#pragma once

#include <cstdint>

namespace RTE {

	/// Presentation-only table of the 16 fixed player slot colors.
	/// Color is session/presentation metadata independent of team and must never be read by the simulation or included in hashes.
	class PlayerColorTable {

	public:
		struct ColorRGB {
			uint8_t R;
			uint8_t G;
			uint8_t B;

			/// Packs this color into 24-bit 0xRRGGBB form.
			constexpr uint32_t ToRGB24() const { return (static_cast<uint32_t>(R) << 16) | (static_cast<uint32_t>(G) << 8) | static_cast<uint32_t>(B); }
		};

		static constexpr int c_ColorCount = 16; //!< Number of player colors; matches Players::MaxPlayerCount.
		static constexpr int c_MarkerColorCount = 4; //!< Number of existing 8bpp HUD marker colors (red, green, blue, yellow).

		/// Gets the exact RGB value of a player color index.
		/// @param colorIndex Color slot index, 0-15. Invalid indices are clamped to 0.
		/// @return The exact color value.
		static ColorRGB GetColor(int colorIndex);

		/// Gets the name of a player color index.
		/// @param colorIndex Color slot index, 0-15. Invalid indices are clamped to 0.
		/// @return Static color name string.
		static const char* GetName(int colorIndex);

		/// Finds the lowest color index whose bit is not set in usedMask.
		/// @param usedMask Bitmask of already used color indices (bits 0-15; higher bits are ignored).
		/// @return The lowest free color index 0-15, or -1 when all 16 are used.
		static int FindLowestFreeColorIndex(uint16_t usedMask);

		/// Maps a player color to the nearest existing 8bpp HUD marker index (0-3).
		/// Exact RGB colors are for 32bpp, session and network metadata only; the 8bpp HUD uses this palette-safe marker.
		/// @param colorIndex Color slot index, 0-15. Invalid indices are clamped to 0.
		/// @return Marker index 0-3 (red, green, blue, yellow).
		static int GetPaletteSafeIndex(int colorIndex);

		/// Maps a team index (0-15) to the nearest palette-safe HUD marker index (0-3).
		/// @param team Team index; negative or out-of-range values wrap deterministically.
		/// @return Marker index 0-3.
		static int GetMarkerIndexForTeam(int team);
	};

} // namespace RTE
