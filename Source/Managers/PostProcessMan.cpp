#include "PostProcessMan.h"

#include "CameraMan.h"
#include "WindowMan.h"
#include "FrameMan.h"
#include "Scene.h"
#include "ContentFile.h"
#include "Matrix.h"

#include "PresetMan.h"
#include "GLResourceMan.h"
#include "RenderTarget.h"

#include "GLCheck.h"
#include "GLHeader.h"
#include "glm/glm.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp"

#include "tracy/Tracy.hpp"
#include "tracy/TracyOpenGL.hpp"
#include "raylib/raylib.h"

#include <array>

using namespace RTE;

PostProcessMan::PostProcessMan() {
	Clear();
}

PostProcessMan::~PostProcessMan() {
	Destroy();
}

void PostProcessMan::Clear() {
	m_PostScreenEffects.clear();
	m_PostSceneEffects.clear();
	m_YellowGlow = nullptr;
	m_YellowGlowHash = 0;
	m_RedGlow = nullptr;
	m_RedGlowHash = 0;
	m_BlueGlow = nullptr;
	m_BlueGlowHash = 0;
	m_TempEffectBitmaps.clear();
	m_Palette8Texture = 0;
	m_PaletteCacheValid = false;
	m_PostProcessFramebuffer = 0;
	m_HasPostProcessOutput = false;
	m_VertexArray = 0;
	for (int i = 0; i < c_MaxScreenCount; ++i) {
		m_ScreenRelativeEffects[i].clear();
	}
}

int PostProcessMan::Initialize() {
	InitializeGLPointers();
	CreateGLBackBuffers();

	m_PostProcessShader = std::make_unique<Shader>(g_PresetMan.GetFullModulePath("Base.rte/Shaders/PostProcess.vert"), g_PresetMan.GetFullModulePath("Base.rte/Shaders/PostProcess.frag"));
	// TODO: Make more robust and load more glows!
	ContentFile glowFile("Base.rte/Effects/Glows/YellowTiny.png");
	m_YellowGlow = glowFile.GetAsBitmap();
	m_YellowGlowHash = glowFile.GetHash();
	glowFile.SetDataPath("Base.rte/Effects/Glows/RedTiny.png");
	m_RedGlow = glowFile.GetAsBitmap();
	m_RedGlowHash = glowFile.GetHash();
	glowFile.SetDataPath("Base.rte/Effects/Glows/BlueTiny.png");
	m_BlueGlow = glowFile.GetAsBitmap();
	m_BlueGlowHash = glowFile.GetHash();

	// Create temporary bitmaps to rotate post effects in.
	m_TempEffectBitmaps = {
	    {16, create_bitmap(16, 16)},
	    {32, create_bitmap(32, 32)},
	    {64, create_bitmap(64, 64)},
	    {128, create_bitmap(128, 128)},
	    {256, create_bitmap(256, 256)},
	    {512, create_bitmap(512, 512)}};

	return 0;
}

void PostProcessMan::InitializeGLPointers() {
	GL_CHECK(glGenTextures(1, &m_Palette8Texture));
	GL_CHECK(glGenVertexArrays(1, &m_VertexArray));
}

void PostProcessMan::DestroyGLPointers() {
	GL_CHECK(glDeleteTextures(1, &m_Palette8Texture));
	GL_CHECK(glDeleteVertexArrays(1, &m_VertexArray));
}

