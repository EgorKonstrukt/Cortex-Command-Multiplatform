#include "PyroMan.h"

#include "Color.h"
#include "Constants.h"
#include "PostProcessMan.h"
#include "SceneMan.h"
#include "SLTerrain.h"

#include "allegro.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace RTE;

namespace {
	/// Shifts a flat width x height plane by whole cells, filling the exposed edges. Copies rows in the
	/// direction that never overwrites a row that still has to be read.
	template <typename T>
	void ShiftBuffer(std::vector<T>& buffer, int width, int height, int shiftX, int shiftY, const T& fillValue) {
		if (shiftX == 0 && shiftY == 0) {
			return;
		}
		if (std::abs(shiftX) >= width || std::abs(shiftY) >= height) {
			std::fill(buffer.begin(), buffer.end(), fillValue);
			return;
		}
		const int startY = shiftY > 0 ? 0 : height - 1;
		const int endY = shiftY > 0 ? height : -1;
		const int stepY = shiftY > 0 ? 1 : -1;
		const int copyWidth = width - std::abs(shiftX);
		const int destinationX = shiftX > 0 ? shiftX : 0;
		const int sourceX = shiftX > 0 ? 0 : -shiftX;

		for (int y = startY; y != endY; y += stepY) {
			T* destinationRow = buffer.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
			const int sourceY = y - shiftY;
			if (sourceY < 0 || sourceY >= height) {
				std::fill(destinationRow, destinationRow + width, fillValue);
				continue;
			}
			const T* sourceRow = buffer.data() + static_cast<std::size_t>(sourceY) * static_cast<std::size_t>(width);
			if (copyWidth > 0) {
				std::memmove(destinationRow + destinationX, sourceRow + sourceX, static_cast<std::size_t>(copyWidth) * sizeof(T));
			}
			if (shiftX > 0) {
				std::fill(destinationRow, destinationRow + shiftX, fillValue);
			} else if (shiftX < 0) {
				std::fill(destinationRow + width + shiftX, destinationRow + width, fillValue);
			}
		}
	}
	/// Converts a shockwave chamfer distance into a 0-255 intensity.
	std::uint8_t GetShockwaveIntensity(std::uint16_t distance) {
		if (distance == 0) {
			return 0;
		}
		const int intensity = 255 - static_cast<int>(distance) / 2;
		return static_cast<std::uint8_t>(std::clamp(intensity, 0, 255));
	}

	/// Conservative grid cell range that can write pixels to the target bitmap at the current view zoom.
	struct VisibleGridRange {
		int m_MinX;
		int m_MinY;
		int m_MaxX;
		int m_MaxY;
	};

	VisibleGridRange ComputeVisibleGridRange(const BITMAP* targetBitmap, float viewZoom, int offsetX, int offsetY) {
		const float width = static_cast<float>(targetBitmap->w);
		const float height = static_cast<float>(targetBitmap->h);
		const float zoom = viewZoom > 0.0F ? viewZoom : 1.0F;
		// DrawCellPixel expands each cell into a block of ceil(zoom) pixels around the screen center; pad covers that block and rounding.
		const float pad = static_cast<float>(std::max(1, static_cast<int>(std::ceil(zoom)))) + 2.0F;
		const float inverseZoom = 1.0F / zoom;
		const float centerX = width * 0.5F;
		const float centerY = height * 0.5F;
		const float minLogicalX = centerX + (0.0F - pad - centerX) * inverseZoom;
		const float maxLogicalX = centerX + (width + pad - centerX) * inverseZoom;
		const float minLogicalY = centerY + (0.0F - pad - centerY) * inverseZoom;
		const float maxLogicalY = centerY + (height + pad - centerY) * inverseZoom;
		return {
		    static_cast<int>(std::floor(minLogicalX)) - offsetX - 1,
		    static_cast<int>(std::floor(minLogicalY)) - offsetY - 1,
		    static_cast<int>(std::ceil(maxLogicalX)) - offsetX + 1,
		    static_cast<int>(std::ceil(maxLogicalY)) - offsetY + 1};
	}
} // namespace

PyroMan& PyroMan::Instance() {
	static PyroMan instance;
	return instance;
}

PyroMan::PyroMan() {
}

std::uint8_t PyroMan::GetElementDensity(Element element) {
	// Air (empty) is the lightest, then fire, smoke and finally embers. Gases rise into anything heavier.
	switch (element) {
		case Element::Fire:
			return 1;
		case Element::Smoke:
			return 2;
		case Element::Ember:
			return 3;
		default:
			return 0;
	}
}

void PyroMan::SetView(const Vector& viewTopLeft, int viewWidth, int viewHeight, float viewZoom) {
	m_ViewTopLeft = viewTopLeft;
	m_ViewWidth = std::max(1, viewWidth);
	m_ViewHeight = std::max(1, viewHeight);
	m_ViewZoom = viewZoom > 0.0F ? viewZoom : 1.0F;
	m_ViewSet = true;
}

void PyroMan::Clear() {
	std::fill(m_Cells.begin(), m_Cells.end(), Cell());
	std::fill(m_SolidMask.begin(), m_SolidMask.end(), 0);
	std::fill(m_ActiveStamp.begin(), m_ActiveStamp.end(), 0);
	std::fill(m_MovedStamp.begin(), m_MovedStamp.end(), 0);
	std::fill(m_Shockwave.begin(), m_Shockwave.end(), 0);
	m_ShockwaveFront.clear();
	m_ShockwaveTrail[0].clear();
	m_ShockwaveTrail[1].clear();
	m_ShockwaveInUse = false;
	m_ActiveCells.clear();
	m_ProcessingCells.clear();
	m_LiveCellCount = 0;
}

