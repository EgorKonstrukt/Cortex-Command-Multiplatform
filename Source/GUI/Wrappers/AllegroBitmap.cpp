#include "GUI.h"
#include "AllegroBitmap.h"
#include "RTEError.h"

#include <algorithm>
#include <cmath>

using namespace RTE;

namespace {
	int ToPhysical(int value, float scale) {
		return static_cast<int>(std::floor(static_cast<float>(value) * scale + 0.5F));
	}

	int ToLogical(int value, float scale) {
		return scale == 1.0F ? value : static_cast<int>(std::floor(static_cast<float>(value) / scale + 0.5F));
	}

	// Allegro's stretched and masked blit routines require both bitmaps to have the same color depth. Convert the source to the
	// destination's depth when they differ, keeping its mask (transparent) pixels transparent.
	BITMAP* ConvertToColorDepth(BITMAP* source, int targetDepth) {
		if (!source || bitmap_color_depth(source) == targetDepth) {
			return nullptr;
		}
		BITMAP* converted = create_bitmap_ex(targetDepth, source->w, source->h);
		if (!converted) {
			return nullptr;
		}
		const int sourceDepth = bitmap_color_depth(source);
		const unsigned long sourceMask = bitmap_mask_color(source);
		const unsigned long targetMask = bitmap_mask_color(converted);

		if (sourceDepth == 8 && targetDepth == 32) {
			// Paletted skin and icon images are by far the most common case, use a lookup table for speed.
			// 32bpp bitmaps store 4 bytes per pixel on every platform, so never use unsigned long (8 bytes on LP64/Android).
			uint32_t colorTable[256];
			for (int index = 0; index < 256; index++) {
				if (static_cast<unsigned long>(index) == sourceMask) {
					colorTable[index] = static_cast<uint32_t>(targetMask);
				} else {
					RGB color;
					get_color(index, &color);
					colorTable[index] = static_cast<uint32_t>(makecol_depth(targetDepth, color.r, color.g, color.b));
				}
			}
			for (int y = 0; y < source->h; y++) {
				const unsigned char* sourceLine = source->line[y];
				uint32_t* targetLine = reinterpret_cast<uint32_t*>(converted->line[y]);
				for (int x = 0; x < source->w; x++) {
					targetLine[x] = colorTable[sourceLine[x]];
				}
			}
			return converted;
		}

		for (int y = 0; y < source->h; y++) {
			for (int x = 0; x < source->w; x++) {
				const unsigned long pixel = getpixel(source, x, y);
				unsigned long convertedPixel;
				if (pixel == sourceMask) {
					convertedPixel = targetMask;
				} else if (sourceDepth == 8) {
					RGB color;
					get_color(static_cast<int>(pixel), &color);
					convertedPixel = makecol_depth(targetDepth, color.r, color.g, color.b);
				} else {
					convertedPixel = makecol_depth(targetDepth, getr(pixel), getg(pixel), getb(pixel));
				}
				putpixel(converted, x, y, convertedPixel);
			}
		}
		return converted;
	}
}

AllegroBitmap::AllegroBitmap() {
	Clear();
}

AllegroBitmap::~AllegroBitmap() {
	Destroy();
}

void AllegroBitmap::Clear() {
	m_Bitmap = nullptr;
	m_BitmapFile.Reset();
	m_SelfCreated = false;
	m_Scale = 1.0F;
	m_ConvertedBitmap = nullptr;
	m_ConvertedColorDepth = 0;
}

void AllegroBitmap::InvalidateConvertedBitmap() const {
	if (m_ConvertedBitmap) {
		destroy_bitmap(m_ConvertedBitmap);
		m_ConvertedBitmap = nullptr;
		m_ConvertedColorDepth = 0;
	}
}

BITMAP* AllegroBitmap::GetBitmapForColorDepth(int colorDepth) const {
	if (!m_Bitmap || bitmap_color_depth(m_Bitmap) == colorDepth) {
		return m_Bitmap;
	}
	if (m_ConvertedBitmap && m_ConvertedColorDepth == colorDepth) {
		return m_ConvertedBitmap;
	}
	InvalidateConvertedBitmap();
	m_ConvertedBitmap = ConvertToColorDepth(m_Bitmap, colorDepth);
	if (!m_ConvertedBitmap) {
		return m_Bitmap;
	}
	m_ConvertedColorDepth = colorDepth;
	return m_ConvertedBitmap;
}

