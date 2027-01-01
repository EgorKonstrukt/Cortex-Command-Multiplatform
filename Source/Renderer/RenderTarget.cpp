#include "RenderTarget.h"
#include "RTEError.h"
#include "GLHeader.h"
#include "GLCheck.h"
#include "raylib/rlgl.h"
#include "WindowMan.h"
#include "Constants.h"

#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"

using namespace RTE;

RenderTarget::RenderTarget(const FloatRect& size, const FloatRect& defaultViewport, int bitDepth, Texture2D colorTexture, bool defaultFB0, const FloatRect& projectionSize, bool needDepth) {
	m_Size = size;
	m_Viewport = defaultViewport;
	m_ProjectionSize = (projectionSize.w > 0.0F && projectionSize.h > 0.0F) ? projectionSize : size;
	if (!defaultFB0) {
		if (colorTexture.id != 0) {
			m_Texture = std::move(colorTexture);
			m_ColorTextureOwned = false;
		} else {
			m_Texture = {
			    .id = rlLoadTexture(nullptr, size.w, size.h, bitDepth == 8 ? PIXELFORMAT_UNCOMPRESSED_GRAYSCALE : PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, 1),
			    .width = static_cast<int>(size.w),
			    .height = static_cast<int>(size.h),
			    .mipmaps = 0,
			    .format = bitDepth == 8 ? PIXELFORMAT_UNCOMPRESSED_GRAYSCALE : PIXELFORMAT_UNCOMPRESSED_R8G8B8A8,
			};
		}
		// 2D-only targets skip the depth texture; a color-only FBO is complete on GL and GLES.
		m_HasDepth = needDepth;
		if (needDepth) {
			m_Depth = {
			    .id = rlLoadTextureDepth(size.w, size.h, false),
			    .width = static_cast<int>(size.w),
			    .height = static_cast<int>(size.h),
			    .mipmaps = 0,
			    .format = GL_DEPTH_COMPONENT,
			};
		}
		m_FBO = rlLoadFramebuffer();
		rlEnableFramebuffer(m_FBO);
		rlFramebufferAttach(m_FBO, m_Texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
		if (needDepth) {
			rlFramebufferAttach(m_FBO, m_Depth.id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
		}
		rlDisableFramebuffer();
	} else {
		m_ColorTextureOwned = false;
		m_HasDepth = false;
		m_Depth.id = 0;
		m_Texture.id = 0;
	}
}

RenderTarget::~RenderTarget() {
	if (m_FBO) {
		rlUnloadFramebuffer(m_FBO);
	}
	if (m_ColorTextureOwned) {
		rlUnloadTexture(m_Texture.id);
	}
	if (m_Depth.id != 0) {
		rlUnloadTexture(m_Depth.id);
	}
}

void RenderTarget::Begin(bool clear, float zoom) {
	rlDrawRenderBatchActive();
	rlResetDrawDepth();
	rlEnableFramebuffer(m_FBO);

	glViewport(m_Viewport.x, m_Viewport.y, m_Viewport.w, m_Viewport.h);

	rlSetFramebufferWidth(m_Size.w);
	rlSetFramebufferHeight(m_Size.h);

	rlMatrixMode(RL_PROJECTION);
	rlLoadIdentity();
	rlOrtho(0.0f, m_ProjectionSize.w, m_ProjectionSize.h, 0.0f, c_NearDepth, c_FarDepth);
	rlMatrixMode(RL_MODELVIEW);
	rlLoadIdentity();
	// Zoom from the top-left corner so the drawn coordinates [0, projection size / zoom] cover the whole target, matching the camera's visible frame.
	rlScalef(zoom, zoom, 1.0f);

	if (clear) {
		if (m_HasDepth) {
			rlClearScreenBuffers();
		} else {
			// Depthless targets only have a color attachment; avoid requesting a depth clear.
			GL_CHECK(glClear(GL_COLOR_BUFFER_BIT));
		}
	}
}

void RenderTarget::End() {
	rlDrawRenderBatchActive();

	rlDisableFramebuffer();
	glViewport(0, 0, g_WindowMan.GetResX(), g_WindowMan.GetResY());
	rlResetDrawDepth();
}
