#include "SceneLayer.h"

#include "FrameMan.h"
#include "SceneMan.h"
#include "SettingsMan.h"
#include "ActivityMan.h"
#include "ThreadMan.h"
#include "GLResourceMan.h"
#include "BigTexture.h"

#include "Draw.h"
#include "tracy/Tracy.hpp"
#include "tracy/TracyOpenGL.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

using namespace RTE;

ConcreteClassInfo(SceneLayerTracked, Entity, 0);
ConcreteClassInfo(SceneLayer, Entity, 0);
ConcreteClassInfo(StaticSceneLayer, Entity, 0);

namespace {
	// Maximum number of rects kept in a pending bucket (dirty/raw-write) before collapsing them into their bounding union.
	constexpr size_t c_MaxPendingDirtyRects = 64;
	// Maximum number of regions uploaded for a layer in one frame; excess rects are greedily merged into their cheapest neighbour.
	constexpr size_t c_MaxUploadRects = 16;
	// Above this many merged rects, pre-cluster into an 8x8 grid to bound the greedy merge work.
	constexpr size_t c_GridClusterThreshold = 64;

	/// Normalizes and clamps an inclusive pixel rect to bitmap bounds. Returns false if the rect does not intersect the bitmap at all.
	bool ClampRectToBitmap(const IntRect& rect, int width, int height, IntRect& outRect) {
		// Empty bitmaps (e.g. after Clear/ResetDirtyState while a stale worker calls MarkDirty) have no valid bounds to clamp to.
		if (width <= 0 || height <= 0) {
			return false;
		}
		int left = std::min(rect.m_Left, rect.m_Right);
		int right = std::max(rect.m_Left, rect.m_Right);
		int top = std::min(rect.m_Top, rect.m_Bottom);
		int bottom = std::max(rect.m_Top, rect.m_Bottom);

		if (right < 0 || left >= width || bottom < 0 || top >= height) {
			return false;
		}

		left = std::clamp(left, 0, width - 1);
		right = std::clamp(right, 0, width - 1);
		top = std::clamp(top, 0, height - 1);
		bottom = std::clamp(bottom, 0, height - 1);
		if (left > right || top > bottom) {
			return false;
		}

		outRect = IntRect(left, top, right, bottom);
		return true;
	}

	bool RectsTouchOrOverlap(const IntRect& a, const IntRect& b) {
		return a.m_Left <= b.m_Right + 1 && b.m_Left <= a.m_Right + 1 && a.m_Top <= b.m_Bottom + 1 && b.m_Top <= a.m_Bottom + 1;
	}

	IntRect UnionRects(const IntRect& a, const IntRect& b) {
		return IntRect(std::min(a.m_Left, b.m_Left), std::min(a.m_Top, b.m_Top), std::max(a.m_Right, b.m_Right), std::max(a.m_Bottom, b.m_Bottom));
	}

	long long RectArea(const IntRect& rect) {
		return static_cast<long long>(rect.m_Right - rect.m_Left + 1) * static_cast<long long>(rect.m_Bottom - rect.m_Top + 1);
	}

	/// Appends a rect to a pending bucket, collapsing it to its bounding union once it grows past c_MaxPendingDirtyRects.
	void AppendPendingRect(std::vector<IntRect>& rects, const IntRect& rect) {
		rects.push_back(rect);
		if (rects.size() > c_MaxPendingDirtyRects) {
			IntRect unionRect = rects.front();
			for (size_t i = 1; i < rects.size(); ++i) {
				unionRect = UnionRects(unionRect, rects[i]);
			}
			rects.clear();
			rects.push_back(unionRect);
		}
	}

	/// Merges overlapping or touching rects. Output always covers every input rect.
	void MergeOverlappingRects(std::vector<IntRect>& rects) {
		std::vector<IntRect> merged;
		merged.reserve(rects.size());
		for (const IntRect& rect: rects) {
			bool mergedIntoExisting = false;
			for (IntRect& existing: merged) {
				if (RectsTouchOrOverlap(existing, rect)) {
					existing = UnionRects(existing, rect);
					mergedIntoExisting = true;
					break;
				}
			}
			if (!mergedIntoExisting) {
				merged.push_back(rect);
			}
		}
		rects = std::move(merged);
	}

	/// Clusters rects into an 8x8 grid over their combined bounds, producing at most 64 rects. Output always covers every input rect.
	std::vector<IntRect> GridClusterRects(const std::vector<IntRect>& rects) {
		IntRect bounds = rects.front();
		for (const IntRect& rect: rects) {
			bounds = UnionRects(bounds, rect);
		}
		const long long boundsWidth = std::max(1, bounds.m_Right - bounds.m_Left + 1);
		const long long boundsHeight = std::max(1, bounds.m_Bottom - bounds.m_Top + 1);
		std::vector<IntRect> cells(64, IntRect(0, 0, 0, 0));
		std::array<bool, 64> cellUsed{};
		for (const IntRect& rect: rects) {
			// Assign by center so a rect spanning cells doesn't expand every cell it touches.
			const int midX = rect.m_Left + (rect.m_Right - rect.m_Left) / 2;
			const int midY = rect.m_Top + (rect.m_Bottom - rect.m_Top) / 2;
			const int cellX = std::clamp(static_cast<int>((static_cast<long long>(midX - bounds.m_Left) * 8) / boundsWidth), 0, 7);
			const int cellY = std::clamp(static_cast<int>((static_cast<long long>(midY - bounds.m_Top) * 8) / boundsHeight), 0, 7);
			const int cellIndex = cellY * 8 + cellX;
			cells[cellIndex] = cellUsed[cellIndex] ? UnionRects(cells[cellIndex], rect) : rect;
			cellUsed[cellIndex] = true;
		}
		std::vector<IntRect> clustered;
		clustered.reserve(64);
		for (int i = 0; i < 64; ++i) {
			if (cellUsed[i]) {
				clustered.push_back(cells[i]);
			}
		}
		return clustered;
	}