void AllegroBitmap::Create(const std::string& fileName) {
	InvalidateConvertedBitmap();
	m_BitmapFile.Create(fileName.c_str());
	m_Bitmap = m_BitmapFile.GetAsBitmap();

	RTEAssert(m_Bitmap, "Could not load bitmap from \"" + fileName + "\" into AllegroBitmap!");

	m_SelfCreated = false;
	m_Scale = 1.0F;
}

void AllegroBitmap::Create(int width, int height, int colorDepth, float scale) {
	InvalidateConvertedBitmap();
	m_BitmapFile.Reset();

	m_Scale = std::max(scale, 0.001F);
	const int physicalWidth = std::max(1, ToPhysical(width, m_Scale));
	const int physicalHeight = std::max(1, ToPhysical(height, m_Scale));

	m_Bitmap = create_bitmap_ex(colorDepth, physicalWidth, physicalHeight);

	RTEAssert(m_Bitmap, "Could not create new bitmap in AllegroBitmap!");

	clear_to_color(m_Bitmap, 0);
	m_SelfCreated = true;
}

void AllegroBitmap::Destroy() {
	InvalidateConvertedBitmap();
	if (m_SelfCreated && m_Bitmap) {
		destroy_bitmap(m_Bitmap);
	}
	Clear();
}

int AllegroBitmap::GetWidth() const {
	return m_Bitmap ? ToLogical(m_Bitmap->w, m_Scale) : 0;
}

int AllegroBitmap::GetHeight() const {
	return m_Bitmap ? ToLogical(m_Bitmap->h, m_Scale) : 0;
}

int AllegroBitmap::GetColorDepth() const {
	return m_Bitmap ? bitmap_color_depth(m_Bitmap) : 8;
}

unsigned long AllegroBitmap::GetPixel(int posX, int posY) const {
	return m_Bitmap ? getpixel(m_Bitmap, ToPhysical(posX, m_Scale), ToPhysical(posY, m_Scale)) : 0;
}

void AllegroBitmap::SetPixel(int posX, int posY, unsigned long pixelColor) {
	RTEAssert(m_Bitmap, "Trying to set a pixel on a null bitmap!");
	InvalidateConvertedBitmap();
	putpixel(m_Bitmap, ToPhysical(posX, m_Scale), ToPhysical(posY, m_Scale), pixelColor);
}

void AllegroBitmap::GetClipRect(GUIRect* clippingRect) const {
	if (m_Bitmap && clippingRect) {
		int x1;
		int y1;
		int x2;
		int y2;
		get_clip_rect(m_Bitmap, &x1, &y1, &x2, &y2);
		clippingRect->left = ToLogical(x1, m_Scale);
		clippingRect->top = ToLogical(y1, m_Scale);
		clippingRect->right = ToLogical(x2, m_Scale);
		clippingRect->bottom = ToLogical(y2, m_Scale);
	}
}

void AllegroBitmap::SetClipRect(GUIRect* clippingRect) {
	if (!m_Bitmap) {
		return;
	}
	set_clip_state(m_Bitmap, 1);

	if (!clippingRect) {
		set_clip_rect(m_Bitmap, 0, 0, m_Bitmap->w - 1, m_Bitmap->h - 1);
	} else {
		const int x1 = std::clamp(ToPhysical(clippingRect->left, m_Scale), 0, m_Bitmap->w - 1);
		const int y1 = std::clamp(ToPhysical(clippingRect->top, m_Scale), 0, m_Bitmap->h - 1);
		const int x2 = std::clamp(ToPhysical(clippingRect->right, m_Scale), 0, m_Bitmap->w - 1);
		const int y2 = std::clamp(ToPhysical(clippingRect->bottom, m_Scale), 0, m_Bitmap->h - 1);
		if (x2 < x1 || y2 < y1) {
			set_clip_rect(m_Bitmap, 0, 0, -1, -1);
		} else {
			set_clip_rect(m_Bitmap, x1, y1, x2, y2);
		}
	}
}

