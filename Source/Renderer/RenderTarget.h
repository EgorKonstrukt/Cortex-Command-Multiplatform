#pragma once
#include <unordered_map>
#include <string>
#include "Rectangles.h"
#include "GLHeader.h"
#include "raylib/raylib.h"
namespace RTE {
	class Shader;
	class RenderTarget {
	public:
		/// @brief RenderTarget constructor
		/// @param size Size of render target in pixels
		/// @param defaultViewport The default viewport to set up at Begin().
		/// @param bitDepth The color depth of this target, either 8 or 32 (default 32)
		/// @param colorTexture Optional color texture, if specified, bitDepth will be ignored.
		/// @param defaultFB0 Make this target for the window backbuffer.
		/// @param projectionSize Size of the coordinate space used for drawing into this target. When empty, it matches the pixel size of the target.
		///        Passing a smaller projection size lets the target hold a higher resolution image while all drawing keeps using the smaller logical coordinate space.
		/// @param needDepth Whether to allocate and attach a depth buffer. 2D-only targets can skip it; callers must disable depth testing for depthless targets.
		///        Begin(clear) clears only the color attachment for depthless targets (color-only FBOs are complete on GL and GLES).
		RenderTarget(const FloatRect& size, const FloatRect& defaultViewport, int bitDepth = 32, Texture2D colorTexture = {0, 0, 0, 0, -1}, bool defaultFB0 = false, const FloatRect& projectionSize = {}, bool needDepth = true);
		/// Destructor.
		virtual ~RenderTarget();

		/// Enables this RenderTarget for drawing and sets up projection matrix. Draws current batch, resets draw depth and model matrix.
		/// @param clear Whether to clear the target.
		void Begin(bool clear = true, float zoom = 1.0f);

		/// Disables this RenderTarget and flushes the active batch.
		void End();

		/// @brief Getter for the FBO
		/// @return The FBO.
		GLuint GetFramebuffer() { return m_FBO; }
		/// Getter for the color buffer
		const Texture2D& GetColorTexture() { return m_Texture; }
		/// Getter for the depth buffer.
		const Texture2D& GetDepthTexture() { return m_Depth; }

		/// Getter for the size of this target.
		const FloatRect& GetSize() { return m_Size; }

		/// Getter for the logical coordinate space size used when drawing into this target.
		/// @return The projection size of this target.
		const FloatRect& GetProjectionSize() { return m_ProjectionSize; }

	protected:
		FloatRect m_Viewport{};
		FloatRect m_Size{};
		FloatRect m_ProjectionSize{};
		GLuint m_FBO{0};

	private:
		Texture2D m_Texture{};
		Texture2D m_Depth{};
		bool m_ColorTextureOwned{true};
		bool m_HasDepth{false}; //!< Whether this target has an attached depth buffer.
	};
} // namespace RTE