void PostProcessMan::CreateGLBackBuffers() {
	GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_Palette8Texture));
	GL_CHECK(glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, c_PaletteEntriesNumber, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE));
	GL_CHECK(glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE));
	m_PaletteCacheValid = false;
	UpdatePalette();

	m_ProjectionMatrix = std::make_unique<glm::mat4>(glm::ortho(0.0F, static_cast<float>(g_WindowMan.GetResX()), 0.0F, static_cast<float>(g_WindowMan.GetResY()), -1.0F, 1.0F));

	// Effect buffers are rendered at the full render resolution, while effect positions stay in logical screen space.
	const int renderX = std::max(g_WindowMan.GetResX(), g_WindowMan.GetRenderResX());
	const int renderY = std::max(g_WindowMan.GetResY(), g_WindowMan.GetRenderResY());
	const FloatRect logicalSize(0, 0, g_WindowMan.GetResX(), g_WindowMan.GetResY());

	// 2D-only target: no depth buffer; the copy and effects paths run with depth testing disabled.
	m_PostProcessFramebuffer = std::make_unique<RenderTarget>(FloatRect(0, 0, renderX, renderY), FloatRect(0, 0, renderX, renderY), 32, Texture2D{0, 0, 0, 0, -1}, false, logicalSize, false);
	// Recreating the buffer invalidates any cached output and any blur cached from its contents.
	m_HasPostProcessOutput = false;
	++m_OutputSerial;

	GL_CHECK(glActiveTexture(GL_TEXTURE0));
}

void PostProcessMan::UpdatePalette() {
	std::array<unsigned int, c_PaletteEntriesNumber> palette;
	for (int i = 0; i < c_PaletteEntriesNumber; ++i) {
		if (i == g_MaskColor) {
			palette[i] = 0;
			continue;
		}
		palette[i] = makeacol32(getr8(i), getg8(i), getb8(i), 255);
	}
	// Skip the GL bind/upload when the palette is unchanged since the last upload (palette fades and LoadPalette changes are detected automatically).
	if (m_PaletteCacheValid && palette == m_LastUploadedPalette) {
		return;
	}
	GL_CHECK(glBindTexture(GL_TEXTURE_2D, m_Palette8Texture));
	GL_CHECK(glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c_PaletteEntriesNumber, 1, GL_RGBA, GL_UNSIGNED_BYTE, palette.data()));
	m_LastUploadedPalette = palette;
	m_PaletteCacheValid = true;
}

void PostProcessMan::Destroy() {
	for (std::pair<int, BITMAP*> tempBitmapEntry: m_TempEffectBitmaps) {
		destroy_bitmap(tempBitmapEntry.second);
	}
	DestroyGLPointers();
	ClearScreenPostEffects();
	ClearScenePostEffects();
	Clear();
}

void PostProcessMan::AdjustEffectsPosToPlayerScreen(int playerScreen, BITMAP* targetBitmap, const Vector& targetBitmapOffset, std::list<PostEffect>& screenRelativeEffectsList, std::list<Box>& screenRelativeGlowBoxesList) {
	int screenOcclusionOffsetX = g_CameraMan.GetScreenOcclusion(playerScreen).GetFloorIntX();
	int screenOcclusionOffsetY = g_CameraMan.GetScreenOcclusion(playerScreen).GetFloorIntY();
	int occludedOffsetX = targetBitmap->w + screenOcclusionOffsetX;
	int occludedOffsetY = targetBitmap->h + screenOcclusionOffsetY;

	// Effect and glow positions are relative to the camera offset in world pixels. Convert them to zoomed screen pixels so they stay aligned with the world.
	float zoom = g_CameraMan.GetZoom(playerScreen);
	Vector screenSize(static_cast<float>(targetBitmap->w), static_cast<float>(targetBitmap->h));

	// Adjust for the player screen's position on the final buffer
	for (const PostEffect& postEffect: screenRelativeEffectsList) {
		Vector screenPos = g_CameraMan.ApplyZoomToScreenPos(postEffect.m_Pos, screenSize, playerScreen);
		// Make sure we won't be adding any effects to a part of the screen that is occluded by menus and such
		if (screenPos.GetFloorIntX() > screenOcclusionOffsetX && screenPos.GetFloorIntY() > screenOcclusionOffsetY && screenPos.GetFloorIntX() < occludedOffsetX && screenPos.GetFloorIntY() < occludedOffsetY) {
			m_PostScreenEffects.emplace_back(screenPos + targetBitmapOffset, postEffect.m_Bitmap, postEffect.m_BitmapHash, postEffect.m_Strength, postEffect.m_Angle);
		}
	}
	// Adjust glow areas for the player screen's position on the final buffer
	for (const Box& glowBox: screenRelativeGlowBoxesList) {
		m_PostScreenGlowBoxes.push_back(glowBox);
		// Adjust each added glow area for the player screen's position on the final buffer
		Box& adjustedGlowBox = m_PostScreenGlowBoxes.back();
		adjustedGlowBox.m_Corner = g_CameraMan.ApplyZoomToScreenPos(glowBox.m_Corner, screenSize, playerScreen) + targetBitmapOffset;
		adjustedGlowBox.m_Width *= zoom;
		adjustedGlowBox.m_Height *= zoom;
	}
}