void PyroMan::InitializeColors() {
	// Hottest fire and embers use the palette's glow color so the post-processing makes them bloom.
	m_FireColorIndices[0] = static_cast<std::uint8_t>(g_YellowGlowColor);
	m_FireColorIndices[1] = static_cast<std::uint8_t>(Color(255, 200, 60).GetIndex());
	m_FireColorIndices[2] = static_cast<std::uint8_t>(Color(255, 130, 30).GetIndex());
	m_FireColorIndices[3] = static_cast<std::uint8_t>(Color(190, 60, 20).GetIndex());
	// Index 0 is the lightest smoke color.
	m_SmokeColorIndices[0] = static_cast<std::uint8_t>(Color(200, 200, 200).GetIndex());
	m_SmokeColorIndices[1] = static_cast<std::uint8_t>(Color(150, 150, 150).GetIndex());
	m_SmokeColorIndices[2] = static_cast<std::uint8_t>(Color(100, 100, 100).GetIndex());
	m_SmokeColorIndices[3] = static_cast<std::uint8_t>(Color(60, 60, 60).GetIndex());
	m_EmberColorIndex = static_cast<std::uint8_t>(g_YellowGlowColor);
	m_ShockwaveColorIndices[0] = static_cast<std::uint8_t>(Color(255, 255, 255).GetIndex());
	m_ShockwaveColorIndices[1] = static_cast<std::uint8_t>(Color(255, 240, 190).GetIndex());
	m_ShockwaveColorIndices[2] = static_cast<std::uint8_t>(Color(210, 210, 210).GetIndex());
	m_ShockwaveColorIndices[3] = static_cast<std::uint8_t>(Color(150, 150, 150).GetIndex());
	m_ColorsInitialized = true;
}

std::uint32_t PyroMan::RandomUInt() {
	// Xorshift32. Fast, allocation free and good enough for visual randomness.
	m_RandomState ^= m_RandomState << 13;
	m_RandomState ^= m_RandomState >> 17;
	m_RandomState ^= m_RandomState << 5;
	return m_RandomState;
}

void PyroMan::EnsureGrid() {
	if (!m_ViewSet) {
		return;
	}

	const int width = m_ViewWidth + 2 * c_Margin;
	const int height = m_ViewHeight + 2 * c_Margin;

	if (!m_GridInitialized || width != m_Width || height != m_Height) {
		m_Width = width;
		m_Height = height;
		m_Origin = Vector(std::floor(m_ViewTopLeft.m_X) - c_Margin, std::floor(m_ViewTopLeft.m_Y) - c_Margin);
		const std::size_t cellCount = static_cast<std::size_t>(m_Width) * static_cast<std::size_t>(m_Height);
		m_Cells.assign(cellCount, Cell());
		m_SolidMask.assign(cellCount, 0);
		m_ActiveStamp.assign(cellCount, 0);
		m_MovedStamp.assign(cellCount, 0);
		m_Shockwave.assign(cellCount, 0);
		m_ShockwaveFront.clear();
		m_ShockwaveTrail[0].clear();
		m_ShockwaveTrail[1].clear();
		m_ShockwaveInUse = false;
		m_ActiveCells.clear();
		m_ProcessingCells.clear();
		m_LiveCellCount = 0;
		m_GridInitialized = true;
		return;
	}

	const int newOriginX = static_cast<int>(std::floor(m_ViewTopLeft.m_X)) - c_Margin;
	const int newOriginY = static_cast<int>(std::floor(m_ViewTopLeft.m_Y)) - c_Margin;
	const int shiftX = newOriginX - static_cast<int>(m_Origin.m_X);
	const int shiftY = newOriginY - static_cast<int>(m_Origin.m_Y);
	if (shiftX != 0 || shiftY != 0) {
		ShiftGrid(shiftX, shiftY);
		m_Origin = Vector(static_cast<float>(newOriginX), static_cast<float>(newOriginY));
	}
}

void PyroMan::ShiftGrid(int shiftX, int shiftY) {
	if (shiftX == 0 && shiftY == 0) {
		return;
	}

	// If the whole grid scrolled away, there is nothing to keep.
	if (std::abs(shiftX) >= m_Width || std::abs(shiftY) >= m_Height) {
		std::fill(m_Cells.begin(), m_Cells.end(), Cell());
		m_ActiveCells.clear();
		m_LiveCellCount = 0;
		return;
	}

	// Copy rows in the direction that never overwrites a row that still has to be read.
	const int startY = shiftY > 0 ? 0 : m_Height - 1;
	const int endY = shiftY > 0 ? m_Height : -1;
	const int stepY = shiftY > 0 ? 1 : -1;
	const int copyWidth = m_Width - std::abs(shiftX);
	const int destinationX = shiftX > 0 ? shiftX : 0;
	const int sourceX = shiftX > 0 ? 0 : -shiftX;

	for (int y = startY; y != endY; y += stepY) {
		const int sourceY = y - shiftY;
		Cell* destinationRow = m_Cells.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(m_Width);
		if (sourceY < 0 || sourceY >= m_Height) {
			std::fill(destinationRow, destinationRow + m_Width, Cell());
			continue;
		}
		const Cell* sourceRow = m_Cells.data() + static_cast<std::size_t>(sourceY) * static_cast<std::size_t>(m_Width);
		if (copyWidth > 0) {
			std::memmove(destinationRow + destinationX, sourceRow + sourceX, static_cast<std::size_t>(copyWidth) * sizeof(Cell));
		}
		// Clear the newly exposed edge.
		if (shiftX > 0) {
			std::fill(destinationRow, destinationRow + shiftX, Cell());
		} else if (shiftX < 0) {
			std::fill(destinationRow + m_Width + shiftX, destinationRow + m_Width, Cell());
		}
	}

	// Terrain solidity is cheap to rebuild lazily.
	std::fill(m_SolidMask.begin(), m_SolidMask.end(), 0);
	++m_MoveGeneration;

	// Keep the shockwave anchored to the world as well.
	ShiftBuffer(m_Shockwave, m_Width, m_Height, shiftX, shiftY, static_cast<std::uint16_t>(0));
	std::vector<std::uint32_t> remappedFront;
	remappedFront.reserve(m_ShockwaveFront.size());
	for (const std::uint32_t index: m_ShockwaveFront) {
		const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width)) - shiftX;
		const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width)) - shiftY;
		if (x < 0 || y < 0 || x >= m_Width || y >= m_Height) {
			continue;
		}
		const std::uint32_t newIndex = static_cast<std::uint32_t>(y * m_Width + x);
		if (m_Shockwave[newIndex] > 0) {
			remappedFront.push_back(newIndex);
		}
	}
	m_ShockwaveFront.swap(remappedFront);

	// Move the active list along with the content and drop anything that left the grid.
	++m_ActiveGeneration;
	std::vector<std::uint32_t> remappedActiveCells;
	remappedActiveCells.reserve(m_ActiveCells.size());
	for (const std::uint32_t index: m_ActiveCells) {
		const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width)) - shiftX;
		const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width)) - shiftY;
		if (x < 0 || y < 0 || x >= m_Width || y >= m_Height) {
			continue;
		}
		const std::uint32_t newIndex = static_cast<std::uint32_t>(y * m_Width + x);
		if (m_Cells[newIndex].m_Element == Element::Empty || m_ActiveStamp[newIndex] == m_ActiveGeneration) {
			continue;
		}
		m_ActiveStamp[newIndex] = m_ActiveGeneration;
		remappedActiveCells.push_back(newIndex);
	}
	m_ActiveCells.swap(remappedActiveCells);
	m_LiveCellCount = m_ActiveCells.size();
}

