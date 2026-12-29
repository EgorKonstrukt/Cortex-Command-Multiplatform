#pragma once

#include "Vector.h"

#include <cstdint>
#include <array>
#include <vector>

struct BITMAP;

namespace RTE {

	/// Powder Toy style per-pixel cellular automaton simulation of smoke, fire and embers.
	/// The grid follows the view in world coordinates and only active cells are simulated each frame, so a
	/// battle full of explosions costs proportional to the amount of burning pixels and nothing else.
	class PyroMan {

	public:
		/// Gets the sole instance of this manager.
		/// @return A reference to the sole instance of this manager.
		static PyroMan& Instance();

		/// Clears all simulated cells.
		void Clear();

		/// Sets the world view the simulation covers. Called from the drawing code, which knows the
		/// screen's world offset. The grid is re-anchored on the next update.
		/// @param viewTopLeft World position of the view's upper left corner.
		/// @param viewWidth Width of the view, in pixels.
		/// @param viewHeight Height of the view, in pixels.
		/// @param viewZoom Camera zoom of the view. Cells are drawn scaled around the screen center when zoomed.
		void SetView(const Vector& viewTopLeft, int viewWidth, int viewHeight, float viewZoom = 1.0F);

		/// Advances the simulation by one step. Supposed to be called once per frame.
		void Update();

		/// Draws all simulated cells to a bitmap.
		/// @param targetBitmap Bitmap to draw on.
		/// @param targetPos Absolute position of the target bitmap's upper left corner in the Scene.
		void Draw(BITMAP* targetBitmap, const Vector& targetPos) const;

		/// Seeds a fireball with fire, smoke and embers around a world position, and pushes a blast
		/// wave into the pressure field.
		/// @param center Center of the explosion, in scene coordinates.
		/// @param radius Radius of the fireball, in pixels.
		/// @param strength How many cells to seed, roughly. Clamped internally.
		void AddExplosion(const Vector& center, float radius, int strength = 100);

		/// Seeds fire and smoke around a world position, without embers.
		/// @param center Center of the fire, in scene coordinates.
		/// @param radius Radius of the fire, in pixels.
		/// @param strength How many cells to seed, roughly. Clamped internally.
		void AddFire(const Vector& center, float radius, int strength = 60);

		/// Gets whether the simulation is enabled.
		/// @return Whether the simulation is enabled.
		bool IsEnabled() const { return m_Enabled; }

		/// Adds an outward blast impulse to the air, pushing smoke, fire and embers around.
		/// @param center Center of the blast, in scene coordinates.
		/// @param radius Radius of the blast, in pixels.
		/// @param strength Velocity added at the center, in cells per step.
		void AddPressure(const Vector& center, float radius, float strength);

		/// Adds a shockwave centered at a world position. It expands through the air only, so walls and
		/// terrain block it instead of letting it pass through.
		/// @param center Center of the shockwave, in scene coordinates.
		void AddShockwave(const Vector& center);

		/// Sets whether the simulation is enabled.
		/// @param enabled Whether the simulation should run and draw.
		void SetEnabled(bool enabled) { m_Enabled = enabled; }

		/// Gets the number of live cells, useful for profiling.
		/// @return The number of live cells.
		int GetActiveCellCount() const { return static_cast<int>(m_LiveCellCount); }

	private:
		/// The simulated elements.
		enum class Element : std::uint8_t {
			Empty = 0,
			Smoke,
			Fire,
			Ember
		};

		/// One simulated pixel.
		struct Cell {
			Element m_Element = Element::Empty; //!< What this cell is made of.
			std::uint8_t m_Life = 0; //!< Remaining life of the element.
			std::uint8_t m_Variant = 0; //!< Random variation used for color.
		};

		static constexpr int c_Margin = 64; //!< Cells of margin around the view, so effects drift off screen before dying.
		static constexpr int c_MaxLiveCells = 40000; //!< Upper bound of simulated pixels, to keep the cost bounded in huge battles.
		static constexpr int c_FireColors = 4; //!< Number of fire palette entries.
		static constexpr int c_SmokeColors = 4; //!< Number of smoke palette entries.

		/// Constructor method used to instantiate a PyroMan object in system memory.
		PyroMan();

		/// Destructor method used to clean up a PyroMan object before deletion.
		~PyroMan() = default;

		// Disallow the use of some implicit methods.
		PyroMan(const PyroMan& reference) = delete;
		PyroMan& operator=(const PyroMan& rhs) = delete;

		/// Sets up the palette indices used to draw the elements.
		void InitializeColors();

		/// Makes sure the grid covers the current view, shifting existing cells along with the view.
		void EnsureGrid();