void PostProcessMan::RegisterPostEffect(const Vector& effectPos, BITMAP* effect, size_t hash, int strength, float angle) {
	// These effects get applied when there's a drawn frame that followed one or more sim updates.
	// They are not only registered on drawn sim updates; flashes and stuff could be missed otherwise if they occur on undrawn sim updates.

	if (effect && g_TimerMan.SimUpdatesSinceDrawn() >= 0) {
		m_PostSceneEffects.push_back(PostEffect(effectPos, effect, hash, strength, angle));
	}
}

bool PostProcessMan::GetPostScreenEffectsWrapped(const Vector& boxPos, int boxWidth, int boxHeight, std::list<PostEffect>& effectsList, int team) {
	bool found = false;

	// Do the first unwrapped rect
	found = GetPostScreenEffects(boxPos, boxWidth, boxHeight, effectsList, team);

	int left = boxPos.GetFloorIntX();
	int top = boxPos.GetFloorIntY();
	int right = left + boxWidth;
	int bottom = top + boxHeight;

	if (g_SceneMan.SceneWrapsX()) {
		int sceneWidth = g_SceneMan.GetScene()->GetWidth();
		if (left < 0) {
			found = GetPostScreenEffects(left + sceneWidth, top, right + sceneWidth, bottom, effectsList, team) || found;
		}
		if (right >= sceneWidth) {
			found = GetPostScreenEffects(left - sceneWidth, top, right - sceneWidth, bottom, effectsList, team) || found;
		}
	}
	if (g_SceneMan.SceneWrapsY()) {
		int sceneHeight = g_SceneMan.GetScene()->GetHeight();
		if (top < 0) {
			found = GetPostScreenEffects(left, top + sceneHeight, right, bottom + sceneHeight, effectsList, team) || found;
		}
		if (bottom >= sceneHeight) {
			found = GetPostScreenEffects(left, top - sceneHeight, right, bottom - sceneHeight, effectsList, team) || found;
		}
	}
	return found;
}

BITMAP* PostProcessMan::GetTempEffectBitmap(BITMAP* bitmap) const {
	// Get the largest dimension of the bitmap and convert it to a multiple of 16, i.e. 16, 32, etc
	int bitmapSizeNeeded = static_cast<int>(std::ceil(static_cast<float>(std::max(bitmap->w, bitmap->h)) / 16.0F)) * 16;
	std::unordered_map<int, BITMAP*>::const_iterator correspondingBitmapSizeEntry = m_TempEffectBitmaps.find(bitmapSizeNeeded);

	// If we didn't find a match then the bitmap size is greater than 512 but that's the biggest we've got, so return it
	if (correspondingBitmapSizeEntry == m_TempEffectBitmaps.end()) {
		correspondingBitmapSizeEntry = m_TempEffectBitmaps.find(512);
	}

	return correspondingBitmapSizeEntry->second;
}