void AllegroBitmap::AddClipRect(GUIRect* clippingRect) {
	if (!m_Bitmap) {
		return;
	}
	set_clip_state(m_Bitmap, 1);

	if (!clippingRect) {
		set_clip_rect(m_Bitmap, 0, 0, m_Bitmap->w - 1, m_Bitmap->h - 1);
	} else {
		const int x1 = std::clamp(ToPhysical(clippingRect->left, m_Scale), 0, m_Bitmap->w - 1);
		const int y1 = std::clamp(ToPhysical(clippingRect->top, m_Scale), 0, m_Bitmap->h - 1);
		const int x2 = std::clamp(ToPhysical(clippingRect->right, m_Scale), 0, m_Bitmap->w - 1);
		const int y2 = std::clamp(ToPhysical(clippingRect->bottom, m_Scale), 0, m_Bitmap->h - 1);
		if (x2 < x1 || y2 < y1) {
			set_clip_rect(m_Bitmap, 0, 0, -1, -1);
		} else {
			add_clip_rect(m_Bitmap, x1, y1, x2, y2);
		}
	}
}

void AllegroBitmap::Draw(GUIBitmap* destBitmap, int destX, int destY, GUIRect* srcPosAndSizeRect) {
	if (!m_Bitmap) {
		return;
	}
	AllegroBitmap* destination = dynamic_cast<AllegroBitmap*>(destBitmap);
	RTEAssert(destination && destination->GetBitmap(), "Null destination bitmap passed when trying to draw AllegroBitmap");
	if (!destination || !destination->GetBitmap()) {
		return;
	}

	const float destinationScale = destination->GetScale();
	int sourceLeft = 0;
	int sourceTop = 0;
	int sourceRight = GetWidth();
	int sourceBottom = GetHeight();
	if (srcPosAndSizeRect) {
		sourceLeft = srcPosAndSizeRect->left;
		sourceTop = srcPosAndSizeRect->top;
		sourceRight = srcPosAndSizeRect->right;
		sourceBottom = srcPosAndSizeRect->bottom;
	}

	const int sourceWidth = ToPhysical(sourceRight - sourceLeft, m_Scale);
	const int sourceHeight = ToPhysical(sourceBottom - sourceTop, m_Scale);
	const int destWidth = ToPhysical(sourceRight - sourceLeft, destinationScale);
	const int destHeight = ToPhysical(sourceBottom - sourceTop, destinationScale);
	if (sourceWidth <= 0 || sourceHeight <= 0 || destWidth <= 0 || destHeight <= 0) {
		return;
	}

	const int physicalSourceX = ToPhysical(sourceLeft, m_Scale);
	const int physicalSourceY = ToPhysical(sourceTop, m_Scale);
	const int physicalDestX = ToPhysical(destX, destinationScale);
	const int physicalDestY = ToPhysical(destY, destinationScale);

	destination->InvalidateConvertedBitmap();
	BITMAP* sourceBitmap = GetBitmapForColorDepth(bitmap_color_depth(destination->GetBitmap()));
	if (std::abs(m_Scale - destinationScale) < 0.001F) {
		blit(sourceBitmap, destination->GetBitmap(), physicalSourceX, physicalSourceY, physicalDestX, physicalDestY, sourceWidth, sourceHeight);
	} else {
		stretch_blit(sourceBitmap, destination->GetBitmap(), physicalSourceX, physicalSourceY, sourceWidth, sourceHeight, physicalDestX, physicalDestY, destWidth, destHeight);
	}
}