void PyroMan::EnsurePressureGrid() {
	const int pressureWidth = (m_Width + c_PressureCellSize - 1) / c_PressureCellSize;
	const int pressureHeight = (m_Height + c_PressureCellSize - 1) / c_PressureCellSize;
	if (pressureWidth == m_PressureWidth && pressureHeight == m_PressureHeight) {
		return;
	}
	m_PressureWidth = pressureWidth;
	m_PressureHeight = pressureHeight;
	const std::size_t pressureCellCount = static_cast<std::size_t>(m_PressureWidth) * static_cast<std::size_t>(m_PressureHeight);
	m_PressureX.assign(pressureCellCount, 0.0F);
	m_PressureY.assign(pressureCellCount, 0.0F);
	m_PressureScratchX.assign(pressureCellCount, 0.0F);
	m_PressureScratchY.assign(pressureCellCount, 0.0F);
	m_Temperature.assign(pressureCellCount, 0.0F);
	m_TemperatureScratch.assign(pressureCellCount, 0.0F);
}

void PyroMan::UpdatePressure() {
	if (m_PressureWidth == 0) {
		return;
	}
	// One cheap blur pass and exponential decay: blast waves spread out and fade smoothly.
	for (int y = 0; y < m_PressureHeight; ++y) {
		for (int x = 0; x < m_PressureWidth; ++x) {
			const int index = y * m_PressureWidth + x;
			const int left = y * m_PressureWidth + std::max(x - 1, 0);
			const int right = y * m_PressureWidth + std::min(x + 1, m_PressureWidth - 1);
			const int up = std::max(y - 1, 0) * m_PressureWidth + x;
			const int down = std::min(y + 1, m_PressureHeight - 1) * m_PressureWidth + x;

			m_PressureScratchX[index] = (m_PressureX[index] * 0.4F + (m_PressureX[left] + m_PressureX[right] + m_PressureX[up] + m_PressureX[down]) * 0.15F) * 0.92F;
			m_PressureScratchY[index] = (m_PressureY[index] * 0.4F + (m_PressureY[left] + m_PressureY[right] + m_PressureY[up] + m_PressureY[down]) * 0.15F) * 0.92F;
		}
	}
	m_PressureX.swap(m_PressureScratchX);
	m_PressureY.swap(m_PressureScratchY);
}

void PyroMan::UpdateTemperature() {
	if (m_PressureWidth == 0) {
		return;
	}
	// Heat spreads and cools down. Ambient air is 0, so the field always relaxes back to it.
	for (int y = 0; y < m_PressureHeight; ++y) {
		for (int x = 0; x < m_PressureWidth; ++x) {
			const int index = y * m_PressureWidth + x;
			const int left = y * m_PressureWidth + std::max(x - 1, 0);
			const int right = y * m_PressureWidth + std::min(x + 1, m_PressureWidth - 1);
			const int up = std::max(y - 1, 0) * m_PressureWidth + x;
			const int down = std::min(y + 1, m_PressureHeight - 1) * m_PressureWidth + x;

			const float blurred = m_Temperature[index] * 0.4F + (m_Temperature[left] + m_Temperature[right] + m_Temperature[up] + m_Temperature[down]) * 0.15F;
			m_TemperatureScratch[index] = std::clamp(blurred * 0.9F, 0.0F, 4.0F);
		}
	}
	m_Temperature.swap(m_TemperatureScratch);
}

void PyroMan::AddTemperature(const Vector& center, float radius, float heat) {
	if (radius <= 0.0F || heat <= 0.0F) {
		return;
	}
	EnsurePressureGrid();
	if (m_PressureWidth == 0) {
		return;
	}

	const float centerX = (std::floor(center.m_X) - m_Origin.m_X) / static_cast<float>(c_PressureCellSize);
	const float centerY = (std::floor(center.m_Y) - m_Origin.m_Y) / static_cast<float>(c_PressureCellSize);
	const float pressureRadius = radius / static_cast<float>(c_PressureCellSize);

	for (int y = std::max(0, static_cast<int>(centerY - pressureRadius)); y <= std::min(m_PressureHeight - 1, static_cast<int>(centerY + pressureRadius)); ++y) {
		for (int x = std::max(0, static_cast<int>(centerX - pressureRadius)); x <= std::min(m_PressureWidth - 1, static_cast<int>(centerX + pressureRadius)); ++x) {
			const float deltaX = static_cast<float>(x) - centerX;
			const float deltaY = static_cast<float>(y) - centerY;
			const float distance = std::sqrt(deltaX * deltaX + deltaY * deltaY);
			if (distance >= pressureRadius) {
				continue;
			}
			const float falloff = 1.0F - distance / pressureRadius;
			const int index = y * m_PressureWidth + x;
			m_Temperature[index] = std::clamp(m_Temperature[index] + heat * falloff * falloff, 0.0F, 4.0F);
		}
	}
}