		/// Shifts the grid by whole cells, keeping the simulated content in world space.
		/// @param shiftX Horizontal shift, in cells.
		/// @param shiftY Vertical shift, in cells.
		void ShiftGrid(int shiftX, int shiftY);

		/// Queues a cell for simulation this frame.
		/// @param index Cell index.
		void Activate(std::uint32_t index);

		/// Whether a cell contains solid terrain.
		/// @param x Cell X coordinate.
		/// @param y Cell Y coordinate.
		/// @return Whether the cell is solid.
		bool IsSolid(int x, int y);

		/// Whether a gas can move into a cell, i.e. it is not solid and not occupied by a heavier element.
		/// @param x Cell X coordinate.
		/// @param y Cell Y coordinate.
		/// @param rising Whether the mover goes up (lighter than the target) instead of down.
		/// @param moverDensity Density of the moving element.
		/// @return Whether the element can swap into this cell.
		bool CanGasMoveInto(int x, int y, bool rising, std::uint8_t moverDensity);

		/// Gets how "heavy" an element is. Lighter elements rise through heavier ones.
		/// @param element Element to get the density of.
		/// @return Density of the element.
		static std::uint8_t GetElementDensity(Element element);

		/// Writes a cell and keeps the live cell count and active list up to date.
		/// @param index Cell index.
		/// @param element New element.
		/// @param life New life.
		/// @param variant New color variation.
		void SetCell(std::uint32_t index, Element element, std::uint8_t life, std::uint8_t variant);

		/// Gets the palette index to draw a cell with.
		/// @param cell Cell to get the color of.
		/// @return Palette index of the cell's color.
		std::uint8_t GetElementColor(const Cell& cell) const;

		/// Swaps two cells.
		/// @param first First cell index.
		/// @param second Second cell index.
		void SwapCells(std::uint32_t first, std::uint32_t second);

		/// Simulates one cell.
		/// @param index Cell index.
		void UpdateCell(std::uint32_t index);

		/// Simulates a fire cell.
		/// @param index Cell index.
		void UpdateFire(std::uint32_t index);

		/// Simulates a smoke cell.
		/// @param index Cell index.
		void UpdateSmoke(std::uint32_t index);

		/// Simulates an ember cell.
		/// @param index Cell index.
		void UpdateEmber(std::uint32_t index);

		/// Seeds cells around a world position.
		/// @param center Center position in scene coordinates.
		/// @param radius Radius in pixels.
		/// @param fireChance Chance for a cell in range to become fire.
		/// @param emberChance Chance for a cell in range to become an ember.
		/// @param maxCells Maximum amount of cells to seed.
		void Seed(const Vector& center, float radius, float fireChance, float emberChance, int maxCells);

		/// Makes sure the coarse pressure field matches the grid size.
		void EnsurePressureGrid();

		/// Decays and diffuses the pressure field by one step.
		void UpdatePressure();

		/// Decays and diffuses the heat field by one step.
		void UpdateTemperature();

		/// Adds heat to the temperature field around a world position.
		/// @param center Center of the heat, in scene coordinates.
		/// @param radius Radius of the heat, in pixels.
		/// @param heat Amount of heat added at the center.
		void AddTemperature(const Vector& center, float radius, float heat);

		/// Samples the temperature field at a grid cell with bilinear interpolation.
		/// @param gridX Cell X coordinate.
		/// @param gridY Cell Y coordinate.
		/// @return Temperature at that cell, roughly 0 is cold air and 1 is hot gas.
		float SampleTemperature(int gridX, int gridY) const;

		/// Expands the shockwave front by a few cells and feeds it into the pressure field.
		void UpdateShockwave();

		/// Draws the shockwave front.
		/// @param targetBitmap Bitmap to draw on.
		/// @param offsetX Screen offset of the grid.
		/// @param offsetY Screen offset of the grid.
		void DrawShockwave(BITMAP* targetBitmap, int offsetX, int offsetY) const;

		/// Draws one cell at a logical (zoom 1.0) screen position, scaled around the screen center when the view is zoomed.
		/// @param targetBitmap Bitmap to draw on.
		/// @param logicalX X position in logical screen coordinates.
		/// @param logicalY Y position in logical screen coordinates.
		/// @param colorIndex Palette index to draw with.
		void DrawCellPixel(BITMAP* targetBitmap, int logicalX, int logicalY, int colorIndex) const;

		/// Samples the pressure field at a grid cell with bilinear interpolation.
		/// @param gridX Cell X coordinate.
		/// @param gridY Cell Y coordinate.
		/// @return The pressure velocity at that cell, in cells per step.
		Vector SamplePressure(int gridX, int gridY) const;

		/// Tries to move a cell along the pressure field.
		/// @param index Cell index.
		/// @return Whether the cell moved.
		bool TryPressureMove(std::uint32_t index);