void AllegroBitmap::DrawTrans(GUIBitmap* destBitmap, int destX, int destY, GUIRect* srcPosAndSizeRect) {
	if (!m_Bitmap) {
		return;
	}
	AllegroBitmap* destination = dynamic_cast<AllegroBitmap*>(destBitmap);
	RTEAssert(destination && destination->GetBitmap(), "Null destination bitmap passed when trying to draw AllegroBitmap");
	if (!destination || !destination->GetBitmap()) {
		return;
	}

	const float destinationScale = destination->GetScale();
	int sourceLeft = 0;
	int sourceTop = 0;
	int sourceRight = GetWidth();
	int sourceBottom = GetHeight();
	if (srcPosAndSizeRect) {
		sourceLeft = srcPosAndSizeRect->left;
		sourceTop = srcPosAndSizeRect->top;
		sourceRight = srcPosAndSizeRect->right;
		sourceBottom = srcPosAndSizeRect->bottom;
	}

	const int sourceWidth = ToPhysical(sourceRight - sourceLeft, m_Scale);
	const int sourceHeight = ToPhysical(sourceBottom - sourceTop, m_Scale);
	const int destWidth = ToPhysical(sourceRight - sourceLeft, destinationScale);
	const int destHeight = ToPhysical(sourceBottom - sourceTop, destinationScale);
	if (sourceWidth <= 0 || sourceHeight <= 0 || destWidth <= 0 || destHeight <= 0) {
		return;
	}

	const int physicalSourceX = ToPhysical(sourceLeft, m_Scale);
	const int physicalSourceY = ToPhysical(sourceTop, m_Scale);
	const int physicalDestX = ToPhysical(destX, destinationScale);
	const int physicalDestY = ToPhysical(destY, destinationScale);

	destination->InvalidateConvertedBitmap();
	BITMAP* sourceBitmap = GetBitmapForColorDepth(bitmap_color_depth(destination->GetBitmap()));
	if (std::abs(m_Scale - destinationScale) < 0.001F) {
		masked_blit(sourceBitmap, destination->GetBitmap(), physicalSourceX, physicalSourceY, physicalDestX, physicalDestY, sourceWidth, sourceHeight);
	} else {
		masked_stretch_blit(sourceBitmap, destination->GetBitmap(), physicalSourceX, physicalSourceY, sourceWidth, sourceHeight, physicalDestX, physicalDestY, destWidth, destHeight);
	}
}

void AllegroBitmap::DrawTransScaled(GUIBitmap* destBitmap, int destX, int destY, int width, int height) {
	if (!m_Bitmap) {
		return;
	}
	AllegroBitmap* destination = dynamic_cast<AllegroBitmap*>(destBitmap);
	RTEAssert(destination && destination->GetBitmap(), "Null destination bitmap passed when trying to draw AllegroBitmap");
	if (!destination || !destination->GetBitmap()) {
		return;
	}

	const float destinationScale = destination->GetScale();
	const int physicalDestX = ToPhysical(destX, destinationScale);
	const int physicalDestY = ToPhysical(destY, destinationScale);
	const int physicalWidth = ToPhysical(width, destinationScale);
	const int physicalHeight = ToPhysical(height, destinationScale);
	if (physicalWidth <= 0 || physicalHeight <= 0) {
		return;
	}

	destination->InvalidateConvertedBitmap();
	BITMAP* sourceBitmap = GetBitmapForColorDepth(bitmap_color_depth(destination->GetBitmap()));
	stretch_sprite(destination->GetBitmap(), sourceBitmap, physicalDestX, physicalDestY, physicalWidth, physicalHeight);
}

void AllegroBitmap::DrawTransScaledRect(GUIBitmap* destBitmap, int destX, int destY, int width, int height, GUIRect* srcPosAndSizeRect) {
	if (!m_Bitmap) {
		return;
	}
	AllegroBitmap* destination = dynamic_cast<AllegroBitmap*>(destBitmap);
	RTEAssert(destination && destination->GetBitmap(), "Null destination bitmap passed when trying to draw AllegroBitmap");
	if (!destination || !destination->GetBitmap()) {
		return;
	}

	const float destinationScale = destination->GetScale();
	int sourceLeft = 0;
	int sourceTop = 0;
	int sourceRight = GetWidth();
	int sourceBottom = GetHeight();
	if (srcPosAndSizeRect) {
		sourceLeft = srcPosAndSizeRect->left;
		sourceTop = srcPosAndSizeRect->top;
		sourceRight = srcPosAndSizeRect->right;
		sourceBottom = srcPosAndSizeRect->bottom;
	}
	const int physicalSourceX = ToPhysical(sourceLeft, m_Scale);
	const int physicalSourceY = ToPhysical(sourceTop, m_Scale);
	const int physicalSourceWidth = ToPhysical(sourceRight - sourceLeft, m_Scale);
	const int physicalSourceHeight = ToPhysical(sourceBottom - sourceTop, m_Scale);
	const int physicalDestX = ToPhysical(destX, destinationScale);
	const int physicalDestY = ToPhysical(destY, destinationScale);
	const int physicalDestWidth = ToPhysical(width, destinationScale);
	const int physicalDestHeight = ToPhysical(height, destinationScale);
	if (physicalSourceWidth <= 0 || physicalSourceHeight <= 0 || physicalDestWidth <= 0 || physicalDestHeight <= 0) {
		return;
	}

	destination->InvalidateConvertedBitmap();
	BITMAP* sourceBitmap = GetBitmapForColorDepth(bitmap_color_depth(destination->GetBitmap()));
	masked_stretch_blit(sourceBitmap, destination->GetBitmap(), physicalSourceX, physicalSourceY, physicalSourceWidth, physicalSourceHeight, physicalDestX, physicalDestY, physicalDestWidth, physicalDestHeight);
}

