#include "GUI.h"
#include "AllegroScreen.h"

#include "allegro.h"

using namespace RTE;

AllegroScreen::AllegroScreen(BITMAP* backBuffer, float scale) :
	m_Scale(scale > 0.0F ? scale : 1.0F),
	m_BackBufferBitmap(std::make_unique<AllegroBitmap>(backBuffer, m_Scale))
{}

AllegroScreen::~AllegroScreen() {
	Destroy();
}

GUIBitmap* AllegroScreen::CreateBitmap(const std::string& fileName) {
	std::unique_ptr<AllegroBitmap> newAllegroBitmap;
	newAllegroBitmap.reset(new AllegroBitmap());

	newAllegroBitmap->Create(fileName);
	return newAllegroBitmap.release();
}

GUIBitmap* AllegroScreen::CreateBitmap(int width, int height) {
	std::unique_ptr<AllegroBitmap> newAllegroBitmap;
	newAllegroBitmap.reset(new AllegroBitmap());

	newAllegroBitmap->Create(width, height, bitmap_color_depth(m_BackBufferBitmap->GetBitmap()), m_Scale);
	return newAllegroBitmap.release();
}

void AllegroScreen::DrawBitmap(GUIBitmap* guiBitmap, int destX, int destY, GUIRect* srcPosAndSizeRect) {
	if (!guiBitmap) {
		return;
	}
	guiBitmap->Draw(GetBitmap(), destX, destY, srcPosAndSizeRect);
}

void AllegroScreen::DrawBitmapTrans(GUIBitmap* guiBitmap, int destX, int destY, GUIRect* srcPosAndSizeRect) {
	if (!guiBitmap) {
		return;
	}
	guiBitmap->DrawTrans(GetBitmap(), destX, destY, srcPosAndSizeRect);
}

unsigned long AllegroScreen::ConvertColor(unsigned long color, int targetColorDepth) {
	if (targetColorDepth == 0) {
		targetColorDepth = get_color_depth();
	}

	if (targetColorDepth == 8) {
		// Isn't indexed, don't convert
		if (!(color >= 0 && color <= 255)) {
			color = makecol8(getr32(color), getg32(color), getb32(color));
		}
	} else {
		if (color >= 0 && color <= 255) {
			RGB rgbEntry;
			get_color(color, &rgbEntry);
			color = makecol(rgbEntry.r, rgbEntry.g, rgbEntry.b);
		}
	}
	return color;
}