void PostProcessMan::RegisterGlowDotEffect(const Vector& effectPos, DotGlowColor color, int strength) {
	// These effects only apply only once per drawn sim update, and only on the first frame drawn after one or more sim updates
	if (color != NoDot && g_TimerMan.DrawnSimUpdate() && g_TimerMan.SimUpdatesSinceDrawn() >= 0) {
		RegisterPostEffect(effectPos, GetDotGlowEffect(color), GetDotGlowEffectHash(color), strength);
	}
}

bool PostProcessMan::GetGlowAreasWrapped(const Vector& boxPos, int boxWidth, int boxHeight, std::list<Box>& areaList) const {
	bool foundAny = false;
	Vector intRectPosRelativeToBox;

	// Account for wrapping in any registered glow IntRects, as well as on the box we're testing against
	std::list<IntRect> wrappedGlowRects;

	for (const IntRect& glowArea: m_GlowAreas) {
		g_SceneMan.WrapRect(glowArea, wrappedGlowRects);
	}
	std::list<IntRect> wrappedTestRects;
	g_SceneMan.WrapRect(IntRect(boxPos.GetFloorIntX(), boxPos.GetFloorIntY(), boxPos.GetFloorIntX() + boxWidth, boxPos.GetFloorIntY() + boxHeight), wrappedTestRects);

	// Check for intersections. If any are found, cut down the intersecting IntRect to the bounds of the IntRect we're testing against, then make and store a Box out of it
	for (IntRect& wrappedTestRect: wrappedTestRects) {
		for (const IntRect& wrappedGlowRect: wrappedGlowRects) {
			if (wrappedTestRect.Intersects(wrappedGlowRect)) {
				IntRect cutRect(wrappedGlowRect);
				cutRect.IntersectionCut(wrappedTestRect);
				intRectPosRelativeToBox = Vector(static_cast<float>(cutRect.m_Left) - boxPos.m_X, static_cast<float>(cutRect.m_Top) - boxPos.m_Y);
				areaList.push_back(Box(intRectPosRelativeToBox, static_cast<float>(cutRect.m_Right - cutRect.m_Left), static_cast<float>(cutRect.m_Bottom - cutRect.m_Top)));
				foundAny = true;
			}
		}
	}
	return foundAny;
}

bool PostProcessMan::GetPostScreenEffects(Vector boxPos, int boxWidth, int boxHeight, std::list<PostEffect>& effectsList, int team) {
	bool found = false;
	bool unseen = false;
	Vector postEffectPosRelativeToBox;

	if (g_SceneMan.GetScene()) {
		for (PostEffect& scenePostEffect: m_PostSceneEffects) {
			if (team != Activity::NoTeam) {
				unseen = g_SceneMan.IsUnseen(scenePostEffect.m_Pos.GetFloorIntX(), scenePostEffect.m_Pos.GetFloorIntY(), team);
			}

			if (WithinBox(scenePostEffect.m_Pos, boxPos, static_cast<float>(boxWidth), static_cast<float>(boxHeight)) && !unseen) {
				found = true;
				postEffectPosRelativeToBox = scenePostEffect.m_Pos - boxPos;
				effectsList.push_back(PostEffect(postEffectPosRelativeToBox, scenePostEffect.m_Bitmap, scenePostEffect.m_BitmapHash, scenePostEffect.m_Strength, scenePostEffect.m_Angle));
			}
		}
	}
	return found;
}

bool PostProcessMan::GetPostScreenEffects(int left, int top, int right, int bottom, std::list<PostEffect>& effectsList, int team) {
	bool found = false;
	bool unseen = false;
	Vector postEffectPosRelativeToBox;

	for (PostEffect& scenePostEffect: m_PostSceneEffects) {
		if (team != Activity::NoTeam) {
			unseen = g_SceneMan.IsUnseen(scenePostEffect.m_Pos.GetFloorIntX(), scenePostEffect.m_Pos.GetFloorIntY(), team);
		}

		if (WithinBox(scenePostEffect.m_Pos, static_cast<float>(left), static_cast<float>(top), static_cast<float>(right), static_cast<float>(bottom)) && !unseen) {
			found = true;
			postEffectPosRelativeToBox = Vector(scenePostEffect.m_Pos.m_X - static_cast<float>(left), scenePostEffect.m_Pos.m_Y - static_cast<float>(top));
			effectsList.push_back(PostEffect(postEffectPosRelativeToBox, scenePostEffect.m_Bitmap, scenePostEffect.m_BitmapHash, scenePostEffect.m_Strength, scenePostEffect.m_Angle));
		}
	}
	return found;
}