void AllegroBitmap::DrawLine(int x1, int y1, int x2, int y2, unsigned long color) {
	if (!m_Bitmap) {
		return;
	}
	InvalidateConvertedBitmap();
	line(m_Bitmap, ToPhysical(x1, m_Scale), ToPhysical(y1, m_Scale), ToPhysical(x2, m_Scale), ToPhysical(y2, m_Scale), color);
}

void AllegroBitmap::MarkColorAsGlass(unsigned long color, unsigned char alpha) {
	if (!m_Bitmap || bitmap_color_depth(m_Bitmap) != 32 || alpha == 0 || alpha == 255) {
		return;
	}
	InvalidateConvertedBitmap();
	const uint32_t rgb = static_cast<uint32_t>(color) & 0x00FFFFFFu;
	const uint32_t marked = (static_cast<uint32_t>(alpha) << 24) | rgb;
	for (int y = 0; y < m_Bitmap->h; ++y) {
		uint32_t* row = reinterpret_cast<uint32_t*>(m_Bitmap->line[y]);
		for (int x = 0; x < m_Bitmap->w; ++x) {
			if ((row[x] & 0x00FFFFFFu) == rgb) {
				row[x] = marked;
			}
		}
	}
}

void AllegroBitmap::DrawGlassRectangle(int posX, int posY, int width, int height, unsigned long color, unsigned char alpha) {
	if (!m_Bitmap || bitmap_color_depth(m_Bitmap) != 32 || alpha == 0 || alpha == 255) {
		DrawRectangle(posX, posY, width, height, color, true);
		return;
	}
	const int physicalX = ToPhysical(posX, m_Scale);
	const int physicalY = ToPhysical(posY, m_Scale);
	const int physicalWidth = ToPhysical(width, m_Scale);
	const int physicalHeight = ToPhysical(height, m_Scale);
	const int x1 = std::clamp(physicalX, 0, m_Bitmap->w);
	const int y1 = std::clamp(physicalY, 0, m_Bitmap->h);
	const int x2 = std::clamp(physicalX + physicalWidth, 0, m_Bitmap->w);
	const int y2 = std::clamp(physicalY + physicalHeight, 0, m_Bitmap->h);
	if (x1 >= x2 || y1 >= y2) {
		return;
	}
	InvalidateConvertedBitmap();
	const uint32_t marked = (static_cast<uint32_t>(alpha) << 24) | (static_cast<uint32_t>(color) & 0x00FFFFFFu);
	for (int y = y1; y < y2; ++y) {
		uint32_t* row = reinterpret_cast<uint32_t*>(m_Bitmap->line[y]);
		for (int x = x1; x < x2; ++x) {
			row[x] = marked;
		}
	}
}

