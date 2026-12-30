#include "PlayerColorTable.h"

#include <array>

using namespace RTE;

namespace {

	struct PlayerColorEntry {
		const char* Name;
		uint8_t R;
		uint8_t G;
		uint8_t B;
	};

	constexpr std::array<PlayerColorEntry, PlayerColorTable::c_ColorCount> c_PlayerColors = {{
	    {"Red", 0xE6, 0x19, 0x4B},
	    {"Blue", 0x00, 0x82, 0xC8},
	    {"Green", 0x3C, 0xB4, 0x4B},
	    {"Yellow", 0xFF, 0xE1, 0x19},
	    {"Orange", 0xF5, 0x82, 0x31},
	    {"Purple", 0x91, 0x1E, 0xB4},
	    {"Cyan", 0x46, 0xF0, 0xF0},
	    {"Magenta", 0xF0, 0x32, 0xE6},
	    {"Lime", 0xD2, 0xF5, 0x3C},
	    {"Pink", 0xFA, 0xBE, 0xD4},
	    {"Teal", 0x00, 0x80, 0x80},
	    {"Lavender", 0xDC, 0xBE, 0xFF},
	    {"Brown", 0xAA, 0x6E, 0x28},
	    {"Maroon", 0x80, 0x00, 0x00},
	    {"Navy", 0x00, 0x00, 0x80},
	    {"White", 0xE6, 0xE6, 0xE6},
	}};

	constexpr std::array<PlayerColorTable::ColorRGB, PlayerColorTable::c_MarkerColorCount> c_MarkerColors = {{
	    {0xE6, 0x19, 0x4B}, // Red
	    {0x3C, 0xB4, 0x4B}, // Green
	    {0x00, 0x82, 0xC8}, // Blue
	    {0xFF, 0xE1, 0x19}, // Yellow
	}};

	int ClampColorIndex(int colorIndex) {
		if (colorIndex < 0) {
			return 0;
		}
		if (colorIndex >= PlayerColorTable::c_ColorCount) {
			return PlayerColorTable::c_ColorCount - 1;
		}
		return colorIndex;
	}

	int SquaredDistance(const PlayerColorTable::ColorRGB& lhs, const PlayerColorTable::ColorRGB& rhs) {
		const int dr = static_cast<int>(lhs.R) - static_cast<int>(rhs.R);
		const int dg = static_cast<int>(lhs.G) - static_cast<int>(rhs.G);
		const int db = static_cast<int>(lhs.B) - static_cast<int>(rhs.B);
		return dr * dr + dg * dg + db * db;
	}

} // namespace

PlayerColorTable::ColorRGB PlayerColorTable::GetColor(int colorIndex) {
	const PlayerColorEntry& entry = c_PlayerColors[ClampColorIndex(colorIndex)];
	return ColorRGB{entry.R, entry.G, entry.B};
}

const char* PlayerColorTable::GetName(int colorIndex) {
	return c_PlayerColors[ClampColorIndex(colorIndex)].Name;
}

int PlayerColorTable::FindLowestFreeColorIndex(uint16_t usedMask) {
	for (int colorIndex = 0; colorIndex < c_ColorCount; ++colorIndex) {
		if ((usedMask & (uint16_t{1} << colorIndex)) == 0) {
			return colorIndex;
		}
	}
	return -1;
}

int PlayerColorTable::GetPaletteSafeIndex(int colorIndex) {
	const ColorRGB color = GetColor(colorIndex);
	int bestIndex = 0;
	int bestDistance = SquaredDistance(color, c_MarkerColors[0]);
	for (int markerIndex = 1; markerIndex < c_MarkerColorCount; ++markerIndex) {
		const int distance = SquaredDistance(color, c_MarkerColors[markerIndex]);
		if (distance < bestDistance) {
			bestDistance = distance;
			bestIndex = markerIndex;
		}
	}
	return bestIndex;
}

int PlayerColorTable::GetMarkerIndexForTeam(int team) {
	const int wrappedTeam = ((team % c_ColorCount) + c_ColorCount) % c_ColorCount;
	return GetPaletteSafeIndex(wrappedTeam);
}