float PyroMan::SampleTemperature(int gridX, int gridY) const {
	if (m_PressureWidth == 0 || m_PressureHeight == 0) {
		return 0.0F;
	}
	const float scaledX = static_cast<float>(gridX) / static_cast<float>(c_PressureCellSize);
	const float scaledY = static_cast<float>(gridY) / static_cast<float>(c_PressureCellSize);
	const int x0 = std::clamp(static_cast<int>(std::floor(scaledX)), 0, m_PressureWidth - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(scaledY)), 0, m_PressureHeight - 1);
	const int x1 = std::min(x0 + 1, m_PressureWidth - 1);
	const int y1 = std::min(y0 + 1, m_PressureHeight - 1);
	const float tx = std::clamp(scaledX - static_cast<float>(x0), 0.0F, 1.0F);
	const float ty = std::clamp(scaledY - static_cast<float>(y0), 0.0F, 1.0F);

	const float top = m_Temperature[y0 * m_PressureWidth + x0] + (m_Temperature[y0 * m_PressureWidth + x1] - m_Temperature[y0 * m_PressureWidth + x0]) * tx;
	const float bottom = m_Temperature[y1 * m_PressureWidth + x0] + (m_Temperature[y1 * m_PressureWidth + x1] - m_Temperature[y1 * m_PressureWidth + x0]) * tx;
	return top + (bottom - top) * ty;
}

void PyroMan::AddPressure(const Vector& center, float radius, float strength) {
	if (radius <= 0.0F || strength <= 0.0F) {
		return;
	}
	EnsurePressureGrid();
	if (m_PressureWidth == 0) {
		return;
	}

	const float centerX = (std::floor(center.m_X) - m_Origin.m_X) / static_cast<float>(c_PressureCellSize);
	const float centerY = (std::floor(center.m_Y) - m_Origin.m_Y) / static_cast<float>(c_PressureCellSize);
	const float pressureRadius = radius / static_cast<float>(c_PressureCellSize);

	for (int y = std::max(0, static_cast<int>(centerY - pressureRadius)); y <= std::min(m_PressureHeight - 1, static_cast<int>(centerY + pressureRadius)); ++y) {
		for (int x = std::max(0, static_cast<int>(centerX - pressureRadius)); x <= std::min(m_PressureWidth - 1, static_cast<int>(centerX + pressureRadius)); ++x) {
			const float deltaX = static_cast<float>(x) - centerX;
			const float deltaY = static_cast<float>(y) - centerY;
			const float distance = std::sqrt(deltaX * deltaX + deltaY * deltaY);
			if (distance >= pressureRadius) {
				continue;
			}
			const float falloff = 1.0F - distance / pressureRadius;
			const float scale = strength * falloff * falloff / std::max(distance, 1.0F);
			const int index = y * m_PressureWidth + x;
			m_PressureX[index] += deltaX * scale;
			m_PressureY[index] += deltaY * scale;
		}
	}
}

void PyroMan::AddShockwave(const Vector& center) {
	if (!m_ViewSet || m_Shockwave.empty()) {
		return;
	}
	const int x = static_cast<int>(std::floor(center.m_X)) - static_cast<int>(m_Origin.m_X);
	const int y = static_cast<int>(std::floor(center.m_Y)) - static_cast<int>(m_Origin.m_Y);
	if (x < 0 || y < 0 || x >= m_Width || y >= m_Height || IsSolid(x, y)) {
		return;
	}
	const std::uint32_t index = static_cast<std::uint32_t>(y * m_Width + x);
	if (m_Shockwave[index] != 0 && m_Shockwave[index] <= 1) {
		return;
	}
	m_Shockwave[index] = 1;
	m_ShockwaveFront.push_back(index);
	m_ShockwaveInUse = true;
}

void PyroMan::UpdateShockwave() {
	if (m_ShockwaveFront.empty()) {
		// Once the wave is gone, reset the distance buffer so it is ready for the next blast.
		if (m_ShockwaveInUse) {
			std::fill(m_Shockwave.begin(), m_Shockwave.end(), 0);
			m_ShockwaveTrail[0].clear();
			m_ShockwaveTrail[1].clear();
			m_ShockwaveInUse = false;
		}
		return;
	}

	constexpr int expansionSteps = 10; //!< Cells the front travels per frame, for a fast, punchy wave.
	constexpr std::uint16_t maxDistance = 510; //!< Distance at which the wave has fully faded out.

	std::vector<std::uint32_t> nextFront;
	nextFront.reserve(m_ShockwaveFront.size() * 2);

	for (int step = 0; step < expansionSteps; ++step) {
		nextFront.clear();
		for (const std::uint32_t index: m_ShockwaveFront) {
			const std::uint16_t distance = m_Shockwave[index];
			if (distance >= maxDistance) {
				continue;
			}
			const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
			const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));

			for (int direction = 0; direction < 8; ++direction) {
				const int stepX = (direction == 0 || direction == 4 || direction == 5) ? -1 : ((direction == 1 || direction == 6 || direction == 7) ? 1 : 0);
				const int stepY = (direction == 2 || direction == 4 || direction == 6) ? -1 : ((direction == 3 || direction == 5 || direction == 7) ? 1 : 0);
				const int targetX = x + stepX;
				const int targetY = y + stepY;
				if (targetX < 0 || targetY < 0 || targetX >= m_Width || targetY >= m_Height || IsSolid(targetX, targetY)) {
					// A blast washing over a surface throws dust up, which is what makes it read as a real wave.
					if (targetX >= 0 && targetY >= 0 && targetX < m_Width && targetY < m_Height && (RandomUInt() & 15U) == 0U && m_Cells[index].m_Element == Element::Empty) {
						SetCell(index, Element::Smoke, static_cast<std::uint8_t>(90U + (RandomUInt() % 90U)), static_cast<std::uint8_t>(RandomUInt() % c_SmokeColors));
					}
					continue;
				}

				// Chamfer metric (10 straight, 14 diagonal) keeps the front round instead of square.
				const std::uint16_t nextDistance = static_cast<std::uint16_t>(distance + ((stepX != 0 && stepY != 0) ? 14 : 10));
				if (nextDistance >= maxDistance) {
					continue;
				}
				const std::uint32_t targetIndex = static_cast<std::uint32_t>(targetY * m_Width + targetX);
				if (m_Shockwave[targetIndex] != 0 && m_Shockwave[targetIndex] <= nextDistance) {
					continue;
				}
				m_Shockwave[targetIndex] = nextDistance;
				nextFront.push_back(targetIndex);

				const std::uint8_t intensity = GetShockwaveIntensity(nextDistance);

				// The blast front ignites and tears up the air it passes through, so the fireball grows
				// out of the wave instead of appearing as a ready made ball of particles.
				if (m_LiveCellCount < static_cast<std::size_t>(c_MaxLiveCells) && (RandomUInt() % 100U) < static_cast<std::uint32_t>(intensity) / 32U && m_Cells[targetIndex].m_Element == Element::Empty) {
					if (intensity > 140U) {
						SetCell(targetIndex, Element::Fire, static_cast<std::uint8_t>(20U + (RandomUInt() % 25U)), 0);
					} else {
						SetCell(targetIndex, Element::Smoke, static_cast<std::uint8_t>(200U + (RandomUInt() % 160U)), static_cast<std::uint8_t>(RandomUInt() % 2U));
					}
				}

				// The wave drags air along with it, pushing the pyro particles outward.
				if (m_PressureWidth > 0) {
					const int pressureX = std::clamp(targetX / c_PressureCellSize, 0, m_PressureWidth - 1);
					const int pressureY = std::clamp(targetY / c_PressureCellSize, 0, m_PressureHeight - 1);
					const int pressureIndex = pressureY * m_PressureWidth + pressureX;
					const float push = static_cast<float>(GetShockwaveIntensity(nextDistance)) / 255.0F * 0.65F;
					m_PressureX[pressureIndex] += static_cast<float>(stepX) * push;
					m_PressureY[pressureIndex] += static_cast<float>(stepY) * push;
				}
			}
		}
		m_ShockwaveFront.swap(nextFront);
		if (m_ShockwaveFront.empty()) {
			break;
		}
	}

	// Keep the last fronts around for a short fading trail behind the leading edge.
	m_ShockwaveTrail[1].swap(m_ShockwaveTrail[0]);
	m_ShockwaveTrail[0] = m_ShockwaveFront;
}

