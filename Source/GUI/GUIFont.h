#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace RTE {

	/// A class to handle the drawing of text.
	class GUIFont {

	public:
		// Horizontal Text Alignment,
		enum {
			Left = 0,
			Centre,
			Right
		} HAlignment;

		// Vertical Text Alignment,
		enum {
			Top = 0,
			Middle,
			Bottom
		} VAlignment;

		// Character structure
		typedef struct {
			int m_Width;
			int m_Height;
			int m_Offset;
		} Character;

		// Font Color structure
		typedef struct {
			unsigned long m_Color;
			GUIBitmap* m_Bitmap;
		} FontColor;

		// Description of a selectable font in the settings menu.
		typedef struct {
			std::string m_DisplayName;
			std::string m_Value;
		} FontEntry;

		/// Constructor method used to instantiate a GUIFont object in system
		/// memory.
		explicit GUIFont(const std::string& Name);

		/// Destructor method. Cleans up the font data.
		~GUIFont();

		/// Loads the font from an image file.
		/// @param Screen Screen class, Filename of image.
		bool Load(GUIScreen* Screen, const std::string& Filename);

		/// Loads the font using the font selected in the settings, falling back to the classic pixel font image.
		/// @param Screen Screen class, Filename of the classic image.
		/// @param Filename Filename of the classic image.
		/// @param PixelHeight Optional pixel height to use for the vector font. If 0, it is derived from the font name.
		bool LoadPreferred(GUIScreen* Screen, const std::string& Filename, int PixelHeight = 0);

		/// Reloads this font using the current settings.
		void ReloadFromCurrentSettings();

		/// Reloads every live font using the current settings. Useful when the font setting changes at runtime.
		static void ReloadAllFonts();

		/// Gets the list of fonts available to the player in the settings menu.
		static const std::vector<FontEntry>& GetAvailableFonts();

		/// Resolves a font selection value to a loadable font file path. Returns an empty string for the classic pixel font or when nothing could be resolved.
		static std::string ResolveFontPath(const std::string& Value);

		/// Gets the pixel height that should be used for the given font image name when rendering it as a vector font.
		static int GetTTFSizeForFontName(const std::string& FontName);

		/// Whether this font is rendered from a vector font file instead of a pixel font image.
		bool IsTTF() const { return m_IsTTF; }

		/// Whether this vector font uses the large TTF color style.
		bool IsTTFLargeStyle() const { return m_TTFLargeStyle; }

		/// Overrides the TTF large color style derived from the font name.
		void SetTTFLargeStyle(bool largeStyle) { m_TTFLargeStyle = largeStyle; }

		/// Pre-Calculates the font using a specific color.
		/// @param Color Color.
		void CacheColor(unsigned long Color);

		/// Finds a font color structure from the cache.
		/// @param Color Color.
		FontColor* GetFontColor(unsigned long Color);

		/// Draws text to a bitmap.
		/// @param Bitmap Bitmap, Position, Text, Color, Drop-shadow, 0 = none.
		void Draw(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, unsigned long Shadow = 0);

		/// Draws text to a bitmap aligned.
		/// @param Bitmap Bitmap, Position, Text.
		void DrawAligned(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, int HAlign, int VAlign = Top, int maxWidth = 0, unsigned long Shadow = 0);

		/// Sets the current color.
		/// @param Color Color.
		void SetColor(unsigned long Color);

		/// Gets the current color.
		/// @return The current color.
		unsigned long GetColor() const { return m_CurrentColor; }

		/// Gets the render scale this font is rasterized at.
		/// @return The font render scale, 1.0 means logical resolution.
		float GetScale() const { return m_Scale; }

		/// Calculates the width of a piece of text.
		/// @param Text Text.
		int CalculateWidth(const std::string& Text);

		/// Calculates the width of a piece of text.
		/// @param Character Character.
		int CalculateWidth(const char Character);

		/// Calculates the height of a piece of text, if it's wrapped within a
		/// max width.
		/// @param Text Text, and the max width. If 0, no wrapping is done.
		int CalculateHeight(const std::string& Text, int MaxWidth = 0);

		/// Gets the font height.
		int GetFontHeight() const;

		/// Gets the name of the font
		std::string GetName() const;

		/// Destroys the font data
		void Destroy();

		/// Get the character kerning (spacing)
		int GetKerning() const;

		/// Set the character kerning (spacing), in pixels. 1 = one empty pixel
		/// between chars, 0 = chars are touching.
		void SetKerning(int newKerning = 1) { m_Kerning = newKerning; }

	private:
		struct TTFData;

		struct TTFGlyph {
			int m_Width = 0;
			int m_Height = 0;
			int m_OutlineWidth = 0;
			int m_OutlineHeight = 0;
			int m_XOffset = 0;
			int m_YOffset = 0;
			int m_Advance = 0;
			std::vector<unsigned char> m_Alpha;
			std::vector<unsigned char> m_Outline;
		};

		GUIBitmap* m_Font;
		GUIScreen* m_Screen;
		std::vector<FontColor> m_ColorCache;

		int m_FontHeight;
		unsigned long m_MainColor;
		unsigned long m_CurrentColor;
		GUIBitmap* m_CurrentBitmap;
		std::string m_Name;
		Character m_Characters[256];

		int m_CharIndexCap; // The highest index of valid characters that was read in from the file

		int m_Kerning; // Spacing between characters
		int m_Leading; // Spacing between lines

		bool m_IsTTF = false;
		bool m_TTFMonospace = false;
		bool m_TTFLargeStyle = false;
		float m_Scale = 1.0F;
		int m_TTFPixelHeight = 0;
		int m_RequestedPixelHeight = 0;
		int m_TTFAscentPixels = 0;
		int m_TTFMonoAdvance = 0;
		std::string m_TTFPath;
		std::string m_BitmapPath;
		std::unique_ptr<TTFData> m_TTFData;
		std::unordered_map<unsigned char, TTFGlyph> m_TTFGlyphs;

		/// Loads a TrueType/OpenType font and prepares it for rendering.
		bool LoadTTF(GUIScreen* Screen, const std::string& Filename, int PixelHeight, bool ForceMonospace);

		/// Gets a rasterized glyph, creating it on demand.
		TTFGlyph& GetTTFGlyph(unsigned char Character);

		/// Gets the kerning amount between two characters for the vector font.
		int GetTTFKerning(unsigned char First, unsigned char Second) const;

		/// Draws text using the vector font renderer.
		void DrawTTF(GUIBitmap* Bitmap, int X, int Y, const std::string& Text, unsigned long Shadow);

		/// Calculates the width of a piece of text using the vector font.
		int CalculateWidthTTF(const std::string& Text);

		/// Calculates the height of a piece of text using the vector font, wrapping within the max width.
		int CalculateHeightTTF(const std::string& Text, int MaxWidth);
	};
} // namespace RTE