BITMAP* PostProcessMan::GetDotGlowEffect(DotGlowColor whichColor) const {
	switch (whichColor) {
		case NoDot:
			return nullptr;
		case YellowDot:
			return m_YellowGlow;
		case RedDot:
			return m_RedGlow;
		case BlueDot:
			return m_BlueGlow;
		default:
			RTEAbort("Undefined glow dot color value passed in. See DotGlowColor enumeration for defined values.");
			return nullptr;
	}
}

size_t PostProcessMan::GetDotGlowEffectHash(DotGlowColor whichColor) const {
	switch (whichColor) {
		case NoDot:
			return 0;
		case YellowDot:
			return m_YellowGlowHash;
		case RedDot:
			return m_RedGlowHash;
		case BlueDot:
			return m_BlueGlowHash;
		default:
			RTEAbort("Undefined glow dot color value passed in. See DotGlowColor enumeration for defined values.");
			return 0;
	}
}

void PostProcessMan::PostProcess() {
	ZoneScoped;
	TracyGpuZone("PostProcess");
	UpdatePalette();

	// Without registered effects the full-resolution copy below would just duplicate the FrameMan backbuffer, so skip it.
	// The palette update above always runs (its texture is also sampled by the background shader and PrimitiveMan).
	if (m_PostScreenEffects.empty() && m_PostScreenGlowBoxes.empty()) {
		m_PostScreenEffects.clear();
		m_PostScreenGlowBoxes.clear();
		m_HasPostProcessOutput = false;
		return;
	}

	// First copy the current 8bpp backbuffer to the 32bpp buffer; we'll add effects to it.
	// The full-screen copy below overwrites every pixel with blending and depth test disabled, so the target does not need clearing.
	m_PostProcessFramebuffer->Begin(false);
	rlDisableColorBlend();
	rlDisableDepthTest();
	const Texture2D& backBufferTexture = g_FrameMan.GetBackBuffer()->GetColorTexture();
	DrawTexturePro(backBufferTexture,
	               {0, 0, static_cast<float>(backBufferTexture.width), -static_cast<float>(backBufferTexture.height)},
	               {0, 0, static_cast<float>(g_WindowMan.GetResX()), static_cast<float>(g_WindowMan.GetResY())},
	               {0.0f, 0.0f}, 0.0f, {255, 255, 255, 255});
	// Draw the copy while blending is still off, otherwise anything drawn translucent comes out darker.
	rlDrawRenderBatchActive();

	// Set the screen blender mode for glows
	set_screen_blender(128, 128, 128, 128);
	rlEnableColorBlend();
	rlSetBlendFactorsSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_FUNC_ADD, GL_FUNC_ADD);
	rlSetBlendMode(RL_BLEND_CUSTOM_SEPARATE);
	m_PostProcessFramebuffer->End();
	m_PostProcessFramebuffer->Begin(false);

	m_PostProcessShader->Begin();

	DrawDotGlowEffects();
	DrawPostScreenEffects();

	// Clear the effects list for this frame
	m_PostScreenEffects.clear();
	m_PostProcessShader->End();
	m_PostProcessFramebuffer->End();

	// The post-process output buffer now holds this frame's result; bump the serial so dependent caches (glass blur) refresh.
	m_HasPostProcessOutput = true;
	++m_OutputSerial;
}