void PyroMan::DrawShockwave(BITMAP* targetBitmap, int offsetX, int offsetY) const {
	const int gridWidth = m_Width;
	if (gridWidth <= 0) {
		return;
	}
	const VisibleGridRange visibleRange = ComputeVisibleGridRange(targetBitmap, m_ViewZoom, offsetX, offsetY);
	const auto drawLayer = [&](const std::vector<std::uint32_t>& cells, int fixedColorIndex) {
		for (const std::uint32_t index: cells) {
			const int gridX = static_cast<int>(index % static_cast<std::uint32_t>(gridWidth));
			const int gridY = static_cast<int>(index / static_cast<std::uint32_t>(gridWidth));
			if (gridX < visibleRange.m_MinX || gridX > visibleRange.m_MaxX || gridY < visibleRange.m_MinY || gridY > visibleRange.m_MaxY) {
				continue;
			}
			const std::uint8_t intensity = GetShockwaveIntensity(m_Shockwave[index]);
			if (intensity < 12) {
				continue;
			}
			// Break the ring up a bit so it reads as a dusty pressure front instead of a perfect circle.
			if ((index * 2654435761U + intensity) % 100U < 18U) {
				continue;
			}
			const int x = offsetX + gridX;
			const int y = offsetY + gridY;
			int colorIndex = fixedColorIndex;
			if (colorIndex < 0) {
				colorIndex = intensity > 180 ? 0 : (intensity > 110 ? 1 : (intensity > 50 ? 2 : 3));
			}
			DrawCellPixel(targetBitmap, x, y, m_ShockwaveColorIndices[colorIndex]);
		}
	};

	// Older fronts fade out behind the leading edge.
	drawLayer(m_ShockwaveTrail[1], 3);
	drawLayer(m_ShockwaveTrail[0], 2);
	drawLayer(m_ShockwaveFront, -1);
}

Vector PyroMan::SamplePressure(int gridX, int gridY) const {
	if (m_PressureWidth == 0 || m_PressureHeight == 0) {
		return Vector();
	}

	const float scaledX = static_cast<float>(gridX) / static_cast<float>(c_PressureCellSize);
	const float scaledY = static_cast<float>(gridY) / static_cast<float>(c_PressureCellSize);
	const int x0 = std::clamp(static_cast<int>(std::floor(scaledX)), 0, m_PressureWidth - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(scaledY)), 0, m_PressureHeight - 1);
	const int x1 = std::min(x0 + 1, m_PressureWidth - 1);
	const int y1 = std::min(y0 + 1, m_PressureHeight - 1);
	const float tx = std::clamp(scaledX - static_cast<float>(x0), 0.0F, 1.0F);
	const float ty = std::clamp(scaledY - static_cast<float>(y0), 0.0F, 1.0F);

	const float topX = m_PressureX[y0 * m_PressureWidth + x0] + (m_PressureX[y0 * m_PressureWidth + x1] - m_PressureX[y0 * m_PressureWidth + x0]) * tx;
	const float bottomX = m_PressureX[y1 * m_PressureWidth + x0] + (m_PressureX[y1 * m_PressureWidth + x1] - m_PressureX[y1 * m_PressureWidth + x0]) * tx;
	const float topY = m_PressureY[y0 * m_PressureWidth + x0] + (m_PressureY[y0 * m_PressureWidth + x1] - m_PressureY[y0 * m_PressureWidth + x0]) * tx;
	const float bottomY = m_PressureY[y1 * m_PressureWidth + x0] + (m_PressureY[y1 * m_PressureWidth + x1] - m_PressureY[y1 * m_PressureWidth + x0]) * tx;

	return Vector(topX + (bottomX - topX) * ty, topY + (bottomY - topY) * ty);
}

bool PyroMan::TryPressureMove(std::uint32_t index) {
	const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
	const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));
	const Vector pressure = SamplePressure(x, y);

	const int stepX = pressure.m_X > 0.35F ? 1 : (pressure.m_X < -0.35F ? -1 : 0);
	const int stepY = pressure.m_Y > 0.35F ? 1 : (pressure.m_Y < -0.35F ? -1 : 0);
	if (stepX == 0 && stepY == 0) {
		return false;
	}
	const int targetX = x + stepX;
	const int targetY = y + stepY;
	if (targetX < 0 || targetY < 0 || targetX >= m_Width || targetY >= m_Height || IsSolid(targetX, targetY)) {
		return false;
	}
	SwapCells(index, static_cast<std::uint32_t>(targetY * m_Width + targetX));
	return true;
}