		/// Gets a pseudo random unsigned integer. Cheap xorshift, no allocation.
		/// @return A pseudo random unsigned integer.
		std::uint32_t RandomUInt();

		/// Gets a pseudo random float between 0 and 1.
		/// @return A pseudo random float between 0 and 1.
		float RandomFloat() { return static_cast<float>(RandomUInt() & 0xFFFFFF) / static_cast<float>(0x1000000); }

		// Grid geometry.
		int m_Width = 0; //!< Grid width, in cells.
		int m_Height = 0; //!< Grid height, in cells.
		Vector m_Origin; //!< World position of cell (0, 0).
		bool m_GridInitialized = false; //!< Whether the grid was set up at least once.
		Vector m_ViewTopLeft; //!< World position of the view's upper left corner.
		int m_ViewWidth = 0; //!< Width of the view, in pixels.
		int m_ViewHeight = 0; //!< Height of the view, in pixels.
		float m_ViewZoom = 1.0F; //!< Camera zoom of the view, for drawing cells at the zoomed scale.
		bool m_ViewSet = false; //!< Whether a view has been set yet.
		bool m_ColorsInitialized = false; //!< Whether the palette indices for drawing were set up yet.

		// Simulation storage.
		std::vector<Cell> m_Cells; //!< The cells.
		std::vector<std::uint8_t> m_SolidMask; //!< Per cell terrain solidity cache: 0 unknown, 1 free, 2 solid.
		std::vector<std::uint32_t> m_ActiveCells; //!< Cells queued for the next frame.
		std::vector<std::uint32_t> m_ProcessingCells; //!< Cells being simulated this frame.
		std::vector<std::uint32_t> m_SortedCells; //!< Cells sorted by row for bottom-up processing.
		std::vector<std::uint32_t> m_RowCounts; //!< Row histogram for the counting sort.
		std::vector<std::uint32_t> m_RowCursors; //!< Row cursors for the counting sort.
		std::vector<std::uint32_t> m_ActiveStamp; //!< Per cell stamp to queue a cell only once per frame.
		std::vector<std::uint32_t> m_MovedStamp; //!< Per cell stamp to avoid moving a cell twice per frame.
		std::uint32_t m_ActiveGeneration = 1; //!< Generation counter for the active list.
		std::uint32_t m_MoveGeneration = 1; //!< Generation counter for moved cells.
		std::uint32_t m_RandomState = 0x2545F491; //!< State of the xorshift random generator.
		std::size_t m_LiveCellCount = 0; //!< Number of non-empty cells.
		bool m_Enabled = true; //!< Whether the simulation is enabled.

		// Pressure field, at a fraction of the grid resolution. Blast waves and wind push the elements around.
		static constexpr int c_PressureCellSize = 4; //!< Grid cells per pressure cell.
		int m_PressureWidth = 0; //!< Pressure grid width.
		int m_PressureHeight = 0; //!< Pressure grid height.
		std::vector<float> m_PressureX; //!< Horizontal pressure velocity, in cells per step.
		std::vector<float> m_PressureY; //!< Vertical pressure velocity, in cells per step.
		std::vector<float> m_PressureScratchX; //!< Scratch buffer for the diffusion pass.
		std::vector<float> m_PressureScratchY; //!< Scratch buffer for the diffusion pass.

		// Heat field at the same coarse resolution as the pressure field. Fire feeds it, it diffuses
		// and cools, and it drives the buoyancy of smoke and fire.
		std::vector<float> m_Temperature; //!< Heat per coarse cell.
		std::vector<float> m_TemperatureScratch; //!< Scratch buffer for the diffusion pass.

		// Shockwave: an expanding front that only travels through air, blocked by terrain.
		std::vector<std::uint16_t> m_Shockwave; //!< Chamfer distance from the blast to each cell, 0 when untouched.
		std::vector<std::uint32_t> m_ShockwaveFront; //!< Cells of the current shockwave front.
		std::array<std::vector<std::uint32_t>, 2> m_ShockwaveTrail; //!< The last fronts, drawn as a fading trail behind the wave.
		bool m_ShockwaveInUse = false; //!< Whether the shockwave buffer has to be cleared once the front dies out.

		// Palette indices.
		std::uint8_t m_FireColorIndices[c_FireColors] = {}; //!< Palette entries from hot to cold fire.
		std::uint8_t m_SmokeColorIndices[c_SmokeColors] = {}; //!< Palette entries from light to dark smoke.
		std::uint8_t m_EmberColorIndex = 0; //!< Palette entry for embers.
		std::uint8_t m_ShockwaveColorIndices[4] = {}; //!< Palette entries for the shockwave, from strongest to weakest.
	};
} // namespace RTE

#define g_PyroMan RTE::PyroMan::Instance()
