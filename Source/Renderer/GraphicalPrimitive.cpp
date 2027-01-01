#include "GraphicalPrimitive.h"
#include "CameraMan.h"
#include "Matrix.h"
#include "FrameMan.h"
#include "SceneMan.h"
#include "GLResourceMan.h"
#include "SLTerrain.h"

#include "GUI.h"
#include "AllegroBitmap.h"
#include "AllegroScreen.h"

#include "Draw.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <list>
#include <unordered_map>

using namespace RTE;

const GraphicalPrimitive::PrimitiveType GraphicalPrimitive::c_PrimitiveType = PrimitiveType::None;
const GraphicalPrimitive::PrimitiveType LinePrimitive::c_PrimitiveType = PrimitiveType::Line;
const GraphicalPrimitive::PrimitiveType ArcPrimitive::c_PrimitiveType = PrimitiveType::Arc;
const GraphicalPrimitive::PrimitiveType SplinePrimitive::c_PrimitiveType = PrimitiveType::Spline;
const GraphicalPrimitive::PrimitiveType BoxPrimitive::c_PrimitiveType = PrimitiveType::Box;
const GraphicalPrimitive::PrimitiveType BoxFillPrimitive::c_PrimitiveType = PrimitiveType::BoxFill;
const GraphicalPrimitive::PrimitiveType RoundedBoxPrimitive::c_PrimitiveType = PrimitiveType::RoundedBox;
const GraphicalPrimitive::PrimitiveType RoundedBoxFillPrimitive::c_PrimitiveType = PrimitiveType::RoundedBoxFill;
const GraphicalPrimitive::PrimitiveType CirclePrimitive::c_PrimitiveType = PrimitiveType::Circle;
const GraphicalPrimitive::PrimitiveType CircleFillPrimitive::c_PrimitiveType = PrimitiveType::CircleFill;
const GraphicalPrimitive::PrimitiveType EllipsePrimitive::c_PrimitiveType = PrimitiveType::Ellipse;
const GraphicalPrimitive::PrimitiveType EllipseFillPrimitive::c_PrimitiveType = PrimitiveType::EllipseFill;
const GraphicalPrimitive::PrimitiveType TrianglePrimitive::c_PrimitiveType = PrimitiveType::Triangle;
const GraphicalPrimitive::PrimitiveType TriangleFillPrimitive::c_PrimitiveType = PrimitiveType::TriangleFill;
const GraphicalPrimitive::PrimitiveType PolygonPrimitive::c_PrimitiveType = PrimitiveType::Polygon;
const GraphicalPrimitive::PrimitiveType PolygonFillPrimitive::c_PrimitiveType = PrimitiveType::PolygonFill;
const GraphicalPrimitive::PrimitiveType TextPrimitive::c_PrimitiveType = PrimitiveType::Text;
const GraphicalPrimitive::PrimitiveType BitmapPrimitive::c_PrimitiveType = PrimitiveType::Bitmap;

Vector GraphicalPrimitive::WrapCoordinates(Vector targetPos, const Vector& scenePos) const {
	return targetPos + scenePos;
}