	/// Greedily merges the pair of rects whose bounding union adds the least area until at most maxCount rects remain. Output always covers every input rect.
	void GreedyMergeRects(std::vector<IntRect>& rects, size_t maxCount) {
		while (rects.size() > maxCount) {
			size_t bestA = 0;
			size_t bestB = 1;
			long long bestAreaIncrease = std::numeric_limits<long long>::max();
			for (size_t i = 0; i < rects.size(); ++i) {
				for (size_t j = i + 1; j < rects.size(); ++j) {
					const long long areaIncrease = RectArea(UnionRects(rects[i], rects[j])) - RectArea(rects[i]) - RectArea(rects[j]);
					if (areaIncrease < bestAreaIncrease) {
						bestAreaIncrease = areaIncrease;
						bestA = i;
						bestB = j;
					}
				}
			}
			const IntRect mergedRect = UnionRects(rects[bestA], rects[bestB]);
			if (bestB != rects.size() - 1) {
				rects[bestB] = rects.back();
			}
			rects.pop_back();
			rects[bestA] = mergedRect;
		}
	}

	/// Merges overlapping/touching rects, then reduces to at most c_MaxUploadRects via grid clustering (for huge sets) and greedy min-area-increase merges. Output always covers every input rect and never collapses scattered rects into a single full-map bounding rect.
	void CoalesceDirtyRects(std::vector<IntRect>& rects) {
		if (rects.size() <= 1) {
			return;
		}
		if (rects.size() > c_GridClusterThreshold) {
			// Bound the merge work for very large inputs: clustering first keeps every rect covered while reducing to at most 64 rects.
			rects = GridClusterRects(rects);
		}
		MergeOverlappingRects(rects);
		if (rects.size() > c_MaxUploadRects) {
			GreedyMergeRects(rects, c_MaxUploadRects);
		}
	}
} // namespace

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::SceneLayerImpl() {
	Clear();
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::~SceneLayerImpl() {
	Destroy(true);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Clear() {
	if (m_BitmapClearTask.valid()) {
		m_BitmapClearTask.wait();
	}
	m_BitmapFile.Reset();
	m_MainBitmap = nullptr;
	m_BackBitmap = nullptr;
	m_MainTexture.reset();
	m_MainBaseColor = ColorKeys::g_InvalidColor;
	m_BackBaseColor = ColorKeys::g_InvalidColor;
	m_Drawings.clear();
	ResetDirtyState(true);
	m_MainBitmapOwned = false;
	m_DrawMasked = true;
	m_WrapX = true;
	m_WrapY = true;
	m_OriginOffset.Reset();
	m_Offset.Reset();
	m_ZOrder = 0.0F;
	m_ScrollInfo.SetXY(1.0F, 1.0F);
	m_ScrollRatio.SetXY(1.0F, 1.0F);
	m_ScaleFactor.SetXY(1.0F, 1.0F);
	m_ScaledDimensions.SetXY(1.0F, 1.0F);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Create(const ContentFile& bitmapFile, bool drawMasked, const Vector& offset, bool wrapX, bool wrapY, const Vector& scrollInfo) {
	m_BitmapFile = bitmapFile;
	m_MainBitmap = m_BitmapFile.GetAsBitmap();
	Create(m_MainBitmap, drawMasked, offset, wrapX, wrapY, scrollInfo);

	m_MainBitmapOwned = false;

	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Create(BITMAP* bitmap, bool drawMasked, const Vector& offset, bool wrapX, bool wrapY, const Vector& scrollInfo) {
	m_MainBitmap = bitmap;
	RTEAssert(m_MainBitmap, "Null bitmap passed in when creating SceneLayerImpl!");

	m_MainBitmapOwned = true;

	m_BackBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
	m_MainBaseColor = ColorKeys::g_InvalidColor;
	m_BackBaseColor = ColorKeys::g_InvalidColor;
	if constexpr (!STATIC_TEXTURE) {
		m_MainTexture = std::make_unique<BigTexture>(m_MainBitmap);
	}
	m_Drawings.clear();
	ResetDirtyState(true);

	m_DrawMasked = drawMasked;
	m_Offset = offset;
	m_WrapX = wrapX;
	m_WrapY = wrapY;
	m_ScrollInfo = scrollInfo;

	InitScrollRatios();

	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Create(const SceneLayerImpl& reference) {
	Entity::Create(reference);

	m_BitmapFile = reference.m_BitmapFile;
	m_DrawMasked = reference.m_DrawMasked;
	m_ZOrder = reference.m_ZOrder;
	m_WrapX = reference.m_WrapX;
	m_WrapY = reference.m_WrapY;
	m_OriginOffset = reference.m_OriginOffset;
	m_ScrollInfo = reference.m_ScrollInfo;
	m_ScrollRatio = reference.m_ScrollRatio;
	m_ScaleFactor = reference.m_ScaleFactor;
	m_ScaledDimensions = reference.m_ScaledDimensions;

	if (reference.m_MainBitmap) {
		// Make a copy of the bitmap because it can be modified in some use cases.
		BITMAP* bitmapToCopy = reference.m_MainBitmap;
		RTEAssert(bitmapToCopy, "Couldn't load the bitmap file specified for SceneLayerImpl!");

		m_MainBitmap = create_bitmap_ex(bitmap_color_depth(bitmapToCopy), bitmapToCopy->w, bitmapToCopy->h);
		RTEAssert(m_MainBitmap, "Failed to allocate BITMAP in SceneLayerImpl::Create");
		blit(bitmapToCopy, m_MainBitmap, 0, 0, 0, 0, bitmapToCopy->w, bitmapToCopy->h);

		m_BackBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
		// The copied main bitmap has the same background as the reference's main bitmap; the fresh back buffer's content is unknown.
		m_MainBaseColor = reference.m_MainBaseColor;
		m_BackBaseColor = ColorKeys::g_InvalidColor;

		if constexpr (!STATIC_TEXTURE) {
			m_MainTexture = std::make_unique<BigTexture>(m_MainBitmap);
		}

		InitScrollRatios();

		m_MainBitmapOwned = true;
	} else {
		// If no bitmap to copy, then it has to be loaded with LoadData.
		m_MainBitmapOwned = false;
		m_MainBaseColor = ColorKeys::g_InvalidColor;
		m_BackBaseColor = ColorKeys::g_InvalidColor;
	}
	m_Drawings.clear();
	ResetDirtyState(true);
	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ReadProperty(const std::string_view& propName, Reader& reader) {
	StartPropertyList(return Entity::ReadProperty(propName, reader));

	MatchProperty("WrapX", { reader >> m_WrapX; });
	MatchProperty("WrapY", { reader >> m_WrapY; });
	MatchProperty("BitmapFile", { reader >> m_BitmapFile; });

	EndPropertyList;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Save(Writer& writer) const {
	Entity::Save(writer);

	writer.NewPropertyWithValue("WrapX", m_WrapX);
	writer.NewPropertyWithValue("WrapY", m_WrapY);
	writer.NewPropertyWithValue("BitmapFile", m_BitmapFile);

	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Destroy(bool notInherited) {
	// Wait for any async backbuffer clear task before destroying the bitmaps it may still be writing to.
	if (m_BitmapClearTask.valid()) {
		m_BitmapClearTask.wait();
	}
	if (m_MainBitmapOwned && m_MainBitmap) {
		destroy_bitmap(m_MainBitmap);
	}
	if (m_BackBitmap) {
		destroy_bitmap(m_BackBitmap);
	}
	if (!notInherited) {
		Entity::Destroy();
	}
	Clear();
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::InitScrollRatios(bool initForNetworkPlayer, int player) {
	float mainBitmapWidth = static_cast<float>(m_MainBitmap->w);
	float mainBitmapHeight = static_cast<float>(m_MainBitmap->h);
	float playerScreenWidth = static_cast<float>(initForNetworkPlayer ? g_FrameMan.GetPlayerFrameBufferWidth(player) : g_FrameMan.GetPlayerScreenWidth());
	float playerScreenHeight = static_cast<float>(initForNetworkPlayer ? g_FrameMan.GetPlayerFrameBufferHeight(player) : g_FrameMan.GetPlayerScreenHeight());

	if (m_WrapX) {
		m_ScrollRatio.SetX(m_ScrollInfo.GetX());
	} else {
		if (m_ScrollInfo.GetX() == -1.0F || m_ScrollInfo.GetX() == 1.0F) {
			m_ScrollRatio.SetX(1.0F);
		} else if (m_ScrollInfo.GetX() == playerScreenWidth) {
			m_ScrollRatio.SetX(mainBitmapWidth - playerScreenWidth);
		} else if (mainBitmapWidth == playerScreenWidth) {
			m_ScrollRatio.SetX(1.0F / (m_ScrollInfo.GetX() - playerScreenWidth));
		} else {
			m_ScrollRatio.SetX((mainBitmapWidth - playerScreenWidth) / (m_ScrollInfo.GetX() - playerScreenWidth));
		}
	}
	if (m_WrapY) {
		m_ScrollRatio.SetY(m_ScrollInfo.GetY());
	} else {
		if (m_ScrollInfo.GetY() == -1.0F || m_ScrollInfo.GetY() == 1.0) {
			m_ScrollRatio.SetY(1.0F);
		} else if (m_ScrollInfo.GetY() == playerScreenHeight) {
			m_ScrollRatio.SetY(mainBitmapHeight - playerScreenHeight);
		} else if (mainBitmapHeight == playerScreenHeight) {
			m_ScrollRatio.SetY(1.0F / (m_ScrollInfo.GetY() - playerScreenHeight));
		} else {
			m_ScrollRatio.SetY((mainBitmapHeight - playerScreenHeight) / (m_ScrollInfo.GetY() - playerScreenHeight));
		}
	}
	m_ScaledDimensions.SetXY(mainBitmapWidth * m_ScaleFactor.GetX(), mainBitmapHeight * m_ScaleFactor.GetY());
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::LoadData() {
	if (m_BitmapClearTask.valid()) {
		m_BitmapClearTask.wait();
	}
	if (m_MainBitmapOwned) {
		destroy_bitmap(m_MainBitmap);
		m_MainBitmap = nullptr;
	}
	// Destroy any previous back buffer so reloading data doesn't leak it.
	if (m_BackBitmap) {
		destroy_bitmap(m_BackBitmap);
		m_BackBitmap = nullptr;
	}

	// Load from disk and take ownership. Don't cache because the bitmap will be modified.
	m_MainBitmap = m_BitmapFile.GetAsBitmap(COLORCONV_NONE, false);
	m_MainBitmapOwned = true;

	m_BackBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
	if constexpr (!STATIC_TEXTURE) {
		m_MainTexture = std::make_unique<BigTexture>(m_MainBitmap);
	}
	m_MainBaseColor = ColorKeys::g_InvalidColor;
	m_BackBaseColor = ColorKeys::g_InvalidColor;
	m_Drawings.clear();
	ResetDirtyState(true);

	InitScrollRatios();
	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::SaveData(const std::string& bitmapPath) {
	if (bitmapPath.empty()) {
		return -1;
	}

	if (m_MainBitmap) {
		// Make a copy of the bitmap to pass to the thread because the bitmap may be offloaded mid thread and everything will be on fire.
		BITMAP* outputBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
		blit(m_MainBitmap, outputBitmap, 0, 0, 0, 0, m_MainBitmap->w, m_MainBitmap->h);

		m_BitmapFile.SetDataPath(bitmapPath);

		PALETTE palette;
		get_palette(palette);
		if (save_png(bitmapPath.c_str(), outputBitmap, palette) != 0) {
			RTEAbort(std::string("Failed to save SceneLayerImpl bitmap to path and name: " + bitmapPath));
		}
		destroy_bitmap(outputBitmap);
	}
	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
std::unique_ptr<BITMAP> SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::CopyBitmap() const {
	BITMAP* outputBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
	if (m_MainBitmap) {
		outputBitmap = create_bitmap_ex(bitmap_color_depth(m_MainBitmap), m_MainBitmap->w, m_MainBitmap->h);
		blit(m_MainBitmap, outputBitmap, 0, 0, 0, 0, m_MainBitmap->w, m_MainBitmap->h);
	}
	return std::unique_ptr<BITMAP>(outputBitmap);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ClearData() {
	if (m_BitmapClearTask.valid()) {
		m_BitmapClearTask.wait();
	}
	if (m_MainBitmap && m_MainBitmapOwned) {
		destroy_bitmap(m_MainBitmap);
	}
	m_MainBitmap = nullptr;
	m_MainTexture.reset();
	m_MainBitmapOwned = false;

	if (m_BackBitmap) {
		destroy_bitmap(m_BackBitmap);
	}
	m_BackBitmap = nullptr;
	m_MainBaseColor = ColorKeys::g_InvalidColor;
	m_BackBaseColor = ColorKeys::g_InvalidColor;
	m_Drawings.clear();
	ResetDirtyState(true);

	return 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::SetScaleFactor(const Vector& newScale) {
	m_ScaleFactor = newScale;
	if (m_MainBitmap) {
		m_ScaledDimensions.SetXY(static_cast<float>(m_MainBitmap->w) * newScale.GetX(), static_cast<float>(m_MainBitmap->h) * newScale.GetY());
	}
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
int SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::GetPixel(int pixelX, int pixelY) const {
	WrapPosition(pixelX, pixelY);
	return (pixelX < 0 || pixelX >= m_MainBitmap->w || pixelY < 0 || pixelY >= m_MainBitmap->h) ? MaterialColorKeys::g_MaterialAir : _getpixel(m_MainBitmap, pixelX, pixelY);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::SetPixel(int pixelX, int pixelY, int materialID) {
	RTEAssert(m_MainBitmapOwned, "Trying to set a pixel of a SceneLayer's bitmap which isn't owned!");

	WrapPosition(pixelX, pixelY);

	if (pixelX < 0 || pixelX >= m_MainBitmap->w || pixelY < 0 || pixelY >= m_MainBitmap->h) {
		return;
	}
	_putpixel(m_MainBitmap, pixelX, pixelY, materialID);

	RegisterDrawing(pixelX, pixelY, pixelX, pixelY);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
bool SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::IsWithinBounds(const int pixelX, const int pixelY, const int margin) const {
	return (m_WrapX || (pixelX >= -margin && pixelX < m_MainBitmap->w + margin)) && (m_WrapY || (pixelY >= -margin && pixelY < m_MainBitmap->h + margin));
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ResetDirtyState(bool fullDirty) {
	std::lock_guard<std::mutex> lock(m_DirtyMutex);
	m_FullUploadNeeded = fullDirty;
	// Cache the bitmap dimensions under the lock so MarkDirty never has to read the bitmap pointer from a worker thread.
	m_BitmapWidth = m_MainBitmap ? m_MainBitmap->w : 0;
	m_BitmapHeight = m_MainBitmap ? m_MainBitmap->h : 0;
	m_DirtyRects.clear();
	m_DirtyVersion = 0;
	m_RawWriteRects.clear();
	m_PreviousDrawnRects.clear();
	m_UploadedDrawingCount = 0;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::MarkDirty(int left, int top, int right, int bottom) {
	if constexpr (STATIC_TEXTURE) {
		// Static layers upload their bitmap once through the static texture cache; no per-frame dirty upload exists.
		return;
	}
	IntRect rect(0, 0, 0, 0);
	std::lock_guard<std::mutex> lock(m_DirtyMutex);
	if (!ClampRectToBitmap(IntRect(left, top, right, bottom), m_BitmapWidth, m_BitmapHeight, rect)) {
		return;
	}
	if constexpr (TRACK_DRAWINGS) {
		// Raw writes bypass RegisterDrawing, so record them separately for the next ClearBitmap backbuffer clear even while a full upload is pending.
		AppendPendingRect(m_RawWriteRects, rect);
	}
	if (m_FullUploadNeeded) {
		// A pending full upload already covers this region for the GPU upload. Locking here also synchronizes with UploadDirty consuming the flag.
		return;
	}
	AppendPendingRect(m_DirtyRects, rect);
	++m_DirtyVersion;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::MarkFullDirty() {
	if constexpr (STATIC_TEXTURE) {
		return;
	}
	std::lock_guard<std::mutex> lock(m_DirtyMutex);
	m_FullUploadNeeded = true;
	m_DirtyRects.clear();
	++m_DirtyVersion;
	m_PreviousDrawnRects.clear();
	// m_RawWriteRects is intentionally kept: those regions still need clearing from the backbuffer by ClearBitmap.
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ClearBitmap(ColorKeys clearTo) {
	RTEAssert(m_MainBitmapOwned, "Bitmap not owned! We shouldn't be clearing this!");

	if (m_BitmapClearTask.valid()) {
		m_BitmapClearTask.wait();
	}

	std::vector<IntRect> drawingsToClear;
	if constexpr (TRACK_DRAWINGS) {
		// The freshly swapped-in main bitmap is clean, but the GPU texture still contains what was drawn last frame; track every drawn region as separate clamped rects (not one bounding union) to re-upload next draw and clear it.
		std::vector<IntRect> previousRects;
		{
			std::lock_guard<std::mutex> lock(m_DirtyMutex);
			// m_Drawings is main-thread only (RegisterDrawing/ClearBitmap/UploadDirty all run on the main thread).
			drawingsToClear.reserve(m_Drawings.size() + m_RawWriteRects.size() + m_DirtyRects.size());
			drawingsToClear.insert(drawingsToClear.end(), m_Drawings.begin(), m_Drawings.end());
			// Raw-written regions that bypassed RegisterDrawing, plus any not-yet-uploaded dirty rects, must also be cleared out of the backbuffer.
			drawingsToClear.insert(drawingsToClear.end(), m_RawWriteRects.begin(), m_RawWriteRects.end());
			drawingsToClear.insert(drawingsToClear.end(), m_DirtyRects.begin(), m_DirtyRects.end());

			previousRects.reserve(drawingsToClear.size() + m_PreviousDrawnRects.size());
			auto appendClampedPrevious = [&](const std::vector<IntRect>& source) {
				for (const IntRect& rect: source) {
					IntRect clamped(0, 0, 0, 0);
					if (ClampRectToBitmap(rect, m_BitmapWidth, m_BitmapHeight, clamped)) {
						previousRects.push_back(clamped);
					}
				}
			};
			appendClampedPrevious(drawingsToClear);
			// Keep any still-pending previous rects if several clears happen without an intervening upload.
			appendClampedPrevious(m_PreviousDrawnRects);
			m_PreviousDrawnRects.clear();
			m_RawWriteRects.clear();
			m_DirtyRects.clear();
			++m_DirtyVersion;
			m_UploadedDrawingCount = 0;
			m_BitmapWidth = m_MainBitmap ? m_MainBitmap->w : 0;
			m_BitmapHeight = m_MainBitmap ? m_MainBitmap->h : 0;
		}
		// Coalesce outside the mutex so worker-thread MarkDirty calls are never held up by the merge.
		CoalesceDirtyRects(previousRects);
		{
			std::lock_guard<std::mutex> lock(m_DirtyMutex);
			m_PreviousDrawnRects = std::move(previousRects);
		}
		// ClearDrawings runs on a worker thread, so m_Drawings must not be cleared until it has been copied into the task below.
	}

	// The back buffer's background must match the requested clear color before it becomes the main buffer, otherwise the new main bitmap would show stale content (e.g. a bitmap loaded from disk or cleared to a different color).
	if (m_BackBaseColor != clearTo) {
		// Note: We're clearing to a different color than expected, which is expensive! We should always aim to clear to the same color to avoid it as much as possible.
		clear_to_color(m_BackBitmap, clearTo);
		m_BackBaseColor = clearTo;
	}

	std::swap(m_MainBitmap, m_BackBitmap);
	std::swap(m_MainBaseColor, m_BackBaseColor);

	if constexpr (!STATIC_TEXTURE) {
		if (m_MainTexture) {
			// Keep the GPU texture pointed at the current main bitmap after the swap for every non-static layer (not just tracked ones).
			m_MainTexture->m_Bitmap = m_MainBitmap;
		}
	}

	// Start a new thread to clear the backbuffer bitmap asynchronously. Tracked layers only clear the recorded drawing rects, so an empty set is a no-op and the submission can be skipped; untracked layers must always clear the whole backbuffer.
	if (!TRACK_DRAWINGS || !drawingsToClear.empty()) {
		m_BitmapClearTask = g_ThreadMan.GetPriorityThreadPool().submit([this, clearTo](BITMAP* bitmap, std::vector<IntRect> drawings) {
			ZoneScopedN("Clear Tracked Backbuffer");
			ClearDrawings(bitmap, drawings, clearTo);
		},
		                                                               m_BackBitmap, std::move(drawingsToClear));
	}

	m_Drawings.clear(); // This was copied into the new thread, so can be safely deleted.

	if constexpr (!TRACK_DRAWINGS) {
		// Untracked layers clear the whole backbuffer asynchronously, so once the task completes it is uniformly clearTo.
		m_BackBaseColor = clearTo;
		// The new main bitmap is freshly cleared but the GPU texture still has the previous contents.
		MarkFullDirty();
	}
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
bool SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::WrapPosition(int& posX, int& posY) const {
	int oldX = posX;
	int oldY = posY;

	// Most positions are already inside the layer, and those are left as they are without needing the division.
	if (m_WrapX) {
		int width = m_ScaledDimensions.GetFloorIntX();
		if (posX < 0 || posX >= width) {
			posX %= width;
			if (posX < 0) {
				posX += width;
			}
		}
	}

	if (m_WrapY) {
		int height = m_ScaledDimensions.GetFloorIntY();
		if (posY < 0 || posY >= height) {
			posY %= height;
			if (posY < 0) {
				posY += height;
			}
		}
	}

	return oldX != posX || oldY != posY;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
bool SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ForceBounds(int& posX, int& posY) const {
	bool wrapped = false;
	int width = m_ScaledDimensions.GetFloorIntX();
	int height = m_ScaledDimensions.GetFloorIntY();

	if (posX < 0) {
		if (m_WrapX) {
			while (posX < 0) {
				posX += width;
			}
			wrapped = true;
		} else {
			posX = 0;
		}
	}
	if (posY < 0) {
		if (m_WrapY) {
			while (posY < 0) {
				posY += height;
			}
			wrapped = true;
		} else {
			posY = 0;
		}
	}
	if (posX >= width) {
		if (m_WrapX) {
			posX %= width;
			wrapped = true;
		} else {
			posX = width - 1;
		}
	}
	if (posY >= height) {
		if (m_WrapY) {
			posY %= height;
			wrapped = true;
		} else {
			posY = height - 1;
		}
	}
	return wrapped;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
bool SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ForceBoundsOrWrapPosition(Vector& pos, bool forceBounds) const {
	int posX = pos.GetFloorIntX();
	int posY = pos.GetFloorIntY();
	bool wrapped = forceBounds ? ForceBounds(posX, posY) : WrapPosition(posX, posY);
	pos.SetXY(static_cast<float>(posX) + (pos.GetX() - std::floor(pos.GetX())), static_cast<float>(posY) + (pos.GetY() - std::floor(pos.GetY())));

	return wrapped;
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::RegisterDrawing(int left, int top, int right, int bottom) {
	if constexpr (TRACK_DRAWINGS) {
		// Tracked layers upload new m_Drawings entries directly; avoid duplicating them into m_DirtyRects.
		m_Drawings.emplace_back(left, top, right, bottom);
	} else {
		MarkDirty(left, top, right, bottom);
	}
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::RegisterDrawing(const Vector& center, float radius) {
	if (radius <= 0.0F) {
		return;
	}
	RegisterDrawing(static_cast<int>(std::floor(center.GetX() - radius)), static_cast<int>(std::floor(center.GetY() - radius)), static_cast<int>(std::floor(center.GetX() + radius)), static_cast<int>(std::floor(center.GetY() + radius)));
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::UploadDirty() {
	if constexpr (STATIC_TEXTURE) {
		return;
	} else {
		if (!m_MainBitmap || !m_MainTexture) {
			return;
		}
		// The GPU texture must always mirror the current main bitmap: ClearBitmap swaps the main and back buffers, so re-point the texture before every upload for all non-static layers, not just tracked ones.
		m_MainTexture->m_Bitmap = m_MainBitmap;

		const int bitmapWidth = m_MainBitmap->w;
		const int bitmapHeight = m_MainBitmap->h;
		if (bitmapWidth <= 0 || bitmapHeight <= 0) {
			return;
		}

		bool uploadFull = false;
		std::vector<IntRect> uploadRects;
		size_t pendingDrawingCount = 0;
		size_t capturedDirtyCount = 0;
		size_t capturedDirtyVersion = 0;
		{
			std::lock_guard<std::mutex> lock(m_DirtyMutex);
			if (m_FullUploadNeeded) {
				// Consume the full-upload request under the lock so concurrent MarkDirty calls during the GL upload queue for the next frame.
				uploadFull = true;
				m_FullUploadNeeded = false;
				m_DirtyRects.clear();
				++m_DirtyVersion;
				if constexpr (TRACK_DRAWINGS) {
					m_PreviousDrawnRects.clear();
					m_UploadedDrawingCount = m_Drawings.size();
				}
			} else {
				if constexpr (TRACK_DRAWINGS) {
					for (const IntRect& previousRect: m_PreviousDrawnRects) {
						IntRect clamped(0, 0, 0, 0);
						if (ClampRectToBitmap(previousRect, bitmapWidth, bitmapHeight, clamped)) {
							uploadRects.push_back(clamped);
						}
					}
					for (size_t i = m_UploadedDrawingCount; i < m_Drawings.size(); ++i) {
						IntRect clamped(0, 0, 0, 0);
						if (ClampRectToBitmap(m_Drawings[i], bitmapWidth, bitmapHeight, clamped)) {
							uploadRects.push_back(clamped);
						}
					}
					pendingDrawingCount = m_Drawings.size();
				}
				// Leave m_DirtyRects in place until the upload succeeds so a failed upload can retry.
				capturedDirtyCount = m_DirtyRects.size();
				capturedDirtyVersion = m_DirtyVersion;
				for (const IntRect& dirtyRect: m_DirtyRects) {
					IntRect clamped(0, 0, 0, 0);
					if (ClampRectToBitmap(dirtyRect, bitmapWidth, bitmapHeight, clamped)) {
						uploadRects.push_back(clamped);
					}
				}
			}
		}

		// Hold no lock while issuing GL uploads. Note: m_MainBitmap pixels may be written by worker threads (pre-existing); the copy inside BigTexture::Update tolerates a torn read.
		bool uploadSucceeded = true;
		if (uploadFull) {
			uploadSucceeded = m_MainTexture->Update(Box(Vector(0.0F, 0.0F), static_cast<float>(bitmapWidth), static_cast<float>(bitmapHeight)));
		} else if (!uploadRects.empty()) {
			CoalesceDirtyRects(uploadRects);
			for (const IntRect& rect: uploadRects) {
				if (!m_MainTexture->Update(Box(
				        Vector(static_cast<float>(rect.m_Left), static_cast<float>(rect.m_Top)),
				        static_cast<float>(rect.m_Right - rect.m_Left + 1),
				        static_cast<float>(rect.m_Bottom - rect.m_Top + 1)))) {
					uploadSucceeded = false;
					break;
				}
			}
		}

		std::lock_guard<std::mutex> lock(m_DirtyMutex);
		if (!uploadSucceeded) {
			// Retry with a full upload on the next draw. Dirty bookkeeping (dirty/raw rects, previous rects, uploaded drawing count) is left untouched so nothing is lost; re-uploading already-successful rects is idempotent.
			m_FullUploadNeeded = true;
			return;
		}
		if (uploadFull) {
			return;
		}
		if (capturedDirtyCount > 0 && m_DirtyVersion == capturedDirtyVersion) {
			// Nothing changed m_DirtyRects during the upload, so all captured rects are uploaded and can be dropped.
			m_DirtyRects.clear();
		}
		// If m_DirtyVersion changed, MarkDirty queued or collapsed rects during the upload; leave the whole bucket queued for the next frame (re-uploading already-uploaded rects is safe) so no new write is dropped.
		if constexpr (TRACK_DRAWINGS) {
			// m_PreviousDrawnRects and m_Drawings are only modified on the main thread, so the snapshot is still valid.
			m_PreviousDrawnRects.clear();
		}
		m_UploadedDrawingCount = pendingDrawingCount;
	}
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::Draw(const Box& targetDimensions, Box& targetBox, bool offsetNeedsScrollRatioAdjustment) {
	RTEAssert(m_MainBitmap, "Data of this SceneLayerImpl has not been loaded before trying to draw!");
	if constexpr (!STATIC_TEXTURE) {
		RTEAssert(m_MainTexture, "Texture of this SceneLayerImpl has not bee created before trying to draw!");
	}
	ZoneScoped;
	TracyGpuZone("SceneLayer::Draw");
	if (offsetNeedsScrollRatioAdjustment) {
		m_Offset.SetXY(std::floor(m_Offset.GetX() * m_ScrollRatio.GetX()), std::floor(m_Offset.GetY() * m_ScrollRatio.GetY()));
	}
	if (targetBox.IsEmpty()) {
		targetBox = targetDimensions;
	}
	if (!m_WrapX && targetDimensions.GetWidth() > targetBox.GetWidth()) {
		m_Offset.SetX(0);
	}
	if (!m_WrapY && targetDimensions.GetHeight() > targetBox.GetHeight()) {
		m_Offset.SetY(0);
	}

	m_Offset -= m_OriginOffset;
	WrapPosition(m_Offset);
	if constexpr (!STATIC_TEXTURE) {
		if (m_MainBitmapOwned) {
			UploadDirty();
		}
	}

	bool drawScaled = m_ScaleFactor.GetX() > 1.0F || m_ScaleFactor.GetY() > 1.0F;

	DrawTiled(targetDimensions, targetBox, drawScaled);
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::DrawTiled(const Box& targetDimensions, const Box& targetBox, bool drawScaled) const {
	ZoneScoped;
	TracyGpuZone("SceneLayer::DrawTiled");
	float bitmapWidth = m_ScaledDimensions.m_X;
	float bitmapHeight = m_ScaledDimensions.m_Y;
	int areaToCoverX = m_Offset.GetFloorIntX() + targetBox.GetCorner().GetFloorIntX() + std::min(targetDimensions.GetWidth(), targetBox.GetWidth());
	int areaToCoverY = m_Offset.GetFloorIntY() + targetBox.GetCorner().GetFloorIntY() + std::min(targetDimensions.GetHeight(), targetBox.GetHeight());

	if (!m_DrawMasked) {
		rlDrawRenderBatchActive();
		const GLint maskedUniformLocation = Shader::GetCachedDrawMaskedUniformLocation(rlGetShaderCurrent());
		rlEnableShader(rlGetShaderCurrent());
		glUniform1i(maskedUniformLocation, 0);
	}

	rlZDepth(m_ZOrder);

	for (int tiledOffsetX = 0; tiledOffsetX < areaToCoverX;) {
		float destX = targetBox.GetCorner().GetFloorIntX() + tiledOffsetX - m_Offset.GetFloorIntX();

		for (int tiledOffsetY = 0; tiledOffsetY < areaToCoverY;) {
			float destY = targetBox.GetCorner().GetFloorIntY() + tiledOffsetY - m_Offset.GetFloorIntY();
			if constexpr (STATIC_TEXTURE) {
				DrawTexturePro(
				    g_GLResourceMan.GetStaticTextureFromBitmap(m_MainBitmap),
				    {0.0f, 0.0f, static_cast<float>(m_MainBitmap->w), static_cast<float>(m_MainBitmap->h)},
				    {destX, destY, bitmapWidth, bitmapHeight},
				    {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
			} else {
				m_MainTexture->Draw(
				    {0.0f, 0.0f, static_cast<float>(m_MainBitmap->w), static_cast<float>(m_MainBitmap->h)},
				    {destX, destY, bitmapWidth, bitmapHeight});
			}
			if (!m_WrapY) {
				break;
			}
			tiledOffsetY += bitmapHeight;
		}
		if (!m_WrapX) {
			break;
		}
		tiledOffsetX += bitmapWidth;
	}

	rlZDepth(c_DefaultDrawDepth);

	if (!m_DrawMasked) {
		rlDrawRenderBatchActive();
		const GLint drawMaskedUniform = Shader::GetCachedDrawMaskedUniformLocation(rlGetShaderCurrent());
		rlEnableShader(rlGetShaderCurrent());
		glUniform1i(drawMaskedUniform, 1);
	}
}

template <bool TRACK_DRAWINGS, bool STATIC_TEXTURE>
void SceneLayerImpl<TRACK_DRAWINGS, STATIC_TEXTURE>::ClearDrawings(BITMAP* bitmap, const std::vector<IntRect>& drawings, ColorKeys clearTo) const {
	if constexpr (TRACK_DRAWINGS) {
		for (const IntRect& rect: drawings) {
			int left = rect.m_Left;
			int top = rect.m_Top;
			int bottom = rect.m_Bottom;
			int right = rect.m_Right;

			rectfill(bitmap, left, top, right, bottom, clearTo);

			if (m_WrapX) {
				if (left < 0) {
					int wrapLeft = left + bitmap->w;
					int wrapRight = bitmap->w - 1;
					rectfill(bitmap, wrapLeft, top, wrapRight, bottom, clearTo);
				}

				if (right >= bitmap->w) {
					int wrapLeft = 0;
					int wrapRight = right - bitmap->w;
					rectfill(bitmap, wrapLeft, top, wrapRight, bottom, clearTo);
				}
			}

			if (m_WrapY) {
				if (top < 0) {
					int wrapTop = top + bitmap->h;
					int wrapBottom = bitmap->h - 1;
					rectfill(bitmap, left, wrapTop, right, wrapBottom, clearTo);
				}

				if (bottom >= bitmap->h) {
					int wrapTop = 0;
					int wrapBottom = bottom - bitmap->h;
					rectfill(bitmap, left, wrapTop, right, wrapBottom, clearTo);
				}
			}
		}
	} else {
		clear_to_color(bitmap, clearTo);
	}
}

// Force instantiation
template class RTE::SceneLayerImpl<false>;
template class RTE::SceneLayerImpl<false, true>;
template class RTE::SceneLayerImpl<true>;