void PyroMan::Activate(std::uint32_t index) {
	if (index >= m_Cells.size()) {
		return;
	}
	if (m_ActiveStamp[index] != m_ActiveGeneration) {
		m_ActiveStamp[index] = m_ActiveGeneration;
		m_ActiveCells.push_back(index);
	}
}

bool PyroMan::IsSolid(int x, int y) {
	if (x < 0 || y < 0 || x >= m_Width || y >= m_Height) {
		return true;
	}
	const std::uint32_t index = static_cast<std::uint32_t>(y * m_Width + x);
	std::uint8_t& mask = m_SolidMask[index];
	if (mask == 0) {
		const SLTerrain* terrain = g_SceneMan.GetTerrain();
		const int worldX = static_cast<int>(m_Origin.m_X) + x;
		const int worldY = static_cast<int>(m_Origin.m_Y) + y;
		const int material = terrain ? terrain->GetMaterialPixel(worldX, worldY) : g_MaterialAir;
		mask = (material == g_MaterialAir) ? 1 : 2;
	}
	return mask == 2;
}

bool PyroMan::CanGasMoveInto(int x, int y, bool rising, std::uint8_t moverDensity) {
	if (x < 0 || y < 0 || x >= m_Width || y >= m_Height) {
		return false;
	}
	if (IsSolid(x, y)) {
		return false;
	}
	const std::uint32_t index = static_cast<std::uint32_t>(y * m_Width + x);
	const std::uint8_t targetDensity = GetElementDensity(m_Cells[index].m_Element);
	return rising ? targetDensity > moverDensity : targetDensity < moverDensity;
}

void PyroMan::SwapCells(std::uint32_t first, std::uint32_t second) {
	std::swap(m_Cells[first], m_Cells[second]);
	m_MovedStamp[first] = m_MoveGeneration;
	m_MovedStamp[second] = m_MoveGeneration;
	Activate(first);
	Activate(second);
}

void PyroMan::SetCell(std::uint32_t index, Element element, std::uint8_t life, std::uint8_t variant) {
	Cell& cell = m_Cells[index];
	if (cell.m_Element == Element::Empty && element != Element::Empty) {
		++m_LiveCellCount;
	} else if (cell.m_Element != Element::Empty && element == Element::Empty) {
		--m_LiveCellCount;
	}
	cell.m_Element = element;
	cell.m_Life = life;
	cell.m_Variant = variant;
	Activate(index);
}

void PyroMan::Update() {
	if (!m_Enabled || !m_ViewSet) {
		return;
	}
	if (!m_ColorsInitialized) {
		InitializeColors();
	}

	EnsureGrid();
	EnsurePressureGrid();
	UpdatePressure();
	UpdateTemperature();
	UpdateShockwave();

	// Take everything queued so far, including cells seeded this frame by explosions, as the snapshot to
	// simulate. New activations during the simulation go back into the active queue for the next frame.
	m_ProcessingCells.clear();
	m_ProcessingCells.swap(m_ActiveCells);

	++m_ActiveGeneration;
	++m_MoveGeneration;

	// Bucket the cells by row with a counting sort, then process from the bottom of the grid upwards,
	// so rising gases move into cells that have not been simulated yet this frame and cannot move twice.
	m_RowCounts.assign(m_Height + 1, 0);
	for (const std::uint32_t index: m_ProcessingCells) {
		++m_RowCounts[(index / static_cast<std::uint32_t>(m_Width)) + 1];
	}
	for (int row = 0; row < m_Height; ++row) {
		m_RowCounts[row + 1] += m_RowCounts[row];
	}
	m_RowCursors = m_RowCounts;
	m_SortedCells.resize(m_ProcessingCells.size());
	for (const std::uint32_t index: m_ProcessingCells) {
		const int row = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));
		m_SortedCells[m_RowCursors[row]++] = index;
	}

	for (int row = m_Height - 1; row >= 0; --row) {
		for (std::uint32_t cursor = m_RowCounts[row]; cursor < m_RowCounts[row + 1]; ++cursor) {
			const std::uint32_t index = m_SortedCells[cursor];
			if (m_MovedStamp[index] == m_MoveGeneration) {
				continue;
			}
			UpdateCell(index);
		}
	}

	// Bloom around any fire on screen. The glow pass only brightens the registered area, so this is cheap.
	int minX = m_Width;
	int minY = m_Height;
	int maxX = -1;
	int maxY = -1;
	for (const std::uint32_t index: m_ProcessingCells) {
		const Element element = m_Cells[index].m_Element;
		if (element != Element::Fire && element != Element::Ember) {
			continue;
		}
		const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
		const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));
		minX = std::min(minX, x);
		minY = std::min(minY, y);
		maxX = std::max(maxX, x);
		maxY = std::max(maxY, y);
	}
	if (maxX >= minX && maxY >= minY) {
		const Vector center = m_Origin + Vector(static_cast<float>(minX + maxX) * 0.5F, static_cast<float>(minY + maxY) * 0.5F);
		const float radius = std::max(static_cast<float>(maxX - minX), static_cast<float>(maxY - minY)) * 0.5F + 8.0F;
		g_PostProcessMan.RegisterGlowArea(center, radius);
	}
}

void PyroMan::UpdateCell(std::uint32_t index) {
	// Blast waves and wind push everything around before the element rules run.
	if (TryPressureMove(index)) {
		return;
	}
	switch (m_Cells[index].m_Element) {
		case Element::Fire:
			UpdateFire(index);
			break;
		case Element::Smoke:
			UpdateSmoke(index);
			break;
		case Element::Ember:
			UpdateEmber(index);
			break;
		default:
			break;
	}
}