void GraphicalPrimitive::DrawTiled(BITMAP* drawScreen, const Vector& targetPos) {
	Vector tiledTarget{targetPos};
	if (g_SceneMan.SceneWrapsX()) {
		tiledTarget.m_X = std::fmod(targetPos.m_X, g_SceneMan.GetSceneWidth());
	}
	if (g_SceneMan.SceneWrapsY()) {
		tiledTarget.m_Y = std::fmod(targetPos.m_Y, g_SceneMan.GetSceneHeight());
	}

	float bitmapWidth = g_SceneMan.GetSceneWidth();
	float bitmapHeight = g_SceneMan.GetSceneHeight();
	// When drawing a player screen, cover the whole visible world at the current camera zoom, not just the screen pixel size.
	float coverWidth = static_cast<float>(drawScreen->w);
	float coverHeight = static_cast<float>(drawScreen->h);
	if (drawScreen->w == g_FrameMan.GetPlayerScreenWidth() && drawScreen->h == g_FrameMan.GetPlayerScreenHeight()) {
		Vector visibleFrameSize = g_CameraMan.GetFrameSize(g_SceneMan.GetLastUpdatedScreen());
		coverWidth = visibleFrameSize.GetX();
		coverHeight = visibleFrameSize.GetY();
	}
	float areaToCoverX = coverWidth + g_SceneMan.GetTerrain()->GetOffset().m_X;
	float areaToCoverY = coverHeight + g_SceneMan.GetTerrain()->GetOffset().m_Y;

	for (int tiledOffsetX = 0; tiledOffsetX < areaToCoverX;) {
		float destX = tiledOffsetX - tiledTarget.m_X;

		for (int tiledOffsetY = 0; tiledOffsetY < areaToCoverY;) {
			float destY = tiledOffsetY - tiledTarget.m_Y;
			Draw(drawScreen, Vector(destX, destY));
			if (!g_SceneMan.SceneWrapsY()) {
				break;
			}
			tiledOffsetY += bitmapHeight;
		}
		if (!g_SceneMan.SceneWrapsX()) {
			break;
		}
		tiledOffsetX += bitmapWidth;
	}
	// Draw(drawScreen, targetPos);
}

void LinePrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);
	DrawLineEx(drawStart, drawEnd, m_Thickness, {m_Color, 0, 0, 255});
}

void ArcPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	if (m_Thickness > 1) {
		DrawRing(drawStart, m_Radius - (m_Thickness / 2.0f), m_Radius + (m_Thickness / 2.0f), m_StartAngle, m_EndAngle, std::abs(m_EndAngle - m_StartAngle), {m_Color, 0, 0, 255});
	} else {
		DrawRing(drawStart, m_Radius - 0.5f, m_Radius + 0.5f, m_StartAngle, m_EndAngle, std::abs(m_EndAngle - m_StartAngle), {m_Color, 0, 0, 255});
	}
}

void SplinePrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawGuideA = WrapCoordinates(targetPos, m_GuidePointAPos);
	Vector drawGuideB = WrapCoordinates(targetPos, m_GuidePointBPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);

	std::array<Vector2, 4> guidePoints = {drawStart, drawGuideA, drawGuideB, drawEnd};
	DrawSplineBasis(guidePoints.data(), guidePoints.size(), 1, {m_Color, 0, 0, 255});
}

void BoxPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);
	Vector dimensions = drawEnd - drawStart;
	DrawRectangleLines(drawStart.m_X, drawStart.m_Y, dimensions.m_X, dimensions.m_Y, {m_Color, 0, 0, 255});
}

void BoxFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);
	Vector dimensions = drawEnd - drawStart;
	DrawRectangle(drawStart.m_X, drawStart.m_Y, dimensions.m_X, dimensions.m_Y, {m_Color, 0, 0, 255});
}

void RoundedBoxPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	if (m_StartPos.m_X > m_EndPos.m_X) {
		std::swap(m_StartPos.m_X, m_EndPos.m_X);
	}
	if (m_StartPos.m_Y > m_EndPos.m_Y) {
		std::swap(m_StartPos.m_Y, m_EndPos.m_Y);
	}

	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);
	Vector ringCornerTopLeft(drawStart.GetFloorIntX() + m_CornerRadius, drawStart.GetFloorIntY() + m_CornerRadius);
	Vector ringCornerBottomLeft(drawStart.GetFloorIntX() + m_CornerRadius, drawEnd.GetFloorIntY() - m_CornerRadius + 1.0f);
	Vector ringCornerTopRight(drawEnd.GetFloorIntX() - m_CornerRadius + 1.0f, drawStart.GetFloorIntY() + m_CornerRadius);
	Vector ringCornerBottomRight(drawEnd.GetFloorIntX() - m_CornerRadius + 1.0f, drawEnd.GetFloorIntY() - m_CornerRadius + 1.0f);

	DrawRing(ringCornerTopLeft, m_CornerRadius - 1.0f, m_CornerRadius, -90, -180, 90, {m_Color, 0, 0, 255});
	DrawRing(ringCornerBottomLeft, m_CornerRadius - 1.0f, m_CornerRadius, 90, 180, 90, {m_Color, 0, 0, 255});
	DrawRing(ringCornerTopRight, m_CornerRadius - 1.0f, m_CornerRadius, 0, -90, 90, {m_Color, 0, 0, 255});
	DrawRing(ringCornerBottomRight, m_CornerRadius - 1.0f, m_CornerRadius, 90, 0, 90, {m_Color, 0, 0, 255});
	DrawRectangle(drawStart.GetFloorIntX() + m_CornerRadius, drawStart.GetFloorIntY(), drawEnd.GetFloorIntX() - drawStart.GetFloorIntX() - 2 * m_CornerRadius + 1, 1, {m_Color, 0, 0, 255});
	DrawRectangle(drawStart.GetFloorIntX() + m_CornerRadius, drawEnd.GetFloorIntY(), drawEnd.GetFloorIntX() - drawStart.GetFloorIntX() - 2 * m_CornerRadius + 1, 1, {m_Color, 0, 0, 255});
	DrawRectangle(drawStart.GetFloorIntX(), drawStart.GetFloorIntY() + m_CornerRadius, 1, drawEnd.GetFloorIntY() - drawStart.GetFloorIntY() - 2 * m_CornerRadius + 1, {m_Color, 0, 0, 255});
	DrawRectangle(drawEnd.GetFloorIntX(), drawStart.GetFloorIntY() + m_CornerRadius, 1, drawEnd.GetFloorIntY() - drawStart.GetFloorIntY() - 2 * m_CornerRadius + 1, {m_Color, 0, 0, 255});
}

void RoundedBoxFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	if (m_StartPos.m_X > m_EndPos.m_X) {
		std::swap(m_StartPos.m_X, m_EndPos.m_X);
	}
	if (m_StartPos.m_Y > m_EndPos.m_Y) {
		std::swap(m_StartPos.m_Y, m_EndPos.m_Y);
	}

	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	Vector drawEnd = WrapCoordinates(targetPos, m_EndPos);
	DrawCircle(drawStart.GetFloorIntX() + m_CornerRadius, drawStart.GetFloorIntY() + m_CornerRadius, m_CornerRadius, {m_Color, 0, 0, 255});
	DrawCircle(drawStart.GetFloorIntX() + m_CornerRadius, drawEnd.GetFloorIntY() - m_CornerRadius, m_CornerRadius, {m_Color, 0, 0, 255});
	DrawCircle(drawEnd.GetFloorIntX() - m_CornerRadius, drawStart.GetFloorIntY() + m_CornerRadius, m_CornerRadius, {m_Color, 0, 0, 255});
	DrawCircle(drawEnd.GetFloorIntX() - m_CornerRadius, drawEnd.GetFloorIntY() - m_CornerRadius, m_CornerRadius, {m_Color, 0, 0, 255});
	DrawRectangle(drawStart.GetFloorIntX(), drawStart.GetFloorIntY() + m_CornerRadius, drawEnd.GetFloorIntX() - drawStart.GetFloorIntX(), drawEnd.GetFloorIntY() - drawStart.GetFloorIntY() - 2 * m_CornerRadius, {m_Color, 0, 0, 255});
	DrawRectangle(drawStart.GetFloorIntX() + m_CornerRadius, drawStart.GetFloorIntY(), drawEnd.GetFloorIntX() - drawStart.GetFloorIntX() - 2 * m_CornerRadius, drawEnd.GetFloorIntY() - drawStart.GetFloorIntY(), {m_Color, 0, 0, 255});
}

void CirclePrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	DrawCircleLines(drawStart.GetFloorIntX(), drawStart.GetFloorIntY(), m_Radius, {m_Color, 0, 0, 255});
}

void CircleFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	DrawCircle(drawStart.GetFloorIntX(), drawStart.GetFloorIntY(), m_Radius, {m_Color, 0, 0, 255});
}

void EllipsePrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	DrawEllipseLines(drawStart.GetFloorIntX(), drawStart.GetFloorIntY(), m_HorizRadius, m_VertRadius, {m_Color, 0, 0, 255});
}

void EllipseFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);
	DrawEllipse(drawStart.GetFloorIntX(), drawStart.GetFloorIntY(), m_HorizRadius, m_VertRadius, {m_Color, 0, 0, 255});
}

void TrianglePrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawPointA = WrapCoordinates(targetPos, m_PointAPos);
	Vector drawPointB = WrapCoordinates(targetPos, m_PointBPos);
	Vector drawPointC = WrapCoordinates(targetPos, m_PointCPos);
	DrawLine(drawPointA.GetFloorIntX(), drawPointA.GetFloorIntY(), drawPointB.GetFloorIntX(), drawPointB.GetFloorIntY(), {m_Color, 0, 0, 255});
	DrawLine(drawPointB.GetFloorIntX(), drawPointB.GetFloorIntY(), drawPointC.GetFloorIntX(), drawPointC.GetFloorIntY(), {m_Color, 0, 0, 255});
	DrawLine(drawPointC.GetFloorIntX(), drawPointC.GetFloorIntY(), drawPointA.GetFloorIntX(), drawPointA.GetFloorIntY(), {m_Color, 0, 0, 255});
}

void TriangleFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawPointA = WrapCoordinates(targetPos, m_PointAPos);
	Vector drawPointB = WrapCoordinates(targetPos, m_PointBPos);
	Vector drawPointC = WrapCoordinates(targetPos, m_PointCPos);
	DrawTriangle(drawPointA, drawPointB, drawPointC, {m_Color, 0, 0, 255});
}

void PolygonPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	Vector drawStart;
	Vector drawEnd;
	Vector startPos = WrapCoordinates(targetPos, m_StartPos);
	for (int i = 0; i < m_Vertices.size(); ++i) {
		drawStart = startPos - targetPos + (*m_Vertices[i]);
		drawEnd = startPos - targetPos + ((i + 1 < m_Vertices.size()) ? *m_Vertices[i + 1] : *m_Vertices[0]);
		DrawLine(drawStart.GetFloorIntX(), drawStart.GetFloorIntY(), drawEnd.GetFloorIntX(), drawEnd.GetFloorIntY(), {m_Color, 0, 0, 255});
	}
}

void PolygonFillPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	size_t drawPointsSize = m_Vertices.size();
	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);

	std::vector<Vector2> drawPoints = {};
	drawPoints.reserve(drawPointsSize);

	for (const Vector* vertex: m_Vertices) {
		drawPoints.emplace_back(drawStart.GetFloorIntX() + vertex->GetFloorIntX(), drawStart.GetFloorIntY() + vertex->GetFloorIntY());
	}
	DrawTriangleStrip(drawPoints.data(), drawPoints.size(), {m_Color, 0, 0, 255});
}

namespace {
	constexpr std::size_t c_MaxTextBitmapCacheEntries = 256;
	constexpr std::size_t c_MaxTextBitmapCacheBytes = 8u * 1024u * 1024u;

	struct TextBitmapCacheKey {
		std::string m_Text;
		bool m_IsSmall = false;
		int m_Alignment = 0;
		unsigned long m_FontColor = 0;
		const GUIFont* m_Font = nullptr;
		const GUIFont* m_BitmapFont = nullptr;
		float m_BitmapScale = 1.0F;
		int m_FontKerning = 0;
		int m_BitmapFontKerning = 0;