void AllegroBitmap::DrawTransScaledRectFaded(GUIBitmap* destBitmap, int destX, int destY, int width, int height, GUIRect* srcPosAndSizeRect, float opacity) {
	if (!m_Bitmap) {
		return;
	}
	opacity = std::clamp(opacity, 0.0F, 1.0F);
	if (opacity >= 0.996F) {
		DrawTransScaledRect(destBitmap, destX, destY, width, height, srcPosAndSizeRect);
		return;
	}
	if (opacity <= 0.004F) {
		return;
	}
	AllegroBitmap* destination = dynamic_cast<AllegroBitmap*>(destBitmap);
	if (!destination || !destination->GetBitmap()) {
		return;
	}
	BITMAP* destinationBitmap = destination->GetBitmap();
	BITMAP* sourceBitmap = GetBitmapForColorDepth(bitmap_color_depth(destinationBitmap));
	if (!sourceBitmap || bitmap_color_depth(sourceBitmap) != 32 || bitmap_color_depth(destinationBitmap) != 32) {
		DrawTransScaledRect(destBitmap, destX, destY, width, height, srcPosAndSizeRect);
		return;
	}

	int sourceLeft = 0;
	int sourceTop = 0;
	int sourceRight = GetWidth();
	int sourceBottom = GetHeight();
	if (srcPosAndSizeRect) {
		sourceLeft = srcPosAndSizeRect->left;
		sourceTop = srcPosAndSizeRect->top;
		sourceRight = srcPosAndSizeRect->right;
		sourceBottom = srcPosAndSizeRect->bottom;
	}
	const int physicalSourceX = ToPhysical(sourceLeft, m_Scale);
	const int physicalSourceY = ToPhysical(sourceTop, m_Scale);
	const int physicalSourceWidth = std::max(1, ToPhysical(sourceRight - sourceLeft, m_Scale));
	const int physicalSourceHeight = std::max(1, ToPhysical(sourceBottom - sourceTop, m_Scale));

	const float destinationScale = destination->GetScale();
	const int physicalDestX = ToPhysical(destX, destinationScale);
	const int physicalDestY = ToPhysical(destY, destinationScale);
	const int physicalDestWidth = ToPhysical(width, destinationScale);
	const int physicalDestHeight = ToPhysical(height, destinationScale);
	if (physicalDestWidth <= 0 || physicalDestHeight <= 0) {
		return;
	}

	const uint32_t opaqueAlpha = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(opacity * 255.0F)), 1, 254));
	const int startX = std::clamp(physicalDestX, 0, destinationBitmap->w);
	const int endX = std::clamp(physicalDestX + physicalDestWidth, 0, destinationBitmap->w);
	const int startY = std::clamp(physicalDestY, 0, destinationBitmap->h);
	const int endY = std::clamp(physicalDestY + physicalDestHeight, 0, destinationBitmap->h);
	if (startX >= endX || startY >= endY) {
		return;
	}
	destination->InvalidateConvertedBitmap();
	for (int y = startY; y < endY; ++y) {
		const int sampleY = std::clamp(physicalSourceY + ((y - physicalDestY) * physicalSourceHeight) / physicalDestHeight, 0, sourceBitmap->h - 1);
		const uint32_t* sourceRow = reinterpret_cast<const uint32_t*>(sourceBitmap->line[sampleY]);
		uint32_t* destRow = reinterpret_cast<uint32_t*>(destinationBitmap->line[y]);
		for (int x = startX; x < endX; ++x) {
			const int sampleX = std::clamp(physicalSourceX + ((x - physicalDestX) * physicalSourceWidth) / physicalDestWidth, 0, sourceBitmap->w - 1);
			const uint32_t pixel = sourceRow[sampleX];
			if (pixel == 0) {
				continue;
			}
			const uint32_t sourceAlpha = (pixel >> 24) & 0xFFU;
			const uint32_t rgb = pixel & 0x00FFFFFFU;
			uint32_t fadedAlpha = opaqueAlpha;
			if (sourceAlpha > 0 && sourceAlpha < 255) {
				// Frosted glass marker: scale its marker alpha so panels fade more transparently in sync.
				fadedAlpha = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(static_cast<float>(sourceAlpha) * opacity)), 1, 254));
			} else if (sourceAlpha == 0 && rgb == 0) {
				continue;
			}
			destRow[x] = (fadedAlpha << 24) | rgb;
		}
	}
}

void AllegroBitmap::DrawRectangle(int posX, int posY, int width, int height, unsigned long color, bool filled) {
	if (!m_Bitmap) {
		return;
	}
	const int physicalX = ToPhysical(posX, m_Scale);
	const int physicalY = ToPhysical(posY, m_Scale);
	const int physicalWidth = ToPhysical(width, m_Scale);
	const int physicalHeight = ToPhysical(height, m_Scale);
	if (physicalWidth <= 0 || physicalHeight <= 0) {
		return;
	}
	InvalidateConvertedBitmap();
	if (filled) {
		rectfill(m_Bitmap, physicalX, physicalY, physicalX + physicalWidth - 1, physicalY + physicalHeight - 1, color);
	} else {
		rect(m_Bitmap, physicalX, physicalY, physicalX + physicalWidth - 1, physicalY + physicalHeight - 1, color);
	}
}
