#include "BigTexture.h"
#include "GLHeader.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "Draw.h"
#include "tracy/Tracy.hpp"
#include "tracy/TracyOpenGL.hpp"

using namespace RTE;
int BigTexture::s_MaxGLTextureSize{0};

BigTexture::BigTexture(BITMAP* bitmap) {
	if (!s_MaxGLTextureSize) {
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &s_MaxGLTextureSize);
		s_MaxGLTextureSize /= 2;
	}
	m_Bitmap = bitmap;
	if (!bitmap) {
		return;
	}
	// Single color-depth decision used for both the texture format and all upload math. Only 8bpp grayscale and 32bpp RGBA are supported; Allegro 24bpp bitmaps use a packed layout that does not match an RGBA upload, so unsupported depths fail gracefully instead of uploading garbage.
	const int bitsPerPixel = bitmap_color_depth(bitmap);
	m_Is8Bit = bitsPerPixel == 8;
	m_DepthSupported = m_Is8Bit || bitsPerPixel == 32;
	m_Width = bitmap->w;
	m_Height = bitmap->h;
	if (!m_DepthSupported) {
		static bool s_loggedUnsupportedDepth = false;
		if (!s_loggedUnsupportedDepth) {
			s_loggedUnsupportedDepth = true;
			std::fprintf(stderr, "RTE Warning: BigTexture does not support %ibpp bitmaps (only 8bpp and 32bpp); texture uploads will be skipped.\n", bitsPerPixel);
		}
		return;
	}
	const PixelFormat format = m_Is8Bit ? PIXELFORMAT_UNCOMPRESSED_GRAYSCALE : PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;

	for (int y = 0; y < m_Height; y += s_MaxGLTextureSize) {
		for (int x = 0; x < m_Width; x += s_MaxGLTextureSize) {
			const int regionWidth = std::min(m_Width - x, s_MaxGLTextureSize);
			const int regionHeight = std::min(m_Height - y, s_MaxGLTextureSize);
			m_Regions.emplace_back(
			    Vector(static_cast<float>(x), static_cast<float>(y)),
			    regionWidth,
			    regionHeight);
			m_Textures.emplace_back(
			    rlLoadTexture(nullptr, regionWidth, regionHeight, format, 1),
			    regionWidth,
			    regionHeight,
			    1,
			    format);
		}
	}
}

BigTexture::~BigTexture() {
	for (Texture2D& texture: m_Textures) {
		glDeleteTextures(1, &texture.id);
	}
	if (m_ScratchBuffer != 0) {
		glDeleteBuffers(1, &m_ScratchBuffer);
		m_ScratchBuffer = 0;
	}
}

void BigTexture::Draw(Rectangle source, Rectangle dest) {
	ZoneScoped;
	TracyGpuZone("BigTexture::Draw");
	float scaleX = dest.width / source.width;
	float scaleY = dest.height / source.height;
	Box sourceBox(Vector(source.x, source.y), source.width, source.height);
	for (int i = 0; i < m_Regions.size(); ++i) {
		Box sourceIntersect = sourceBox.GetIntersection(m_Regions[i]);
		if (!sourceIntersect.IsEmpty()) {
#ifdef DEBUG_BUILD
			DrawRectangleLines(dest.x + sourceIntersect.m_Corner.m_X * scaleX,
			                   dest.y + sourceIntersect.m_Corner.m_Y * scaleY,
			                   sourceIntersect.m_Width * scaleX,
			                   sourceIntersect.m_Height * scaleY,
			                   {5, 0, 0, 255});
			DrawRectangleLines(
			    dest.x + sourceIntersect.m_Corner.m_X * scaleX + 10,
			    dest.y + sourceIntersect.m_Corner.m_Y * scaleY + 10,
			    sourceIntersect.m_Width * scaleX - 20,
			    sourceIntersect.m_Height * scaleY - 20,
			    {5, 0, 0, 255});
#endif
			DrawTexturePro(
			    m_Textures[i],
			    sourceIntersect,
			    {dest.x + sourceIntersect.m_Corner.m_X * scaleX,
			     dest.y + sourceIntersect.m_Corner.m_Y * scaleY,
			     sourceIntersect.m_Width * scaleX,
			     sourceIntersect.m_Height * scaleY},
			    {0.0f, 0.0f},
			    0.0f,
			    {255, 255, 255, 255});
		}
	}
}