		bool operator==(const TextBitmapCacheKey& other) const {
			return m_IsSmall == other.m_IsSmall && m_Alignment == other.m_Alignment && m_FontColor == other.m_FontColor && m_BitmapScale == other.m_BitmapScale &&
			       m_FontKerning == other.m_FontKerning && m_BitmapFontKerning == other.m_BitmapFontKerning &&
			       m_Font == other.m_Font && m_BitmapFont == other.m_BitmapFont && m_Text == other.m_Text;
		}
	};

	struct TextBitmapCacheKeyHash {
		std::size_t operator()(const TextBitmapCacheKey& key) const {
			std::size_t hash = std::hash<std::string>{}(key.m_Text);
			const auto combine = [&hash](std::size_t value) { hash ^= value + static_cast<std::size_t>(0x9e3779b97f4a7c15ULL) + (hash << 6) + (hash >> 2); };
			combine(std::hash<bool>{}(key.m_IsSmall));
			combine(std::hash<int>{}(key.m_Alignment));
			combine(std::hash<unsigned long>{}(key.m_FontColor));
			combine(std::hash<const GUIFont*>{}(key.m_Font));
			combine(std::hash<const GUIFont*>{}(key.m_BitmapFont));
			combine(std::hash<float>{}(key.m_BitmapScale));
			combine(std::hash<int>{}(key.m_FontKerning));
			combine(std::hash<int>{}(key.m_BitmapFontKerning));
			return hash;
		}
	};

	class TextBitmapCache {
	public:
		struct Entry {
			BITMAP* m_Bitmap = nullptr;
			float m_Scale = 1.0F;
			Vector m_TargetPosAlignment;
		};

	private:
		struct CacheItem {
			TextBitmapCacheKey m_Key;
			Entry m_Entry;
			std::size_t m_Bytes = 0;
		};

	public:
		Entry* Find(const TextBitmapCacheKey& key) {
			const auto lookup = m_Lookup.find(key);
			if (lookup == m_Lookup.end()) {
				return nullptr;
			}
			m_Items.splice(m_Items.begin(), m_Items, lookup->second);
			lookup->second = m_Items.begin();
			return &lookup->second->m_Entry;
		}

		Entry* Insert(const TextBitmapCacheKey& key, BITMAP* bitmap, float scale, const Vector& targetPosAlignment) {
			const std::size_t bytes = bitmap ? static_cast<std::size_t>(bitmap->w) * static_cast<std::size_t>(bitmap->h) : 0;
			m_Items.push_front(CacheItem{key, Entry{bitmap, scale, targetPosAlignment}, bytes});
			const auto item = m_Items.begin();
			m_Lookup.emplace(item->m_Key, item);
			m_TotalBytes += bytes;
			Trim();
			return &item->m_Entry;
		}

		void Clear() {
			if (!m_Items.empty()) {
				// Flush any batched vertices that still reference cached textures before deleting them.
				rlDrawRenderBatchActive();
			}
			for (CacheItem& item: m_Items) {
				DestroyEntry(item.m_Entry);
			}
			m_Items.clear();
			m_Lookup.clear();
			m_TotalBytes = 0;
		}

	private:
		static void DestroyEntry(Entry& entry) {
			if (entry.m_Bitmap) {
				g_GLResourceMan.DestroyBitmapInfo(entry.m_Bitmap);
				destroy_bitmap(entry.m_Bitmap);
				entry.m_Bitmap = nullptr;
			}
		}

		void Trim() {
			if (m_Items.size() <= c_MaxTextBitmapCacheEntries && (m_TotalBytes <= c_MaxTextBitmapCacheBytes || m_Items.size() <= 1)) {
				return;
			}
			// Flush any batched vertices that still reference cached textures before evicting them.
			rlDrawRenderBatchActive();
			while (m_Items.size() > c_MaxTextBitmapCacheEntries || (m_TotalBytes > c_MaxTextBitmapCacheBytes && m_Items.size() > 1)) {
				auto evicted = std::prev(m_Items.end());
				m_Lookup.erase(evicted->m_Key);
				m_TotalBytes -= evicted->m_Bytes;
				DestroyEntry(evicted->m_Entry);
				m_Items.pop_back();
			}
		}