void PostProcessMan::DrawDotGlowEffects() {
	BITMAP* backBuffer = g_FrameMan.GetBackBuffer8();
	const int backBufferWidth = backBuffer->w;
	const int backBufferHeight = backBuffer->h;
	Texture2D yellowGlow = g_GLResourceMan.GetStaticTextureFromBitmap(m_YellowGlow);
	const int glowWidth = yellowGlow.width;
	const int glowHeight = yellowGlow.height;

	// Randomly sample the entire backbuffer, looking for pixels to put a glow on.
	for (const Box& glowBox: m_PostScreenGlowBoxes) {
		const int startX = glowBox.m_Corner.GetFloorIntX();
		const int startY = glowBox.m_Corner.GetFloorIntY();
		const int endX = startX + static_cast<int>(glowBox.m_Width);
		const int endY = startY + static_cast<int>(glowBox.m_Height);

		// Sanity check a little at least
		if (startX < 0 || startX >= backBufferWidth || startY < 0 || startY >= backBufferHeight ||
		    endX < 0 || endX >= backBufferWidth || endY < 0 || endY >= backBufferHeight) {
			continue;
		}

#ifdef DEBUG_BUILD
		// Draw a rectangle around the glow box so we see it's position and size
		rect(g_FrameMan.GetBackBuffer32(), startX, startY, endX, endY, g_RedColor);
#endif

		for (int y = startY; y < endY; ++y) {
			const unsigned char* scanline = backBuffer->line[y];
			for (int x = startX; x < endX; ++x) {
				const int testpixel = scanline[x];

				// YELLOW
				if ((testpixel == g_YellowGlowColor && g_DrawRandomGenerator.RandomNum() < 0.9F) || testpixel == 98 || (testpixel == 120 && g_DrawRandomGenerator.RandomNum() < 0.7F)) {
					DrawTexture(yellowGlow, x - glowWidth / 2, y - glowHeight / 2, {255, 255, 255, 255});
				}
				// TODO: Enable and add more colors once we actually have something that needs these.
				// RED
				/*
				if (testpixel == 13) {
				    draw_trans_sprite(m_BackBuffer32, m_RedGlow, x - 2, y - 2);
				}
				// BLUE
				if (testpixel == 166) {
				    draw_trans_sprite(g_FrameMan.GetBackBuffer32(), m_BlueGlow, x - 2, y - 2);
				}
				*/
			}
		}
	}
}

void PostProcessMan::DrawPostScreenEffects() {
	int effectPosX = 0;
	int effectPosY = 0;
	unsigned char effectStrength = 0;

	GL_CHECK(glActiveTexture(GL_TEXTURE0));
	GL_CHECK(glBindVertexArray(m_VertexArray));
	m_PostProcessShader->SetInt(m_PostProcessShader->GetTextureUniform(), 0);
	m_PostProcessShader->SetMatrix4f(m_PostProcessShader->GetProjectionUniform(), *m_ProjectionMatrix);
	m_PostProcessShader->SetVector4f(m_PostProcessShader->GetColorUniform(), glm::vec4(1.0f));

	for (const PostEffect& postEffect: m_PostScreenEffects) {
		if (postEffect.m_Bitmap) {
			effectStrength = postEffect.m_Strength;
			effectPosX = postEffect.m_Pos.GetFloorIntX();
			effectPosY = postEffect.m_Pos.GetFloorIntY();
			DrawTexturePro(
			    g_GLResourceMan.GetStaticTextureFromBitmap(postEffect.m_Bitmap),
			    Rectangle(0, 0, postEffect.m_Bitmap->w, postEffect.m_Bitmap->h),
			    Rectangle(effectPosX, effectPosY, postEffect.m_Bitmap->w, postEffect.m_Bitmap->h),
			    Vector2(postEffect.m_Bitmap->w / 2, postEffect.m_Bitmap->h / 2),
			    postEffect.m_Angle,
			    {.r = effectStrength, .g = effectStrength, .b = effectStrength, .a = 255});
		}
	}
}