void PyroMan::UpdateFire(std::uint32_t index) {
	const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
	const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));

	if (m_Cells[index].m_Life > 0) {
		--m_Cells[index].m_Life;
	}

	const std::uint8_t density = GetElementDensity(Element::Fire);
	const std::uint32_t random = RandomUInt();
	bool moved = false;

	// Fire heats the air around it, which is what drives the buoyancy of everything else.
	if (m_PressureWidth > 0) {
		const int pressureX = std::clamp(x / c_PressureCellSize, 0, m_PressureWidth - 1);
		const int pressureY = std::clamp(y / c_PressureCellSize, 0, m_PressureHeight - 1);
		float& temperature = m_Temperature[pressureY * m_PressureWidth + pressureX];
		temperature = std::min(4.0F, temperature + 0.08F);
	}

	// Fire climbs, but not every step, so flames flicker and linger instead of shooting up in a line.
	if (y > 0 && (random & 3U) != 0U && CanGasMoveInto(x, y - 1, true, density)) {
		// Bias diagonally to fan the flame out into a cone instead of a one pixel wide column.
		const int drift = (random & 4U) ? 1 : -1;
		const bool canDrift = x + drift >= 0 && x + drift < m_Width && CanGasMoveInto(x + drift, y - 1, true, density);
		if (canDrift && (random & 8U) != 0U) {
			SwapCells(index, static_cast<std::uint32_t>(index - m_Width + drift));
		} else {
			SwapCells(index, static_cast<std::uint32_t>(index - m_Width));
		}
		moved = true;
	} else if ((random & 7U) < 3U) {
		// Blocked: lick sideways around whatever is in the way.
		const int side = (random & 16U) ? 1 : -1;
		if (x + side >= 0 && x + side < m_Width && CanGasMoveInto(x + side, y, true, density)) {
			SwapCells(index, static_cast<std::uint32_t>(index + side));
			moved = true;
		}
	}

	if (!moved) {
		if (m_Cells[index].m_Life == 0) {
			// Burnt out: mostly turns into smoke, sometimes just vanishes.
			if ((RandomUInt() & 7U) != 0U) {
				SetCell(index, Element::Smoke, static_cast<std::uint8_t>(150U + (RandomUInt() % 170U)), static_cast<std::uint8_t>(RandomUInt() % c_SmokeColors));
			} else {
				SetCell(index, Element::Empty, 0, 0);
			}
		} else {
			Activate(index);
		}
	} else if (m_Cells[index].m_Element == Element::Empty && (RandomUInt() & 7U) == 0U) {
		// Leave a wisp of smoke behind the rising flame.
		SetCell(index, Element::Smoke, static_cast<std::uint8_t>(60U + (RandomUInt() % 100U)), static_cast<std::uint8_t>(RandomUInt() % c_SmokeColors));
	}
}

void PyroMan::UpdateSmoke(std::uint32_t index) {
	const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
	const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));

	if (m_Cells[index].m_Life > 0) {
		--m_Cells[index].m_Life;
	}

	const std::uint8_t density = GetElementDensity(Element::Smoke);
	const std::uint32_t random = RandomUInt();
	const std::uint8_t life = m_Cells[index].m_Life;
	bool moved = false;

	// Heat makes smoke rise, cold smoke just spreads and settles.
	const float temperature = SampleTemperature(x, y);
	const int riseChance = std::clamp(static_cast<int>(12.0F + temperature * 40.0F + (life > 100 ? 10.0F : 0.0F)), 5, 80);
	if (y > 0 && (random % 100U) < static_cast<std::uint32_t>(riseChance) && CanGasMoveInto(x, y - 1, true, density)) {
		SwapCells(index, static_cast<std::uint32_t>(index - m_Width));
		moved = true;
	}

	// Spread into the surrounding volume, downwards included, so gas fills rooms instead of
	// stacking into a single layer under a ceiling.
	for (int attempt = 0; attempt < 2 && !moved; ++attempt) {
		const int direction = static_cast<int>((random >> (attempt * 3)) % 3U);
		const int stepX = direction == 0 ? -1 : (direction == 1 ? 1 : 0);
		const int stepY = direction == 2 ? 1 : 0;
		const int targetX = x + stepX;
		const int targetY = y + stepY;
		if (targetX >= 0 && targetX < m_Width && targetY >= 0 && targetY < m_Height && CanGasMoveInto(targetX, targetY, false, density)) {
			SwapCells(index, static_cast<std::uint32_t>(targetY * m_Width + targetX));
			moved = true;
		}
	}

	if (!moved) {
		if (m_Cells[index].m_Life == 0) {
			SetCell(index, Element::Empty, 0, 0);
		} else {
			Activate(index);
		}
	}
}

void PyroMan::UpdateEmber(std::uint32_t index) {
	const int x = static_cast<int>(index % static_cast<std::uint32_t>(m_Width));
	const int y = static_cast<int>(index / static_cast<std::uint32_t>(m_Width));

	if (m_Cells[index].m_Life > 0) {
		--m_Cells[index].m_Life;
	}

	bool moved = false;
	if (y + 1 < m_Height && CanGasMoveInto(x, y + 1, false, GetElementDensity(Element::Ember))) {
		SwapCells(index, static_cast<std::uint32_t>(index + m_Width));
		moved = true;
	}

	if (!moved) {
		// Embers landing on something hot enough to catch fire.
		if (y + 1 < m_Height && IsSolid(x, y + 1) && (RandomUInt() & 3U) == 0U) {
			SetCell(index, Element::Fire, static_cast<std::uint8_t>(30U + (RandomUInt() % 30U)), 0);
		} else if (m_Cells[index].m_Life == 0) {
			SetCell(index, Element::Smoke, 60, 2);
		} else {
			Activate(index);
		}
	}
}