		std::list<CacheItem> m_Items;
		std::unordered_map<TextBitmapCacheKey, std::list<CacheItem>::iterator, TextBitmapCacheKeyHash> m_Lookup;
		std::size_t m_TotalBytes = 0;
	};

	TextBitmapCache& GetTextBitmapCache() {
		// Intentionally never destroyed: the cache is cleared explicitly before GL teardown so no static destructor touches GL.
		static TextBitmapCache* cache = new TextBitmapCache();
		return *cache;
	}
} // namespace

void TextPrimitive::ClearTextCache() { GetTextBitmapCache().Clear(); }

void TextPrimitive::CreateTextBitmap() {
	m_TextBitmap = nullptr;
	if (m_Text.empty()) {
		return;
	}
	GUIFont* font = m_IsSmall ? g_FrameMan.GetSmallFont() : g_FrameMan.GetLargeFont();
	if (!font) {
		return;
	}
	const unsigned long fontColor = font->GetColor();

	// Render the text using the render resolution font so it stays sharp when the frame is drawn at that resolution.
	GUIFont* bitmapFont = font;
	float bitmapScale = 1.0F;
	if (GUIFont* highResFont = g_FrameMan.GetHighResHudFont(font); highResFont && highResFont != font && highResFont->GetScale() > 1.01F) {
		bitmapFont = highResFont;
		bitmapScale = highResFont->GetScale();
	}

	const bool bitmapFontIgnoresColor = bitmapFont->IsTTF();
	const unsigned long cacheColor = bitmapFontIgnoresColor ? 0UL : fontColor;
	TextBitmapCacheKey key{m_Text, m_IsSmall, m_Alignment, cacheColor, font, bitmapFont, bitmapScale, font->GetKerning(), bitmapFont->GetKerning()};
	TextBitmapCache& cache = GetTextBitmapCache();
	if (const TextBitmapCache::Entry* cached = cache.Find(key)) {
		m_TextBitmap = cached->m_Bitmap;
		m_TargetPosAlignment = cached->m_TargetPosAlignment;
		m_TextBitmapScale = cached->m_Scale;
		return;
	}

	if (bitmapFont != font) {
		if (!bitmapFontIgnoresColor) {
			bitmapFont->CacheColor(fontColor);
		}
		bitmapFont->SetColor(fontColor);
	}

	const int textWidth = font->CalculateWidth(m_Text);
	const int textHeight = font->CalculateHeight(m_Text);
	const int measuredWidth = std::max(textWidth, bitmapFont->CalculateWidth(m_Text));
	const int measuredHeight = std::max(textHeight, bitmapFont->CalculateHeight(m_Text));
	constexpr int c_TextBitmapPadding = 4;

	int leftExtent = 0;
	int rightExtent = measuredWidth;
	if (m_Alignment == GUIFont::Centre) {
		leftExtent = measuredWidth / 2;
		rightExtent = measuredWidth - leftExtent;
	} else if (m_Alignment == GUIFont::Right) {
		leftExtent = measuredWidth;
		rightExtent = 0;
	}
	const int leftOverflow = std::max(0, leftExtent - textWidth);
	const int anchorX = textWidth + leftOverflow;
	const int canvasLogicalWidth = anchorX + rightExtent + c_TextBitmapPadding;
	const int canvasLogicalHeight = measuredHeight + c_TextBitmapPadding;

	drawing_mode(DRAW_MODE_SOLID, nullptr, 0, 0);
	m_TextBitmapScale = bitmapScale;

	const int bitmapWidth = std::max(1, static_cast<int>(std::lround(static_cast<float>(canvasLogicalWidth) * m_TextBitmapScale)));
	const int bitmapHeight = std::max(1, static_cast<int>(std::lround(static_cast<float>(canvasLogicalHeight) * m_TextBitmapScale)));

	BITMAP* textBitmap = create_bitmap_ex(8, bitmapWidth, bitmapHeight);
	if (!textBitmap) {
		return;
	}
	clear_to_color(textBitmap, ColorKeys::g_MaskColor);
	AllegroBitmap tempDrawAllegroBitmap(textBitmap, m_TextBitmapScale);
	bitmapFont->DrawAligned(&tempDrawAllegroBitmap, anchorX, 0, m_Text, m_Alignment);
	m_TargetPosAlignment = Vector(static_cast<float>(anchorX), 0);

	const TextBitmapCache::Entry* entry = cache.Insert(key, textBitmap, m_TextBitmapScale, m_TargetPosAlignment);
	m_TextBitmap = entry->m_Bitmap;
}

void TextPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	if (m_Text.empty()) {
		return;
	}

	const Vector anchorPos = WrapCoordinates(targetPos, m_StartPos);

	// Draw the text natively at the render resolution straight into the high resolution HUD layer when it's available.
	if (g_FrameMan.IsMirroringHudText() && g_FrameMan.GetHighResHUDScreen() && m_RotAngle == 0.0F) {
		GUIFont* font = m_IsSmall ? g_FrameMan.GetSmallFont() : g_FrameMan.GetLargeFont();
		if (GUIFont* highResFont = g_FrameMan.GetHighResHudFont(font); highResFont && highResFont != font) {
			if (!highResFont->IsTTF()) {
				highResFont->CacheColor(font->GetColor());
			}
			highResFont->SetColor(font->GetColor());
			Vector screenPos = g_CameraMan.ApplyZoomToScreenPos(anchorPos, Vector(static_cast<float>(drawScreen->w), static_cast<float>(drawScreen->h)), g_SceneMan.GetLastUpdatedScreen());
			highResFont->DrawAligned(g_FrameMan.GetHighResHUDScreen()->GetBitmap(),
			                         screenPos.GetFloorIntX() + g_FrameMan.GetHudMirrorOffsetX(),
			                         screenPos.GetFloorIntY() + g_FrameMan.GetHudMirrorOffsetY(),
			                         m_Text, m_Alignment);
			return;
		}
	}

	CreateTextBitmap();
	if (!m_TextBitmap) {
		return;
	}

	Vector drawStart = anchorPos - m_TargetPosAlignment;
	Rectangle bitmapRect(0.0f, 0.0f, m_TextBitmap->w, m_TextBitmap->h);
	Rectangle destRect(
	    drawStart.m_X,
	    drawStart.m_Y,
	    m_TextBitmap->w / m_TextBitmapScale,
	    m_TextBitmap->h / m_TextBitmapScale);
	DrawTexturePro(m_TextBitmap, bitmapRect, destRect, {0.0f, 0.0f}, m_RotAngle, {255, 255, 255, 255});
}

TextPrimitive::~TextPrimitive() = default;

void BitmapPrimitive::Draw(BITMAP* drawScreen, const Vector& targetPos) {
	if (!m_Bitmap) {
		return;
	}

	Vector drawStart = WrapCoordinates(targetPos, m_StartPos);

	Rectangle flippedRect(
	    drawStart.m_X - m_Bitmap->w / 2,
	    drawStart.m_Y - m_Bitmap->h / 2,
	    (m_VFlipped ? -m_Bitmap->w : m_Bitmap->w) * m_Scale,
	    (m_HFlipped ? -m_Bitmap->h : m_Bitmap->h) * m_Scale);

	DrawTexturePro(m_Bitmap, Rectangle(0.0f, 0.0f, m_Bitmap->w, m_Bitmap->h), flippedRect, {0.0f, 0.0f}, m_RotAngle, {255, 255, 255, 255});
}