bool BigTexture::Update(const Box& updateRegion) {
	ZoneScoped;
	TracyGpuZone("BigTexture Upload");
	if (!m_Bitmap || !m_DepthSupported) {
		return false;
	}
	const int bytesPerPixel = m_Is8Bit ? 1 : 4;
	const GLenum glFormat = m_Is8Bit ? GL_RED : GL_RGBA;

	// Clamp the requested upload region to the bitmap bounds before intersecting with the texture tiles.
	Box clampedRegion = updateRegion.GetIntersection(Box(Vector(0.0F, 0.0F), static_cast<float>(m_Width), static_cast<float>(m_Height)));
	if (clampedRegion.IsEmpty()) {
		return true;
	}

	GLint previousUnpackAlignment = 4;
	glGetIntegerv(GL_UNPACK_ALIGNMENT, &previousUnpackAlignment);
	// Rows are tightly packed in the staging buffer, so use 1-byte row alignment for the whole upload and restore the previous state at the end.
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

	bool allUploaded = true;
	for (int i = 0; i < static_cast<int>(m_Regions.size()) && allUploaded; ++i) {
		Box intersect = clampedRegion.GetIntersection(m_Regions[i]);
		if (intersect.IsEmpty()) {
			continue;
		}

		const int tileOriginX = m_Regions[i].m_Corner.GetFloorIntX();
		const int tileOriginY = m_Regions[i].m_Corner.GetFloorIntY();
		const int bitmapX = intersect.m_Corner.GetFloorIntX();
		const int bitmapY = intersect.m_Corner.GetFloorIntY();
		int localX = bitmapX - tileOriginX;
		int localY = bitmapY - tileOriginY;
		int regionWidth = static_cast<int>(std::ceil(intersect.m_Width));
		int regionHeight = static_cast<int>(std::ceil(intersect.m_Height));

		if (localX < 0 || localY < 0 || localX >= m_Textures[i].width || localY >= m_Textures[i].height) {
			continue;
		}
		regionWidth = std::min(regionWidth, m_Textures[i].width - localX);
		regionHeight = std::min(regionHeight, m_Textures[i].height - localY);
		if (regionWidth <= 0 || regionHeight <= 0 || bitmapX < 0 || bitmapY < 0 || bitmapX + regionWidth > m_Bitmap->w || bitmapY + regionHeight > m_Bitmap->h) {
			continue;
		}

		const size_t rowBytes = static_cast<size_t>(regionWidth) * static_cast<size_t>(bytesPerPixel);
		// Lazily create the single scratch PBO shared by all tiles of this BigTexture. It is bounded to c_ScratchBufferBytes (1 MiB) unless a single upload row is wider than that.
		const size_t requiredScratchBytes = std::max(c_ScratchBufferBytes, rowBytes);
		if (m_ScratchBuffer == 0 || m_ScratchBufferSize < requiredScratchBytes) {
			if (m_ScratchBuffer == 0) {
				glGenBuffers(1, &m_ScratchBuffer);
			}
			if (m_ScratchBuffer == 0) {
				allUploaded = false;
				break;
			}
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_ScratchBuffer);
			glBufferData(GL_PIXEL_UNPACK_BUFFER, static_cast<GLsizeiptr>(requiredScratchBytes), nullptr, GL_STREAM_DRAW);
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
			m_ScratchBufferSize = requiredScratchBytes;
		}

		const int rowsPerChunk = std::max(1, static_cast<int>(m_ScratchBufferSize / rowBytes));
		glBindTexture(GL_TEXTURE_2D, m_Textures[i].id);
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, m_ScratchBuffer);
		for (int rowOffset = 0; rowOffset < regionHeight && allUploaded; rowOffset += rowsPerChunk) {
			const int chunkRows = std::min(rowsPerChunk, regionHeight - rowOffset);
			const size_t chunkBytes = rowBytes * static_cast<size_t>(chunkRows);
			// Map from offset 0 with GL_MAP_INVALIDATE_BUFFER_BIT so each chunk orphans the scratch buffer and never blocks on in-flight GPU reads.
			unsigned char* pixels = static_cast<unsigned char*>(glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, static_cast<GLsizeiptr>(chunkBytes), GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
			if (!pixels) {
				allUploaded = false;
				break;
			}
			for (int y = 0; y < chunkRows; ++y) {
				std::memcpy(
				    pixels + static_cast<size_t>(y) * rowBytes,
				    m_Bitmap->line[bitmapY + rowOffset + y] + static_cast<size_t>(bitmapX) * static_cast<size_t>(bytesPerPixel),
				    rowBytes);
			}
			if (glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER) == GL_FALSE) {
				allUploaded = false;
				break;
			}
			glTexSubImage2D(
			    GL_TEXTURE_2D,
			    0,
			    localX,
			    localY + rowOffset,
			    regionWidth,
			    chunkRows,
			    glFormat,
			    GL_UNSIGNED_BYTE,
			    reinterpret_cast<void*>(static_cast<uintptr_t>(0)));
		}
		glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
		glBindTexture(GL_TEXTURE_2D, 0);
	}

	glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
	glPixelStorei(GL_UNPACK_ALIGNMENT, previousUnpackAlignment);
	return allUploaded;
}