void PyroMan::Seed(const Vector& center, float radius, float fireChance, float emberChance, int maxCells) {
	if (!m_ViewSet || radius <= 0.0F || maxCells <= 0) {
		return;
	}

	EnsureGrid();

	const int centerX = static_cast<int>(std::floor(center.m_X)) - static_cast<int>(m_Origin.m_X);
	const int centerY = static_cast<int>(std::floor(center.m_Y)) - static_cast<int>(m_Origin.m_Y);
	const int radiusSquared = static_cast<int>(radius * radius);

	int seeded = 0;
	for (int y = std::max(0, centerY - static_cast<int>(radius)); y <= std::min(m_Height - 1, centerY + static_cast<int>(radius)); ++y) {
		for (int x = std::max(0, centerX - static_cast<int>(radius)); x <= std::min(m_Width - 1, centerX + static_cast<int>(radius)); ++x) {
			const int deltaX = x - centerX;
			const int deltaY = y - centerY;
			if (deltaX * deltaX + deltaY * deltaY > radiusSquared) {
				continue;
			}
			if (IsSolid(x, y)) {
				continue;
			}

			const std::uint32_t index = static_cast<std::uint32_t>(y * m_Width + x);
			const Cell& cell = m_Cells[index];
			const float distanceFactor = 1.0F - std::sqrt(static_cast<float>(deltaX * deltaX + deltaY * deltaY)) / radius;
			// Layered fireball: a dense hot core, a burning shell and a smoke rim that lingers.
			const float elementChance = distanceFactor > 0.55F ? 0.95F : (distanceFactor > 0.25F ? fireChance : 0.15F);
			if (RandomFloat() < elementChance) {
				const bool ember = RandomFloat() < emberChance;
				const std::uint8_t life = static_cast<std::uint8_t>(ember ? (50U + (RandomUInt() % 40U)) : (24U + (RandomUInt() % 28U)));
				if (cell.m_Element == Element::Empty || GetElementDensity(cell.m_Element) > GetElementDensity(Element::Fire)) {
					SetCell(index, ember ? Element::Ember : Element::Fire, life, 0);
					++seeded;
				}
			} else if (cell.m_Element == Element::Empty) {
				SetCell(index, Element::Smoke, static_cast<std::uint8_t>(220U + (RandomUInt() % 200U)), static_cast<std::uint8_t>(RandomUInt() % c_SmokeColors));
				++seeded;
			}
			if (seeded >= maxCells || static_cast<int>(m_LiveCellCount) >= c_MaxLiveCells) {
				return;
			}
		}
	}
}

void PyroMan::AddExplosion(const Vector& center, float radius, int strength) {
	const int maxCells = std::clamp(strength, 1, c_MaxLiveCells);
	AddShockwave(center);
	AddPressure(center, std::max(radius, 1.0F) * 0.5F, 5.0F);
	AddTemperature(center, std::max(radius, 1.0F), 2.5F);
	// A small, dense hot core. The rest of the fireball grows out of the shockwave front, so it
	// blooms outward instead of popping in as a finished ball of particles.
	Seed(center, 10.0F, 0.95F, 0.1F, std::min(maxCells, 300));
}

void PyroMan::AddFire(const Vector& center, float radius, int strength) {
	const int maxCells = std::clamp(strength, 1, c_MaxLiveCells);
	Seed(center, std::max(radius, 1.0F), 0.60F, 0.0F, maxCells);
}

std::uint8_t PyroMan::GetElementColor(const Cell& cell) const {
	switch (cell.m_Element) {
		case Element::Fire: {
			int colorIndex = 0;
			if (cell.m_Life > 18) {
				colorIndex = 0;
			} else if (cell.m_Life > 10) {
				colorIndex = 1;
			} else if (cell.m_Life > 4) {
				colorIndex = 2;
			} else {
				colorIndex = 3;
			}
			return m_FireColorIndices[colorIndex];
		}
		case Element::Smoke: {
			// Smoke fades smoothly from light to dark over its long life instead of popping out.
			int colorIndex = 0;
			if (cell.m_Life < 40) {
				colorIndex = 3;
			} else if (cell.m_Life < 100) {
				colorIndex = 2;
			} else if (cell.m_Life < 180) {
				colorIndex = 1;
			}
			return m_SmokeColorIndices[std::min<int>(colorIndex + (cell.m_Variant & 1U), c_SmokeColors - 1)];
		}
		case Element::Ember:
			return m_EmberColorIndex;
		default:
			return 0;
	}
}

void PyroMan::Draw(BITMAP* targetBitmap, const Vector& targetPos) const {
	if (!m_Enabled || !targetBitmap || !m_GridInitialized || !m_ColorsInitialized) {
		return;
	}

	const int offsetX = static_cast<int>(std::floor(m_Origin.m_X - targetPos.m_X));
	const int offsetY = static_cast<int>(std::floor(m_Origin.m_Y - targetPos.m_Y));
	const int gridWidth = m_Width;
	if (gridWidth <= 0) {
		return;
	}
	const VisibleGridRange visibleRange = ComputeVisibleGridRange(targetBitmap, m_ViewZoom, offsetX, offsetY);

	DrawShockwave(targetBitmap, offsetX, offsetY);

	for (const std::uint32_t index: m_ProcessingCells) {
		const int gridX = static_cast<int>(index % static_cast<std::uint32_t>(gridWidth));
		const int gridY = static_cast<int>(index / static_cast<std::uint32_t>(gridWidth));
		if (gridX < visibleRange.m_MinX || gridX > visibleRange.m_MaxX || gridY < visibleRange.m_MinY || gridY > visibleRange.m_MaxY) {
			continue;
		}
		const Cell& cell = m_Cells[index];
		if (cell.m_Element == Element::Empty) {
			continue;
		}
		const int x = offsetX + gridX;
		const int y = offsetY + gridY;
		DrawCellPixel(targetBitmap, x, y, GetElementColor(cell));
	}
}

void PyroMan::DrawCellPixel(BITMAP* targetBitmap, int logicalX, int logicalY, int colorIndex) const {
	if (m_ViewZoom == 1.0F) {
		if (logicalX >= 0 && logicalY >= 0 && logicalX < targetBitmap->w && logicalY < targetBitmap->h) {
			putpixel(targetBitmap, logicalX, logicalY, colorIndex);
		}
		return;
	}

	// Zooming happens around the screen center, matching the render projection. A cell covers a zoom-sized block when zoomed in.
	const float centerX = static_cast<float>(targetBitmap->w) * 0.5F;
	const float centerY = static_cast<float>(targetBitmap->h) * 0.5F;
	const int x = static_cast<int>(std::floor(centerX + (static_cast<float>(logicalX) - centerX) * m_ViewZoom));
	const int y = static_cast<int>(std::floor(centerY + (static_cast<float>(logicalY) - centerY) * m_ViewZoom));
	const int blockSize = std::max(1, static_cast<int>(std::ceil(m_ViewZoom)));
	for (int blockY = 0; blockY < blockSize; ++blockY) {
		for (int blockX = 0; blockX < blockSize; ++blockX) {
			const int screenX = x + blockX;
			const int screenY = y + blockY;
			if (screenX >= 0 && screenY >= 0 && screenX < targetBitmap->w && screenY < targetBitmap->h) {
				putpixel(targetBitmap, screenX, screenY, colorIndex);
			}
		}
	}
}
