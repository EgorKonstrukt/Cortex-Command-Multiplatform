#pragma once
#include <cstddef>
#include <vector>
#include "raylib/raylib.h"
#include "Box.h"
struct BITMAP;
namespace RTE {
	/// BigTexture for big BITMAPS
	struct BigTexture {
		/// Constructs a BigTexture from a bitmap, generating extra textures as needed.
		BigTexture(BITMAP* bitmap);

		/// Destructs this BigTexture.
		~BigTexture();

		/// Update a region of this BigTexture.
		/// @param region the region to update, must be inside the texture.
		/// @return Whether every intersecting tile of the region was uploaded successfully. On failure the dirty region must be retried.
		bool Update(const Box& region);

		/// @brief Draw this texture (or part of it) to the screen
		/// @param source The source rectangle inside this texture.
		/// @param dest The destination rectangle on the screen.
		void Draw(Rectangle source, Rectangle dest);
		std::vector<Texture2D> m_Textures{}; //!< The tiles of this BigTexture.
		std::vector<Box> m_Regions{}; //!< The offset regions of each tile.
		unsigned int m_ScratchBuffer{0}; //!< Single lazily-created pixel unpack buffer reused as a bounded staging buffer for all tile uploads.
		std::size_t m_ScratchBufferSize{0}; //!< Size in bytes of m_ScratchBuffer.
		BITMAP* m_Bitmap{nullptr}; //!< The memory BITMAP, not owned.
		int m_Width{0}; //!< The total width of this texture.
		int m_Height{0}; //!< The total height of this texture.
		bool m_Is8Bit{false}; //!< Whether the source bitmap is 8bpp grayscale (otherwise it is 32bpp RGBA). Single format decision made at construction.
		bool m_DepthSupported{false}; //!< Whether the source bitmap's color depth is supported (8bpp or 32bpp).
		static int s_MaxGLTextureSize; //!< The maximum allowed size for gpu textures, tiles will be generated at half this to save some space since GL may expand textures to power of 2 squares.
		static constexpr std::size_t c_ScratchBufferBytes = 1u << 20; //!< Preferred scratch buffer size (1 MiB). The scratch buffer grows beyond this only if a single upload row is larger than it.
	};
} // namespace RTE
