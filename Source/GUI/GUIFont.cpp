#include "GUI.h"
#include "AllegroBitmap.h"
#include "AllegroScreen.h"
#include "FrameMan.h"
#include "SettingsMan.h"
#include "System.h"
#include "UIFramework.h"
#include "GraphicalPrimitive.h"

#include "allegro.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imgui/imstb_truetype.h"

using namespace RTE;

namespace {

	std::vector<GUIFont*>& FontRegistry() {
		static std::vector<GUIFont*>* registry = new std::vector<GUIFont*>();
		return *registry;
	}

	std::string ToLower(std::string value) {
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	bool ContainsInsensitive(const std::string& haystack, const std::string& needle) {
		return ToLower(haystack).find(ToLower(needle)) != std::string::npos;
	}

	std::filesystem::path PathFromUtf8(const std::string& value) {
		std::u8string utf8(value.size(), u8'\0');
		std::transform(value.begin(), value.end(), utf8.begin(), [](char c) { return static_cast<char8_t>(c); });
		return std::filesystem::path(utf8);
	}

	std::string PathToUtf8(const std::filesystem::path& path) {
		const std::u8string utf8 = path.u8string();
		return std::string(utf8.begin(), utf8.end());
	}

	bool FileExists(const std::string& path) {
		if (path.empty()) {
			return false;
		}
		std::error_code errorCode;
		return std::filesystem::is_regular_file(PathFromUtf8(path), errorCode);
	}

	bool ReadFileBytes(const std::string& path, std::vector<unsigned char>& data) {
		std::ifstream file(PathFromUtf8(path), std::ios::binary);
		if (!file) {
			return false;
		}

		file.seekg(0, std::ios::end);
		const std::streamoff fileSize = file.tellg();
		if (fileSize <= 0 || fileSize > 64 * 1024 * 1024) {
			return false;
		}

		file.seekg(0, std::ios::beg);
		data.resize(static_cast<size_t>(fileSize));
		file.read(reinterpret_cast<char*>(data.data()), fileSize);
		return file.good() || file.eof();
	}

	void AppendUtf8(std::string& output, unsigned int codePoint) {
		if (codePoint <= 0x7F) {
			output.push_back(static_cast<char>(codePoint));
		} else if (codePoint <= 0x7FF) {
			output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
			output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		} else {
			output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
			output.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
			output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
		}
	}

	std::string GetFontName(const stbtt_fontinfo& fontInfo, int platformID, int encodingID, int nameID) {
		int length = 0;
		const char* name = stbtt_GetFontNameString(&fontInfo, &length, platformID, encodingID, STBTT_MS_LANG_ENGLISH, nameID);
		if (name == nullptr || length <= 0) {
			return "";
		}

		if (platformID == STBTT_PLATFORM_ID_MICROSOFT) {
			std::string result;
			for (int i = 0; i + 1 < length; i += 2) {
				const unsigned int codePoint = (static_cast<unsigned char>(name[i]) << 8) | static_cast<unsigned char>(name[i + 1]);
				AppendUtf8(result, codePoint);
			}
			return result;
		}

		return std::string(name, name + length);
	}

	std::string GetFontFamilyName(const stbtt_fontinfo& fontInfo) {
		std::string family = GetFontName(fontInfo, STBTT_PLATFORM_ID_MICROSOFT, STBTT_MS_EID_UNICODE_BMP, 1);
		if (family.empty()) {
			family = GetFontName(fontInfo, STBTT_PLATFORM_ID_MAC, 0, 1);
		}
		return family;
	}

	std::string GetFontSubfamilyName(const stbtt_fontinfo& fontInfo) {
		std::string subfamily = GetFontName(fontInfo, STBTT_PLATFORM_ID_MICROSOFT, STBTT_MS_EID_UNICODE_BMP, 2);
		if (subfamily.empty()) {
			subfamily = GetFontName(fontInfo, STBTT_PLATFORM_ID_MAC, 0, 2);
		}
		return subfamily;
	}

	std::vector<std::filesystem::path> GetSystemFontDirectories() {
		std::vector<std::filesystem::path> directories;

#ifdef _WIN32
		if (const wchar_t* windowsDirectory = _wgetenv(L"WINDIR")) {
			directories.emplace_back(std::filesystem::path(windowsDirectory) / L"Fonts");
		}
		if (const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA")) {
			directories.emplace_back(std::filesystem::path(localAppData) / L"Microsoft" / L"Windows" / L"Fonts");
		}
#else
		if (const char* home = std::getenv("HOME")) {
			directories.emplace_back(PathFromUtf8(std::string(home)) / ".fonts");
			directories.emplace_back(PathFromUtf8(std::string(home)) / ".local" / "share" / "fonts");
		}
		directories.emplace_back("/usr/share/fonts");
		directories.emplace_back("/usr/local/share/fonts");
#ifdef __APPLE__
		directories.emplace_back("/System/Library/Fonts");
		directories.emplace_back("/Library/Fonts");
		if (const char* home = std::getenv("HOME")) {
			directories.emplace_back(PathFromUtf8(std::string(home)) / "Library" / "Fonts");
		}
#endif
#endif

		return directories;
	}

	std::vector<GUIFont::FontEntry> BuildAvailableFonts() {
		std::vector<GUIFont::FontEntry> entries;
		entries.push_back({"Classic (pixel font)", "Classic"});
		entries.push_back({"Inter", "Inter"});

		struct FamilyRecord {
			std::string m_DisplayName;
			std::string m_Path;
			bool m_Regular = false;
		};
		std::map<std::string, FamilyRecord> families;

		int scannedFiles = 0;
		for (const std::filesystem::path& directory: GetSystemFontDirectories()) {
			std::error_code errorCode;
			if (!std::filesystem::is_directory(directory, errorCode)) {
				continue;
			}

			std::filesystem::recursive_directory_iterator iterator(directory, std::filesystem::directory_options::skip_permission_denied, errorCode);
			const std::filesystem::recursive_directory_iterator end;
			while (!errorCode && iterator != end && scannedFiles < 4000) {
				const std::filesystem::directory_entry& entry = *iterator;
				iterator.increment(errorCode);
				if (!entry.is_regular_file(errorCode)) {
					continue;
				}

				const std::string extension = ToLower(entry.path().extension().string());
				if (extension != ".ttf" && extension != ".ttc") {
					continue;
				}

				++scannedFiles;
				const std::string path = PathToUtf8(entry.path());
				std::vector<unsigned char> fontData;
				if (!ReadFileBytes(path, fontData)) {
					continue;
				}

				stbtt_fontinfo fontInfo;
				const int fontOffset = stbtt_GetFontOffsetForIndex(fontData.data(), 0);
				if (fontOffset < 0 || !stbtt_InitFont(&fontInfo, fontData.data(), fontOffset)) {
					continue;
				}

				std::string familyName = GetFontFamilyName(fontInfo);
				if (familyName.empty()) {
					continue;
				}

				const std::string subfamilyName = ToLower(GetFontSubfamilyName(fontInfo));
				const bool isRegular = subfamilyName.empty() || subfamilyName.find("regular") != std::string::npos || subfamilyName.find("normal") != std::string::npos || subfamilyName.find("book") != std::string::npos;
				const std::string key = ToLower(familyName);

				if (key == "inter") {
					continue;
				}

				auto found = families.find(key);
				if (found == families.end()) {
					families.emplace(key, FamilyRecord{familyName, path, isRegular});
				} else if (isRegular && !found->second.m_Regular) {
					found->second.m_Path = path;
					found->second.m_Regular = true;
				}
			}
		}

		for (const auto& [key, record]: families) {
			entries.push_back({record.m_DisplayName, "System:" + record.m_Path});
		}

		return entries;
	}

	int ByteToCodepoint(unsigned char character) {
		if (character < 128) {
			return character;
		}

		// Windows-1252 mapping for bytes 0x80-0x9F. Bytes that are unmapped in that code page are rendered as '?'.
		static const int cp1252[32] = {
		    0x20AC, 0x003F, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x003F, 0x017D, 0x003F,
		    0x003F, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x003F, 0x017E, 0x0178};
		if (character <= 0x9F) {
			return cp1252[character - 0x80];
		}

		return character;
	}

	struct BitmapCanvas {
		GUIBitmap* m_GuiBitmap = nullptr;
		BITMAP* m_Bitmap = nullptr;
		int m_Depth = 8;
		int m_ClipLeft = 0;
		int m_ClipTop = 0;
		int m_ClipRight = -1;
		int m_ClipBottom = -1;

		explicit BitmapCanvas(GUIBitmap* guiBitmap) :
		    m_GuiBitmap(guiBitmap) {
			if (auto* allegroBitmap = dynamic_cast<AllegroBitmap*>(guiBitmap)) {
				m_Bitmap = allegroBitmap->GetBitmap();
			}
			if (m_Bitmap) {
				m_Depth = bitmap_color_depth(m_Bitmap);
				m_ClipLeft = m_Bitmap->cl;
				m_ClipTop = m_Bitmap->ct;
				m_ClipRight = m_Bitmap->cr;
				m_ClipBottom = m_Bitmap->cb;
			}
		}

		bool Contains(int x, int y) const {
			if (m_Bitmap) {
				if (x < 0 || y < 0 || x >= m_Bitmap->w || y >= m_Bitmap->h) {
					return false;
				}
				return x >= m_ClipLeft && x <= m_ClipRight && y >= m_ClipTop && y <= m_ClipBottom;
			}
			return x >= 0 && y >= 0 && x < m_GuiBitmap->GetWidth() && y < m_GuiBitmap->GetHeight();
		}

		unsigned long Get(int x, int y) const {
			if (m_Bitmap) {
				if (m_Depth == 8) {
					return m_Bitmap->line[y][x];
				}
				return reinterpret_cast<const uint32_t*>(m_Bitmap->line[y])[x];
			}
			return m_GuiBitmap->GetPixel(x, y);
		}

		void Put(int x, int y, unsigned long color) const {
			if (m_Bitmap) {
				if (m_Depth == 8) {
					m_Bitmap->line[y][x] = static_cast<unsigned char>(color);
				} else {
					reinterpret_cast<uint32_t*>(m_Bitmap->line[y])[x] = static_cast<uint32_t>(color);
				}
				return;
			}
			m_GuiBitmap->SetPixel(x, y, color);
		}

		void Blend(int x, int y, unsigned long color, unsigned int alpha) const {
			if (m_Depth <= 8) {
				if (alpha >= 96) {
					Put(x, y, color);
				}
				return;
			}

			const unsigned int blendedAlpha = std::min(alpha, 255u);
			const unsigned int inverseAlpha = 255 - blendedAlpha;
			const unsigned long destination = Get(x, y);
			const unsigned int red = (getr32(color) * blendedAlpha + getr32(destination) * inverseAlpha) / 255;
			const unsigned int green = (getg32(color) * blendedAlpha + getg32(destination) * inverseAlpha) / 255;
			const unsigned int blue = (getb32(color) * blendedAlpha + getb32(destination) * inverseAlpha) / 255;
			Put(x, y, makecol(red, green, blue));
		}
	};

} // namespace

struct GUIFont::TTFData {
	std::vector<unsigned char> m_FontData;
	stbtt_fontinfo m_FontInfo{};
	float m_Scale = 0.0F;
	int m_AscentPixels = 0;
};

GUIFont::GUIFont(const std::string& Name) :
    m_Font(nullptr),
    m_Screen(nullptr),
    m_FontHeight(0),
    m_MainColor(15),
    m_CurrentColor(m_MainColor),
    m_CurrentBitmap(nullptr),
    m_Name(Name), // Color index of the main font color
    m_CharIndexCap(256),
    m_Kerning(0),
    m_Leading(0) {

	m_ColorCache.clear();
	FontRegistry().push_back(this);
}

GUIFont::~GUIFont() {
	std::vector<GUIFont*>& registry = FontRegistry();
	registry.erase(std::remove(registry.begin(), registry.end(), this), registry.end());
	Destroy();
}

bool GUIFont::Load(GUIScreen* Screen, const std::string& Filename) {
	assert(Screen);

	Destroy();

	m_Screen = Screen;
	m_BitmapPath = Filename;
	m_IsTTF = false;
	m_TTFPath.clear();
	m_FontHeight = 0;
	m_CharIndexCap = 256;

	// Load the font image
	m_Font = m_Screen->CreateBitmap(Filename);
	if (!m_Font) {
		return false;
	}
	m_CurrentBitmap = m_Font;

	// Clear the cache
	m_ColorCache.clear();

	// Convert the MainColor
	m_MainColor = Screen->ConvertColor(m_MainColor, m_CurrentBitmap->GetColorDepth());
	m_CurrentColor = m_MainColor;

	// Set the color key to be the same color as the Top-Right hand corner pixel
	unsigned long BackG = m_Font->GetPixel(m_Font->GetWidth() - 1, 0);
	m_Font->SetColorKey(BackG);

	// The red separator MUST be on the Top-Left hand corner
	unsigned long Red = m_Font->GetPixel(0, 0);

	// Find the separating gap of the font lines
	int y;
	m_FontHeight = 0;
	for (y = 1; y < m_Font->GetHeight(); y++) {
		if (m_Font->GetPixel(0, y) == Red) {
			m_FontHeight = y;
			break;
		}
	}

	// Pre-calculate the character details
	memset(m_Characters, 0, sizeof(Character) * 256);

	int x = 1;
	y = 0;
	int charOnLine = 0;
	for (int chr = 32; chr < 256; chr++) {
		m_Characters[chr].m_Offset = x;

		// Find the next red pixel
		int w = 0;
		for (int n = x; n < m_Font->GetWidth(); n++, w++) {
			if (m_Font->GetPixel(n, y) == Red) {
				break;
			}
		}

		// Calculate the maximum height of the character
		int Height = 0;
		for (int j = y; j < y + m_FontHeight; j++) {
			for (int i = x; i < x + w; i++) {
				unsigned long Pixel = m_Font->GetPixel(i, j);
				if (Pixel != Red && Pixel != BackG) {
					Height = std::max(Height, j - y);
				}
			}
		}

		m_Characters[chr].m_Height = Height;
		m_Characters[chr].m_Width = w - 1;
		x += w + 1;

		m_CharIndexCap = chr + 1;

		charOnLine++;
		if (charOnLine >= 16) {
			charOnLine = 0;
			x = 1;
			y += m_FontHeight;
			// Stop if we run out of bitmap
			if ((y + m_FontHeight) > m_Font->GetHeight()) {
				break;
			}
		}
	}

	return true;
}

bool GUIFont::LoadPreferred(GUIScreen* Screen, const std::string& Filename, int PixelHeight) {
	m_Screen = Screen;
	m_Scale = Screen ? Screen->GetScale() : 1.0F;
	m_BitmapPath = Filename;
	m_RequestedPixelHeight = PixelHeight > 0 ? PixelHeight : GetTTFSizeForFontName(m_Name);
	m_TTFMonospace = ContainsInsensitive(m_Name, "monospace");

	const bool isNullFont = ContainsInsensitive(m_Name, "null");
	if (!isNullFont && g_SettingsMan.GetUIFontName() != "Classic") {
		const std::string fontPath = ResolveFontPath(g_SettingsMan.GetUIFontName());
		if (!fontPath.empty() && LoadTTF(Screen, fontPath, m_RequestedPixelHeight, m_TTFMonospace)) {
			return true;
		}
	}

	return Load(Screen, Filename);
}

void GUIFont::ReloadFromCurrentSettings() {
	if (!m_Screen || m_BitmapPath.empty()) {
		return;
	}

	m_Scale = m_Screen->GetScale();

	const bool isNullFont = ContainsInsensitive(m_Name, "null");
	std::string fontPath;
	if (!isNullFont && g_SettingsMan.GetUIFontName() != "Classic") {
		fontPath = ResolveFontPath(g_SettingsMan.GetUIFontName());
	}

	const int pixelHeight = m_RequestedPixelHeight > 0 ? m_RequestedPixelHeight : GetTTFSizeForFontName(m_Name);
	const bool monospace = ContainsInsensitive(m_Name, "monospace");
	const int physicalPixelHeight = static_cast<int>(std::floor(static_cast<float>(pixelHeight) * m_Scale + 0.5F));

	if (!fontPath.empty()) {
		if (m_IsTTF && m_TTFPath == fontPath && m_TTFPixelHeight == physicalPixelHeight && m_TTFMonospace == monospace) {
			return;
		}
	} else if (!m_IsTTF) {
		return;
	}

	Destroy();
	if (!fontPath.empty() && LoadTTF(m_Screen, fontPath, pixelHeight, monospace)) {
		return;
	}
	Load(m_Screen, m_BitmapPath);
}

void GUIFont::ReloadAllFonts() {
	const std::vector<GUIFont*> fonts = FontRegistry();
	for (GUIFont* font: fonts) {
		if (font) {
			font->ReloadFromCurrentSettings();
		}
	}
	TextPrimitive::ClearTextCache();
}

const std::vector<GUIFont::FontEntry>& GUIFont::GetAvailableFonts() {
	static const std::vector<FontEntry>* availableFonts = new std::vector<FontEntry>(BuildAvailableFonts());
	return *availableFonts;
}

std::string GUIFont::ResolveFontPath(const std::string& Value) {
	if (Value.empty() || Value == "Classic") {
		return "";
	}

	const std::string workingDirectory = System::GetWorkingDirectory();
	const std::string bundledInter = workingDirectory + "!FONT/Inter-Regular.ttf";
	const std::string dataInter = workingDirectory + System::GetDataDirectory() + "Base.rte/GUIs/Fonts/Inter-Regular.ttf";

	auto resolveInter = [&bundledInter, &dataInter]() -> std::string {
		if (FileExists(bundledInter)) {
			return bundledInter;
		}
		if (FileExists(dataInter)) {
			return dataInter;
		}
		return "";
	};

	if (Value == "Inter") {
		return resolveInter();
	}

	if (Value.rfind("System:", 0) == 0) {
		const std::string path = Value.substr(7);
		if (FileExists(path)) {
			return path;
		}
		return resolveInter();
	}

	if (FileExists(Value)) {
		return Value;
	}

	return "";
}

int GUIFont::GetTTFSizeForFontName(const std::string& FontName) {
	const std::string lowerName = ToLower(FontName);
	auto scaledTouchSize = [](float baseSize) {
		return std::max(8, static_cast<int>(std::lround(baseSize * UI::FontScale())));
	};
	if (lowerName.find("touchmainmenu") != std::string::npos) {
		return scaledTouchSize(30.0F);
	}
	if (lowerName.find("touchhuge") != std::string::npos) {
		return scaledTouchSize(34.0F);
	}
	if (lowerName.find("touchlarge") != std::string::npos) {
		return scaledTouchSize(24.0F);
	}
	if (lowerName.find("touchsmall") != std::string::npos) {
		return scaledTouchSize(17.0F);
	}
	if (lowerName.find("touchmono") != std::string::npos) {
		return scaledTouchSize(17.0F);
	}
	if (lowerName.find("touchdefault") != std::string::npos) {
		return scaledTouchSize(19.0F);
	}
	if (lowerName.find("mainmenu") != std::string::npos) {
		return 17;
	}
	if (lowerName.find("large") != std::string::npos) {
		return 15;
	}
	if (lowerName.find("small") != std::string::npos || lowerName.find("console") != std::string::npos) {
		return 10;
	}
	return 11;
}

bool GUIFont::LoadTTF(GUIScreen* Screen, const std::string& Filename, int PixelHeight, bool ForceMonospace) {
	assert(Screen);

	Destroy();

	m_Screen = Screen;
	m_TTFPath = Filename;
	m_TTFPixelHeight = static_cast<int>(std::floor(static_cast<float>(PixelHeight) * m_Scale + 0.5F));
	m_RequestedPixelHeight = PixelHeight;
	m_TTFMonospace = ForceMonospace || ContainsInsensitive(m_Name, "monospace");
	const std::string lowerName = ToLower(m_Name);
	m_TTFLargeStyle = lowerName.find("large") != std::string::npos || lowerName.find("mainmenu") != std::string::npos;

	std::unique_ptr<TTFData> ttfData = std::make_unique<TTFData>();
	if (!ReadFileBytes(Filename, ttfData->m_FontData)) {
		return false;
	}

	const int fontOffset = stbtt_GetFontOffsetForIndex(ttfData->m_FontData.data(), 0);
	if (fontOffset < 0 || !stbtt_InitFont(&ttfData->m_FontInfo, ttfData->m_FontData.data(), fontOffset)) {
		return false;
	}

	int ascent = 0;
	int descent = 0;
	int lineGap = 0;
	stbtt_GetFontVMetrics(&ttfData->m_FontInfo, &ascent, &descent, &lineGap);
	const float physicalLineHeight = std::max(1.0F, static_cast<float>(PixelHeight) * m_Scale);
	const int lineHeightUnits = ascent - descent + lineGap;
	// Scale so the full line box (ascent + descent + gap) fits the requested pixel height.
	// GUI layouts are built around the classic pixel fonts' fixed line heights, so matching the line box keeps controls from clipping text.
	ttfData->m_Scale = lineHeightUnits > 0 ? physicalLineHeight / static_cast<float>(lineHeightUnits) : stbtt_ScaleForPixelHeight(&ttfData->m_FontInfo, physicalLineHeight);
	ttfData->m_AscentPixels = static_cast<int>(std::floor(static_cast<float>(ascent) * ttfData->m_Scale + 0.5F));

	m_TTFAscentPixels = ttfData->m_AscentPixels;
	m_FontHeight = std::max(1, PixelHeight);
	m_CharIndexCap = 256;

	if (m_TTFMonospace) {
		int widestAdvance = 0;
		for (int codePoint = 32; codePoint < 127; codePoint++) {
			int advance = 0;
			int leftSideBearing = 0;
			stbtt_GetCodepointHMetrics(&ttfData->m_FontInfo, codePoint, &advance, &leftSideBearing);
			widestAdvance = std::max(widestAdvance, advance);
		}
		m_TTFMonoAdvance = std::max(1, static_cast<int>(std::floor(static_cast<float>(widestAdvance) * ttfData->m_Scale + 0.5F)));
	} else {
		m_TTFMonoAdvance = 0;
	}

	m_TTFData = std::move(ttfData);
	m_IsTTF = true;
	return true;
}

GUIFont::TTFGlyph& GUIFont::GetTTFGlyph(unsigned char Character) {
	auto found = m_TTFGlyphs.find(Character);
	if (found != m_TTFGlyphs.end()) {
		return found->second;
	}

	TTFGlyph glyph;
	if (!m_TTFData) {
		return m_TTFGlyphs.emplace(Character, std::move(glyph)).first->second;
	}

	const int codepoint = ByteToCodepoint(Character);
	int advance = 0;
	int leftSideBearing = 0;
	stbtt_GetCodepointHMetrics(&m_TTFData->m_FontInfo, codepoint, &advance, &leftSideBearing);
	glyph.m_Advance = static_cast<int>(std::floor(static_cast<float>(advance) * m_TTFData->m_Scale + 0.5F));
	if (m_TTFMonospace) {
		glyph.m_Advance = m_TTFMonoAdvance;
	}

	// Rasterize at a higher resolution and downsample so the glyph edges stay smooth even at the game's low internal resolution.
	constexpr int supersample = 3;
	const float renderScale = m_TTFData->m_Scale * static_cast<float>(supersample);
	int x0 = 0;
	int y0 = 0;
	int x1 = 0;
	int y1 = 0;
	stbtt_GetCodepointBitmapBox(&m_TTFData->m_FontInfo, codepoint, renderScale, renderScale, &x0, &y0, &x1, &y1);

	const int supersampledWidth = x1 - x0;
	const int supersampledHeight = y1 - y0;
	if (supersampledWidth > 0 && supersampledHeight > 0) {
		glyph.m_Width = std::max(1, (supersampledWidth + supersample - 1) / supersample);
		glyph.m_Height = std::max(1, (supersampledHeight + supersample - 1) / supersample);
		glyph.m_XOffset = static_cast<int>(std::floor(static_cast<float>(x0) / static_cast<float>(supersample) + 0.5F));
		glyph.m_YOffset = static_cast<int>(std::floor(static_cast<float>(y0) / static_cast<float>(supersample) + 0.5F));

		std::vector<unsigned char> supersampledAlpha(static_cast<size_t>(supersampledWidth) * supersampledHeight);
		stbtt_MakeCodepointBitmap(&m_TTFData->m_FontInfo, supersampledAlpha.data(), supersampledWidth, supersampledHeight, supersampledWidth, renderScale, renderScale, codepoint);

		glyph.m_Alpha.assign(static_cast<size_t>(glyph.m_Width) * glyph.m_Height, 0);
		for (int y = 0; y < glyph.m_Height; y++) {
			for (int x = 0; x < glyph.m_Width; x++) {
				unsigned int sum = 0;
				unsigned int count = 0;
				for (int offsetY = 0; offsetY < supersample; offsetY++) {
					const int sourceY = y * supersample + offsetY;
					if (sourceY >= supersampledHeight) {
						break;
					}
					for (int offsetX = 0; offsetX < supersample; offsetX++) {
						const int sourceX = x * supersample + offsetX;
						if (sourceX >= supersampledWidth) {
							break;
						}
						sum += supersampledAlpha[static_cast<size_t>(sourceY) * supersampledWidth + sourceX];
						count++;
					}
				}
				glyph.m_Alpha[static_cast<size_t>(y) * glyph.m_Width + x] = count > 0 ? static_cast<unsigned char>(sum / count) : 0;
			}
		}
	} else {
		glyph.m_Width = 0;
		glyph.m_Height = 0;
		glyph.m_XOffset = 0;
		glyph.m_YOffset = 0;
	}

	if (glyph.m_Width > 0 && glyph.m_Height > 0) {
		glyph.m_OutlineWidth = glyph.m_Width + 2;
		glyph.m_OutlineHeight = glyph.m_Height + 2;
		glyph.m_Outline.resize(static_cast<size_t>(glyph.m_OutlineWidth) * glyph.m_OutlineHeight, 0);

		for (int y = -1; y <= glyph.m_Height; y++) {
			for (int x = -1; x <= glyph.m_Width; x++) {
				unsigned char maxAlpha = 0;
				for (int offsetY = -1; offsetY <= 1; offsetY++) {
					for (int offsetX = -1; offsetX <= 1; offsetX++) {
						const int sourceX = x + offsetX;
						const int sourceY = y + offsetY;
						if (sourceX >= 0 && sourceX < glyph.m_Width && sourceY >= 0 && sourceY < glyph.m_Height) {
							maxAlpha = std::max(maxAlpha, glyph.m_Alpha[static_cast<size_t>(sourceY) * glyph.m_Width + sourceX]);
						}
					}
				}
				glyph.m_Outline[static_cast<size_t>(y + 1) * glyph.m_OutlineWidth + (x + 1)] = maxAlpha;
			}
		}
	}

	return m_TTFGlyphs.emplace(Character, std::move(glyph)).first->second;
}

int GUIFont::GetTTFKerning(unsigned char First, unsigned char Second) const {
	if (!m_TTFData || m_TTFMonospace || First == 0 || Second == 0) {
		return 0;
	}

	const int kerning = stbtt_GetCodepointKernAdvance(&m_TTFData->m_FontInfo, ByteToCodepoint(First), ByteToCodepoint(Second));
	return static_cast<int>(std::floor(static_cast<float>(kerning) * m_TTFData->m_Scale + 0.5F));
}

void GUIFont::DrawTTF(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, unsigned long Shadow) {
	if (!m_TTFData) {
		return;
	}

	BitmapCanvas canvas(Bitmap);
	const int colorDepth = canvas.m_Depth;
	const bool largeStyle = m_TTFLargeStyle;

	const unsigned long mainColor = colorDepth <= 8 ? static_cast<unsigned long>(largeStyle ? 118 : 254) : (largeStyle ? makecol(249, 234, 115) : makecol(255, 255, 255));
	const unsigned long antiAliasColor = colorDepth <= 8 ? static_cast<unsigned long>(largeStyle ? 71 : 124) : mainColor;
	unsigned long shadowColor = colorDepth <= 8 ? static_cast<unsigned long>(largeStyle ? 80 : 180) : (largeStyle ? makecol(62, 32, 6) : makecol(23, 28, 33));
	if (Shadow != 0) {
		shadowColor = Shadow;
	}

	int physicalX = static_cast<int>(std::floor(static_cast<float>(X) * m_Scale + 0.5F));
	int physicalY = static_cast<int>(std::floor(static_cast<float>(Y) * m_Scale + 0.5F));
	int initialX = physicalX;
	int baseline = physicalY + m_TTFAscentPixels;
	const int scaledKerning = static_cast<int>(std::floor(m_Kerning * m_Scale + 0.5F));
	const int physicalLineHeight = std::max(1, static_cast<int>(std::floor(static_cast<float>(m_FontHeight) * m_Scale + 0.5F)));
	const int shadowOffset = std::max(1, static_cast<int>(std::floor(m_Scale + 0.5F)));
	unsigned char previousCharacter = 0;

	for (size_t i = 0; i < Text.size(); i++) {
		const unsigned char character = static_cast<unsigned char>(Text.at(i));

		if (character == '\n') {
			physicalY += physicalLineHeight;
			baseline = physicalY + m_TTFAscentPixels;
			physicalX = initialX;
			previousCharacter = 0;
			continue;
		}
		if (character == '\t') {
			physicalX += GetTTFGlyph(' ').m_Advance * 4;
			previousCharacter = 0;
			continue;
		}
		if (character < 32) {
			continue;
		}

		if (previousCharacter != 0) {
			physicalX += GetTTFKerning(previousCharacter, character);
		}

		const TTFGlyph& glyph = GetTTFGlyph(character);
		const int glyphX = physicalX + glyph.m_XOffset;
		const int glyphY = baseline + glyph.m_YOffset;

		// Draw the shadow/outline first so the glyph body always stays on top.
		if (colorDepth > 8) {
			// Smooth text looks better with a soft drop shadow than with the chunky pixel-font outline.
			if (!glyph.m_Alpha.empty()) {
				for (int y = 0; y < glyph.m_Height; y++) {
					for (int x = 0; x < glyph.m_Width; x++) {
						const unsigned char alpha = glyph.m_Alpha[static_cast<size_t>(y) * glyph.m_Width + x];
						const int positionX = glyphX + x + shadowOffset;
						const int positionY = glyphY + y + shadowOffset;
						if (alpha >= 24 && canvas.Contains(positionX, positionY)) {
							canvas.Blend(positionX, positionY, shadowColor, static_cast<unsigned int>(alpha) * 3 / 4);
						}
					}
				}
			}
		} else if (!glyph.m_Outline.empty()) {
			const int outlineX = glyphX - 1;
			const int outlineY = glyphY - 1;
			for (int y = 0; y < glyph.m_OutlineHeight; y++) {
				for (int x = 0; x < glyph.m_OutlineWidth; x++) {
					const unsigned char alpha = glyph.m_Outline[static_cast<size_t>(y) * glyph.m_OutlineWidth + x];
					const int positionX = outlineX + x;
					const int positionY = outlineY + y;
					if (alpha >= 24 && canvas.Contains(positionX, positionY)) {
						canvas.Blend(positionX, positionY, shadowColor, alpha);
					}
				}
			}
		}

		// Draw the glyph body.
		if (!glyph.m_Alpha.empty()) {
			for (int y = 0; y < glyph.m_Height; y++) {
				for (int x = 0; x < glyph.m_Width; x++) {
					const unsigned char alpha = glyph.m_Alpha[static_cast<size_t>(y) * glyph.m_Width + x];
					const int positionX = glyphX + x;
					const int positionY = glyphY + y;
					if (alpha < 24 || !canvas.Contains(positionX, positionY)) {
						continue;
					}
					if (colorDepth <= 8) {
						if (alpha >= 160) {
							canvas.Put(positionX, positionY, mainColor);
						} else if (alpha >= 70) {
							canvas.Put(positionX, positionY, antiAliasColor);
						}
					} else {
						canvas.Blend(positionX, positionY, mainColor, alpha);
					}
				}
			}
		}

		physicalX += glyph.m_Advance + scaledKerning;
		previousCharacter = character;
	}
}

int GUIFont::CalculateWidthTTF(const std::string& Text) {
	int width = 0;
	int widestLine = 0;
	const int scaledKerning = static_cast<int>(std::floor(m_Kerning * m_Scale + 0.5F));
	unsigned char previousCharacter = 0;

	for (size_t i = 0; i < Text.size(); i++) {
		const unsigned char character = static_cast<unsigned char>(Text.at(i));

		if (character == '\n') {
			widestLine = std::max(widestLine, width);
			width = 0;
			previousCharacter = 0;
			continue;
		}
		if (character == '\t') {
			width += GetTTFGlyph(' ').m_Advance * 4;
			previousCharacter = 0;
			continue;
		}
		if (character < 32) {
			continue;
		}

		if (previousCharacter != 0) {
			width += GetTTFKerning(previousCharacter, character);
		}
		width += GetTTFGlyph(character).m_Advance + scaledKerning;
		previousCharacter = character;
	}

	const int widestPhysical = std::max(width, widestLine);
	return std::max(0, static_cast<int>(std::floor(static_cast<float>(widestPhysical) / m_Scale + 0.5F)));
}

int GUIFont::CalculateHeightTTF(const std::string& Text, int MaxWidth) {
	if (Text.empty()) {
		return 0;
	}

	int width = 0;
	int height = m_FontHeight;
	size_t lastSpacePosition = std::string::npos;
	unsigned char previousCharacter = 0;
	const int scaledKerning = static_cast<int>(std::floor(m_Kerning * m_Scale + 0.5F));
	const int maxWidthPhysical = MaxWidth > 0 ? static_cast<int>(std::floor(static_cast<float>(MaxWidth) * m_Scale + 0.5F)) : 0;

	for (size_t i = 0; i < Text.size(); i++) {
		const unsigned char character = static_cast<unsigned char>(Text.at(i));

		if (character == '\n') {
			width = 0;
			height += m_FontHeight;
			lastSpacePosition = std::string::npos;
			previousCharacter = 0;
			continue;
		}
		if (character < 32) {
			continue;
		}
		if (character == ' ') {
			lastSpacePosition = i;
		}

		int advance = GetTTFGlyph(character).m_Advance + scaledKerning;
		if (previousCharacter != 0) {
			advance += GetTTFKerning(previousCharacter, character);
		}
		width += advance;
		previousCharacter = character;

		if (maxWidthPhysical > 0 && width > maxWidthPhysical) {
			if (lastSpacePosition != std::string::npos && lastSpacePosition > 0) {
				i = lastSpacePosition;
				lastSpacePosition = std::string::npos;
				width = 0;
				height += m_FontHeight;
				previousCharacter = 0;
			}
		}
	}

	return height;
}

void GUIFont::Draw(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, unsigned long Shadow) {
	if (m_IsTTF) {
		DrawTTF(Bitmap, X, Y, Text, Shadow);
		return;
	}

	unsigned char c;
	GUIRect Rect;
	GUIBitmap* Surf = m_CurrentBitmap;
	int initX = X;

	assert(Surf);

	// Make the shadow color
	FontColor* FSC = nullptr;
	if (Shadow) {
		FSC = GetFontColor(Shadow);
		if (!FSC) {
			CacheColor(Shadow);
			FSC = GetFontColor(Shadow);
		}
	}

	// Go through every character
	for (int i = 0; i < Text.length(); i++) {
		c = Text.at(i);

		if (c == '\n') {
			Y += m_FontHeight;
			X = initX;
		}
		if (c == '\t') {
			X += m_Characters[' '].m_Width * 4;
		}
		if (c < 0) {
			c += m_CharIndexCap;
		}
		if (c < 32 || c >= m_CharIndexCap) {
			continue;
		}

		int CharWidth = m_Characters[c].m_Width;
		int offX = m_Characters[c].m_Offset;
		int offY = ((c - 32) / 16) * m_FontHeight;
		SetRect(&Rect, offX, offY, offX + CharWidth, offY + m_FontHeight);

		// Draw the shadow
		if (Shadow && FSC) {
			FSC->m_Bitmap->DrawTrans(Bitmap, X + 1, Y + 1, &Rect);
		}

		// Draw the main color
		Surf->DrawTrans(Bitmap, X, Y, &Rect);

		// Find the starting position
		X += CharWidth + m_Kerning;
	}
}

void GUIFont::DrawAligned(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, int HAlign, int VAlign, int MaxWidth, unsigned long Shadow) {
	if (Bitmap && g_FrameMan.IsMirroringHudText()) {
		const BITMAP* rawBitmap = nullptr;
		if (const AllegroBitmap* allegroBitmap = dynamic_cast<const AllegroBitmap*>(Bitmap)) {
			rawBitmap = allegroBitmap->GetBitmap();
		}
		// Only mirror text that is drawn straight onto a player screen. Text drawn into control-local bitmaps must stay there,
		// since its coordinates are relative to that control and not to the screen.
		const bool isScreenTarget = rawBitmap != nullptr && (rawBitmap == g_FrameMan.GetBackBuffer8() || rawBitmap == g_FrameMan.GetPlayerScreen8() || rawBitmap == g_FrameMan.GetBackBuffer32());
		if (isScreenTarget && rawBitmap != g_FrameMan.GetHighResHUDBitmap()) {
			GUIFont* highResFont = g_FrameMan.GetHighResHudFont(this);
			if (highResFont && highResFont != this && g_FrameMan.GetHighResHUDScreen()) {
				if (!highResFont->IsTTF()) {
					highResFont->CacheColor(GetColor());
				}
				highResFont->SetColor(GetColor());
				highResFont->DrawAligned(g_FrameMan.GetHighResHUDScreen()->GetBitmap(), X + g_FrameMan.GetHudMirrorOffsetX(), Y + g_FrameMan.GetHudMirrorOffsetY(), Text, HAlign, VAlign, MaxWidth, Shadow);
				// The text has been drawn at the render resolution, skip the low resolution copy so it doesn't show through as a blurry duplicate.
				return;
			}
		}
	}

	std::string TextLine = Text;
	int lineStartPos = 0;
	int lineEndPos = 0;
	int lineWidth = 0;
	int yLine = Y;
	int lastSpacePos = 0;

	// Adjust the starting of the Y based on vertical alignment
	if (VAlign == Middle) {
		yLine -= (CalculateHeight(TextLine, MaxWidth) / 2);
	} else if (VAlign == Bottom) {
		yLine -= CalculateHeight(TextLine, MaxWidth);
	}

	while (lineStartPos < Text.size()) {
		// Find the next newline, if any
		lineEndPos = Text.find('\n', lineStartPos);
		// Grab the whole line
		TextLine = Text.substr(lineStartPos, (lineEndPos == std::string::npos ? Text.size() : lineEndPos) - lineStartPos);
		// Figure its width, in pixels
		lineWidth = CalculateWidth(TextLine);

		// See if it's too wide to fit within the maxWidth
		if (MaxWidth > 0 && lineWidth > MaxWidth) {
			// Find the last space that makes the line within the max width
			do {
				// Find last space
				lastSpacePos = Text.rfind(' ', lineEndPos - 1);
				// if there was no space encountered before hitting beginning, then just leave the too long line as is and let it exceed the max width
				if (lastSpacePos == std::string::npos || lastSpacePos <= lineStartPos) {
					lineEndPos = Text.size();
					break;
				}
				// Update the new end position
				lineEndPos = lastSpacePos;
				// Get the new, shorter line
				TextLine = Text.substr(lineStartPos, lineEndPos - lineStartPos);
				// Figure the new line width, in pixels
				lineWidth = CalculateWidth(TextLine);
			} while (lineWidth > MaxWidth);

			// Update the new start position for next line
			lineStartPos = lineEndPos + 1;
			// Make sure it's not starting on a space
			while (lineStartPos < Text.size() && Text.at(lineStartPos) == ' ') {
				lineStartPos++;
			}
		} else {
			// Advance the line start to the next line, or to the end of the text if there are no more lines
			lineStartPos = lineEndPos == std::string::npos ? Text.size() : (lineEndPos + 1);
		}

		// If the line is scrolled above the bitmap top, then don't try to draw anything
		if ((yLine + m_FontHeight) >= 0) {
			switch (HAlign) {
				// Left HAlignment: Where X is the starting point of the text
				case Left:
					Draw(Bitmap, X, yLine, TextLine, Shadow);
					break;

					// Center HAlignment: Where X is the center point of the text
				case Centre:
					Draw(Bitmap, X - lineWidth / 2, yLine, TextLine, Shadow);
					break;

					// Right HAlignment: Where X is the end point of the text
				case Right:
					Draw(Bitmap, X - lineWidth, yLine, TextLine, Shadow);
					break;
				default:
					break;
			}
		}

		// Add the height
		yLine += m_FontHeight;
	}
}

void GUIFont::SetColor(unsigned long Color) {
	if (m_IsTTF) {
		m_CurrentColor = Color;
		return;
	}

	// Only check the change if the color is different
	if (Color != m_CurrentColor) {

		// Find the cached color
		FontColor* FC = GetFontColor(Color);

		// Use the cached color, otherwise just draw the default bitmap
		if (FC) {
			m_CurrentBitmap = FC->m_Bitmap;
			m_CurrentColor = Color;
		}
	}
}

int GUIFont::CalculateWidth(const std::string& Text) {
	if (m_IsTTF) {
		return CalculateWidthTTF(Text);
	}

	unsigned char c;
	int Width = 0;
	int WidestLine = 0;

	// Go through every character
	for (int i = 0; i < Text.length(); i++) {
		c = Text.at(i);
		// Reset line counting if newline encountered
		if (c == '\n') {
			if (Width > WidestLine) {
				WidestLine = Width;
			}
			Width = 0;
			continue;
		}
		if (c < 0) {
			c += m_CharIndexCap;
		}

		if (c < 32 || c >= m_CharIndexCap) {
			continue;
		}

		Width += m_Characters[c].m_Width;

		// Add kerning
		Width += m_Kerning;
	}
	if (Width > WidestLine) {
		WidestLine = Width;
	}

	return WidestLine;
}

int GUIFont::CalculateWidth(const char Character) {
	if (m_IsTTF) {
		const unsigned char character = static_cast<unsigned char>(Character);
		if (character >= 32) {
			const int physicalWidth = GetTTFGlyph(character).m_Advance + static_cast<int>(std::floor(m_Kerning * m_Scale + 0.5F));
			return std::max(0, static_cast<int>(std::floor(static_cast<float>(physicalWidth) / m_Scale + 0.5F)));
		}
		return 0;
	}

	if (Character >= 32 && Character < m_CharIndexCap) {
		return m_Characters[Character].m_Width + m_Kerning;
	}
	return 0;
}

int GUIFont::CalculateHeight(const std::string& Text, int MaxWidth) {
	if (m_IsTTF) {
		return CalculateHeightTTF(Text, MaxWidth);
	}

	if (Text.empty()) {
		return 0;
	}
	unsigned char c;
	int Width = 0;
	int Height = m_FontHeight;
	int lastSpacePos = 0;

	// Go through every character
	for (int i = 0; i < Text.length(); i++) {
		c = Text.at(i);

		// Add the new line's height if newline encountered
		if (c == '\n') {
			Width = 0;
			Height += m_FontHeight;
			continue;
		}
		if (c < 32 || c >= m_CharIndexCap) {
			continue;
		}
		if (c == ' ') {
			lastSpacePos = i;
		}

		Width += m_Characters[c].m_Width + m_Kerning;
		if (MaxWidth > 0 && Width > MaxWidth) {
			// Rewind to the last space, and do line break, but only if we've passed a space since last wrap
			if (lastSpacePos > 0) {
				i = lastSpacePos;
				lastSpacePos = 0;
				Width = 0;
				Height += m_FontHeight;
			}
			continue;
		}
	}

	return Height;
}

void GUIFont::CacheColor(unsigned long Color) {
	if (m_IsTTF) {
		return;
	}

	// Make sure we haven't already cached this color and it isn't a 0 color
	if (GetFontColor(Color) != nullptr || !Color) {
		return;
	}

	// Add a new color to the cache
	FontColor FC;
	FC.m_Color = Color;
	FC.m_Bitmap = m_Screen->CreateBitmap(m_Font->GetWidth(), m_Font->GetHeight());

	// Created the bitmap?
	if (!FC.m_Bitmap) {
		return;
	}

	// Copy the bitmap
	m_Font->Draw(FC.m_Bitmap, 0, 0, nullptr);

	// Set the color key to be the same color as the Top-Right hand corner pixel
	unsigned long BackG = FC.m_Bitmap->GetPixel(FC.m_Bitmap->GetWidth() - 1, 0);
	FC.m_Bitmap->SetColorKey(BackG);

	// Palette-index colors need converting when cached on a true-color bitmap (e.g., a high resolution HUD font).
	const int bitmapColorDepth = FC.m_Bitmap->GetColorDepth();
	const unsigned long pixelColor = (bitmapColorDepth > 8 && Color <= 255 && m_Screen) ? m_Screen->ConvertColor(Color, bitmapColorDepth) : Color;

	// Go through the bitmap and change the pixels
	for (int y = 0; y < FC.m_Bitmap->GetHeight(); y++) {
		for (int x = 0; x < FC.m_Bitmap->GetWidth(); x++) {
			if (FC.m_Bitmap->GetPixel(x, y) == m_MainColor) {
				FC.m_Bitmap->SetPixel(x, y, pixelColor);
			}
		}
	}

	// Add the color to the list
	m_ColorCache.push_back(FC);
}

GUIFont::FontColor* GUIFont::GetFontColor(unsigned long Color) {
	if (m_IsTTF) {
		return nullptr;
	}

	std::vector<FontColor>::iterator it;
	FontColor* F = nullptr;
	for (it = m_ColorCache.begin(); it != m_ColorCache.end(); it++) {
		F = &(*it);

		// Colors match?
		if (F->m_Color == Color) {
			return F;
		}
	}
	// Not found
	return nullptr;
}

int GUIFont::GetFontHeight() const {
	return m_FontHeight;
}

std::string GUIFont::GetName() const {
	return m_Name;
}

int GUIFont::GetKerning() const {
	return m_Kerning;
}

void GUIFont::Destroy() {
	if (m_Font) {
		m_Font->Destroy();
		delete m_Font;
		m_Font = nullptr;
	}

	// Go through the color cache and destroy the bitmaps
	std::vector<FontColor>::iterator it;
	FontColor* FC = 0;
	for (it = m_ColorCache.begin(); it != m_ColorCache.end(); it++) {
		FC = &(*it);
		if (FC && FC->m_Bitmap) {
			FC->m_Bitmap->Destroy();
			delete FC->m_Bitmap;
		}
	}
	m_ColorCache.clear();

	m_TTFGlyphs.clear();
	m_TTFData.reset();
	m_IsTTF = false;
	m_TTFPixelHeight = 0;
	m_TTFAscentPixels = 0;
	m_TTFMonoAdvance = 0;
	m_TTFPath.clear();
	m_FontHeight = 0;
	m_CurrentBitmap = nullptr;
}
