#include "CameraMan.h"

#include "Activity.h"
#include "WindowMan.h"
#include "FrameMan.h"
#include "Scene.h"
#include "SceneMan.h"
#include "SLTerrain.h"

using namespace RTE;

CameraMan::CameraMan() {
	Clear();
}

CameraMan::~CameraMan() {
	Destroy();
}

void CameraMan::Clear() {
	m_ScreenShakeStrength = 1.0F;
	m_ScreenShakeDecay = 50.0F;
	m_MaxScreenShakeTime = 1.0F;
	m_DefaultShakePerUnitOfGibEnergy = 0.001F;
	m_DefaultShakePerUnitOfRecoilEnergy = 0.5F;
	m_DefaultShakeFromRecoilMaximum = 0.0F;

	for (Screen& screen: m_Screens) {
		screen.Offset.Reset();
		screen.DeltaOffset.Reset();
		screen.ScrollTarget.Reset();
		screen.ScreenTeam = Activity::NoTeam;
		screen.ScrollSpeed = 0.1F;
		screen.ScrollTimer.Reset();
		screen.ScreenOcclusion.Reset();
		screen.TargetXWrapped = false;
		screen.TargetYWrapped = false;
		screen.SeamCrossCount[Axes::X] = 0;
		screen.SeamCrossCount[Axes::Y] = 0;
		screen.ScreenShakeMagnitude = 0.0F;
		screen.Zoom = 1.0F;
		screen.TargetZoom = 1.0F;
		screen.ZoomAnchorScreen.Reset();
		screen.ZoomAnchorSet = false;
	}
}

void CameraMan::SetOffset(const Vector& offset, int screenId) {
	m_Screens[screenId].Offset = offset.GetFloored();
	CheckOffset(screenId);
}

Vector CameraMan::GetUnwrappedOffset(int screenId) const {
	const Screen& screen = m_Screens[screenId];
	const SLTerrain* terrain = g_SceneMan.GetScene()->GetTerrain();
	return Vector(screen.Offset.GetX() + static_cast<float>(terrain->GetBitmap()->w * screen.SeamCrossCount[Axes::X]), screen.Offset.GetY() + static_cast<float>(terrain->GetBitmap()->h * screen.SeamCrossCount[Axes::Y]));
}

void CameraMan::SetScroll(const Vector& center, int screenId) {
	Screen& screen = m_Screens[screenId];
	Vector frameSize = GetFrameSize(screenId);
	screen.Offset.SetXY(static_cast<float>(center.GetFloorIntX()) - frameSize.GetX() * 0.5F, static_cast<float>(center.GetFloorIntY()) - frameSize.GetY() * 0.5F);
	CheckOffset(screenId);
}

Vector CameraMan::GetScrollTarget(int screenId) const {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		// Would it be preferable to just set screenId to 0?
		return Vector();
	}
	return m_Screens[screenId].ScrollTarget;
}

void CameraMan::SetScrollTarget(const Vector& targetCenter, float speed, int screenId) {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		return;
	}

	Screen& screen = m_Screens[screenId];

	// See if it would make sense to automatically wrap.
	const SLTerrain* terrain = g_SceneMan.GetScene()->GetTerrain();
	float targetXWrapped = terrain->WrapsX() && (std::fabs(targetCenter.GetX() - screen.ScrollTarget.GetX()) > static_cast<float>(terrain->GetBitmap()->w / 2));
	float targetYWrapped = terrain->WrapsY() && (std::fabs(targetCenter.GetY() - screen.ScrollTarget.GetY()) > static_cast<float>(terrain->GetBitmap()->h / 2));

	screen.ScrollTarget.SetXY(targetCenter.GetX(), targetCenter.GetY());
	screen.ScrollSpeed = speed;

	// Don't override a set wrapping, it will be reset to false upon a drawn frame.
	screen.TargetXWrapped = screen.TargetXWrapped || targetXWrapped;
	screen.TargetYWrapped = screen.TargetYWrapped || targetYWrapped;
}

float CameraMan::TargetDistanceScalar(const Vector& point) const {
	if (!g_SceneMan.GetScene()) {
		return 0.0F;
	}

	const float sceneRadius = static_cast<float>(std::max(g_SceneMan.GetScene()->GetWidth(), g_SceneMan.GetScene()->GetHeight())) / 2.0F;
	float closestScalar = 1.0F;

	for (int screenId = 0; screenId < c_MaxScreenCount; ++screenId) {
		const Screen& screen = m_Screens[screenId];
		float screenZoom = screen.Zoom > 0.0F ? screen.Zoom : 1.0F;
		float screenRadius = static_cast<float>(std::max(g_FrameMan.GetPlayerFrameBufferWidth(screenId), g_FrameMan.GetPlayerFrameBufferHeight(screenId))) / screenZoom / 2.0F;

		// When the screen covers the whole scene there is no falloff.
		if (screenRadius >= sceneRadius) {
			continue;
		}
		float distance = g_SceneMan.ShortestDistance(point, screen.ScrollTarget).GetMagnitude();
		float scalar = 0.0F;

		// Check if we're off the screen and then fall off.
		if (distance > screenRadius) {
			// Get ratio of how close to the very opposite of the scene the point is.
			scalar = 0.5F + (0.5F * (distance - screenRadius) / (sceneRadius - screenRadius));
		} else {
			scalar = 0.0F;
		}

		if (scalar < closestScalar) {
			closestScalar = scalar;
		}
	}

	return closestScalar;
}

void CameraMan::CheckOffset(int screenId) {
	RTEAssert(g_SceneMan.GetScene(), "Trying to check offset before there is a scene or terrain!");

	const SLTerrain* terrain = g_SceneMan.GetScene()->GetTerrain();
	RTEAssert(terrain, "Trying to get terrain matter before there is a scene or terrain!");

	Screen& screen = m_Screens[screenId];

	if (!terrain->WrapsX() && screen.Offset.GetX() < 0) {
		screen.Offset.SetX(0.0F);
	}

	if (!terrain->WrapsY() && screen.Offset.GetY() < 0) {
		screen.Offset.SetY(0.0F);
	}

	Vector frameSize = GetFrameSize(screenId);
	int frameWidth = frameSize.GetFloorIntX();
	int frameHeight = frameSize.GetFloorIntY();

	if (!terrain->WrapsX() && screen.Offset.GetFloorIntX() >= terrain->GetBitmap()->w - frameWidth) {
		screen.Offset.SetX(static_cast<float>(terrain->GetBitmap()->w - frameWidth));
	}
	if (!terrain->WrapsY() && screen.Offset.GetFloorIntY() >= terrain->GetBitmap()->h - frameHeight) {
		screen.Offset.SetY(static_cast<float>(terrain->GetBitmap()->h - frameHeight));
	}
}

Vector CameraMan::GetFrameSize(int screenId) {
	int frameWidth = g_FrameMan.GetPlayerFrameBufferWidth(screenId);
	int frameHeight = g_FrameMan.GetPlayerFrameBufferHeight(screenId);

	float zoom = GetZoom(screenId);
	return Vector(static_cast<float>(frameWidth) / zoom, static_cast<float>(frameHeight) / zoom);
}

float CameraMan::ClampZoom(float zoom, int screenId) const {
	float minZoom = c_MinZoom;

	// Don't allow zooming out past showing the whole scene, in case the scene is bigger than the screen.
	// Scenes smaller than the screen fall back to the absolute minimum, their centering is handled when drawing.
	if (g_SceneMan.GetScene()) {
		int sceneWidth = g_SceneMan.GetSceneWidth();
		int sceneHeight = g_SceneMan.GetSceneHeight();
		if (sceneWidth > 0 && sceneHeight > 0) {
			float fitZoom = std::min(static_cast<float>(g_FrameMan.GetPlayerFrameBufferWidth(screenId)) / static_cast<float>(sceneWidth), static_cast<float>(g_FrameMan.GetPlayerFrameBufferHeight(screenId)) / static_cast<float>(sceneHeight));
			if (fitZoom > minZoom && fitZoom < 1.0F) {
				minZoom = fitZoom;
			}
		}
	}

	return std::clamp(zoom, minZoom, c_MaxZoom);
}

float CameraMan::GetZoom(int screenId) const {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		return 1.0F;
	}
	float zoom = m_Screens[screenId].Zoom;
	return zoom > 0.0F ? zoom : 1.0F;
}

float CameraMan::GetTargetZoom(int screenId) const {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		return 1.0F;
	}
	return m_Screens[screenId].TargetZoom;
}

void CameraMan::SetZoom(float zoom, int screenId) {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		return;
	}
	float clampedZoom = ClampZoom(zoom, screenId);
	m_Screens[screenId].Zoom = clampedZoom;
	m_Screens[screenId].TargetZoom = clampedZoom;
	m_Screens[screenId].ZoomAnchorSet = false;
}

void CameraMan::SetTargetZoom(float zoom, int screenId) {
	if (screenId < 0 || screenId >= c_MaxScreenCount) {
		return;
	}
	m_Screens[screenId].TargetZoom = ClampZoom(zoom, screenId);
	m_Screens[screenId].ZoomAnchorScreen = Vector(static_cast<float>(g_FrameMan.GetPlayerFrameBufferWidth(screenId)) * 0.5F, static_cast<float>(g_FrameMan.GetPlayerFrameBufferHeight(screenId)) * 0.5F);
	m_Screens[screenId].ZoomAnchorSet = true;
}

void CameraMan::AddZoomWheel(float wheelDelta, int screenId) {
	if (screenId < 0 || screenId >= c_MaxScreenCount || wheelDelta == 0.0F) {
		return;
	}
	AddZoomWheelAt(wheelDelta, Vector(static_cast<float>(g_FrameMan.GetPlayerFrameBufferWidth(screenId)) * 0.5F, static_cast<float>(g_FrameMan.GetPlayerFrameBufferHeight(screenId)) * 0.5F), screenId);
}

void CameraMan::AddZoomWheelAt(float wheelDelta, const Vector& anchorScreenPos, int screenId) {
	if (screenId < 0 || screenId >= c_MaxScreenCount || wheelDelta == 0.0F) {
		return;
	}
	Screen& screen = m_Screens[screenId];
	// Exponential per-notch factor so zooming feels uniform across the whole range, and high-resolution wheel deltas accumulate smoothly.
	const float newTargetZoom = ClampZoom(screen.TargetZoom * std::exp(wheelDelta * 0.16F), screenId);
	if (newTargetZoom != screen.TargetZoom) {
		screen.TargetZoom = newTargetZoom;
		// Remember where the zoom should be anchored; Update() keeps the world point under this position fixed while the zoom animates.
		screen.ZoomAnchorScreen = anchorScreenPos;
		screen.ZoomAnchorSet = true;
	}
}

void CameraMan::ResetZoom() {
	for (Screen& screen: m_Screens) {
		screen.Zoom = 1.0F;
		screen.TargetZoom = 1.0F;
		screen.ZoomAnchorScreen.Reset();
		screen.ZoomAnchorSet = false;
	}
}

Vector CameraMan::ApplyZoomToScreenPos(const Vector& logicalPos, const Vector& screenSize, int screenId) const {
	(void)screenSize;
	float zoom = GetZoom(screenId);
	if (zoom == 1.0F) {
		return logicalPos;
	}
	// The render projection scales from the top-left corner, so logical screen coordinates simply scale by the zoom.
	return logicalPos * zoom;
}

void CameraMan::ResetAllScreenShake() {
	for (int screenId = 0; screenId < g_FrameMan.GetScreenCount(); ++screenId) {
		Screen& screen = m_Screens[screenId];
		screen.ScreenShakeMagnitude = 0;
		screen.ScrollTimer.Reset();
	}
}

void CameraMan::AddScreenShake(float magnitude, const Vector& position) {
	for (int screenId = 0; screenId < g_FrameMan.GetScreenCount(); ++screenId) {
		Screen& screen = m_Screens[screenId];

		Vector frameSize = GetFrameSize(screenId);

		Box screenBox(screen.Offset, frameSize.GetX(), frameSize.GetY());
		std::list<Box> wrappedBoxes;
		g_SceneMan.WrapBox(screenBox, wrappedBoxes);

		float closestDistanceFromScreen = std::numeric_limits<float>::max();
		for (const Box& box: wrappedBoxes) {
			// Determine how far the position is from the box.
			Vector closestPointOnBox = box.GetWithinBox(position);
			Vector distanceFromBoxToPosition = closestPointOnBox - position;
			closestDistanceFromScreen = std::min(closestDistanceFromScreen, distanceFromBoxToPosition.GetMagnitude());
		}

		// Beyond this many screens distance, no shake will be applied.
		const float screenShakeFalloff = 0.3F;

		float screenDistance = std::max(frameSize.GetX(), frameSize.GetY()) * screenShakeFalloff;
		float screenShakeMultipler = std::max(1.0F - (closestDistanceFromScreen / screenDistance), 0.0F);
		screen.ScreenShakeMagnitude += magnitude * screenShakeMultipler;
	}
}

void CameraMan::Update(int screenId) {
	Screen& screen = m_Screens[screenId];
	Scene* currentScene = g_SceneMan.GetScene();
	if (!currentScene || !currentScene->GetTerrain() || !g_ActivityMan.GetActivity()) {
		return;
	}
	const SLTerrain* terrain = currentScene->GetTerrain();

	if (g_TimerMan.DrawnSimUpdate()) {
		// Adjust for wrapping if the scroll target jumped a seam this frame, as reported by whatever screen set it (the scroll target) this frame. This is to avoid big, scene-wide jumps in scrolling when traversing the seam.
		if (screen.TargetXWrapped) {
			if (terrain->WrapsX()) {
				int wrappingScrollDirection = (screen.ScrollTarget.GetFloorIntX() < (terrain->GetBitmap()->w / 2)) ? 1 : -1;
				screen.Offset.SetX(screen.Offset.GetX() - (static_cast<float>(terrain->GetBitmap()->w * wrappingScrollDirection)));
				screen.SeamCrossCount[Axes::X] += wrappingScrollDirection;
			}
			screen.TargetXWrapped = false;
		}

		if (screen.TargetYWrapped) {
			if (terrain->WrapsY()) {
				int wrappingScrollDirection = (screen.ScrollTarget.GetFloorIntY() < (terrain->GetBitmap()->h / 2)) ? 1 : -1;
				screen.Offset.SetY(screen.Offset.GetY() - (static_cast<float>(terrain->GetBitmap()->h * wrappingScrollDirection)));
				screen.SeamCrossCount[Axes::Y] += wrappingScrollDirection;
			}
			screen.TargetYWrapped = false;
		}
	}

	Vector oldOffset(screen.Offset);

	// Smoothly glide the zoom towards its target. Exponential and framerate independent, using the same elapsed-time basis as scrolling below.
	const float oldZoom = screen.Zoom;
	if (screen.Zoom != screen.TargetZoom) {
		const float zoomProgress = std::min(1.0F, 1.0F - std::exp(-14.0F * static_cast<float>(screen.ScrollTimer.GetElapsedRealTimeS())));
		screen.Zoom += (screen.TargetZoom - screen.Zoom) * zoomProgress;
		if (std::fabs(screen.TargetZoom - screen.Zoom) < 0.0005F) {
			screen.Zoom = screen.TargetZoom;
		}
	}
	const bool zoomChanged = screen.Zoom != oldZoom;

	// While the zoom animates, keep the world point under the zoom anchor (the mouse cursor) at the exact same screen position.
	// Without this the view visibly lags and appears to zoom in from a screen corner while the camera catches up.
	if (zoomChanged) {
		const Vector screenSize(static_cast<float>(g_FrameMan.GetPlayerFrameBufferWidth(screenId)), static_cast<float>(g_FrameMan.GetPlayerFrameBufferHeight(screenId)));
		Vector anchorScreen = screen.ZoomAnchorSet ? screen.ZoomAnchorScreen : screenSize * 0.5F;
		anchorScreen.SetXY(std::clamp(anchorScreen.GetX(), 0.0F, screenSize.GetX()), std::clamp(anchorScreen.GetY(), 0.0F, screenSize.GetY()));
		const Vector anchorWorld = oldOffset + anchorScreen / oldZoom;
		screen.Offset = anchorWorld - anchorScreen / screen.Zoom;
	}

	// The scroll target stays centered on the visible frame, whose world size shrinks when zoomed in and grows when zoomed out.
	Vector frameSize = GetFrameSize(screenId);
	Vector offsetTarget;
	offsetTarget.SetX(screen.ScrollTarget.GetX() - frameSize.GetX() * 0.5F);
	offsetTarget.SetY(screen.ScrollTarget.GetY() - frameSize.GetY() * 0.5F);
	// Take the occlusion of the screens into account so that the scroll target is still centered on the terrain-visible portion of the screen.
	// Occlusion is measured in screen pixels, so it has to be converted into world pixels at the current zoom.
	offsetTarget -= (screen.ScreenOcclusion / 2) / screen.Zoom;

	Vector newOffset = screen.Offset;
	if (!zoomChanged && offsetTarget.GetFloored() != screen.Offset.GetFloored()) {
		Vector scrollVec(offsetTarget - screen.Offset);
		float scrollProgress = std::min(1.0F, static_cast<float>(screen.ScrollSpeed * screen.ScrollTimer.GetElapsedRealTimeMS() * 0.05F));
		newOffset += scrollVec * scrollProgress;
	}

	if (g_ActivityMan.GetActivity()->GetActivityState() == Activity::ActivityState::Running) {
		// Don't let our screen shake beyond our max.
		screen.ScreenShakeMagnitude = std::min(screen.ScreenShakeMagnitude, m_ScreenShakeDecay * m_MaxScreenShakeTime);

		// Reduce screen shake over time.
		screen.ScreenShakeMagnitude -= m_ScreenShakeDecay * static_cast<float>(screen.ScrollTimer.GetElapsedRealTimeS());
		screen.ScreenShakeMagnitude = std::max(screen.ScreenShakeMagnitude, 0.0F);

		// Feedback was that the best screen-shake strength was between 25% and 40% of default.
		// As such, we want the default setting to reflect that, instead the default setting being 30%.
		// So just hard-coded multiply to make 100% in settings correspond to 30% here (much easier than rebalancing everything).
		const float screenShakeScale = 0.3F;

		Vector screenShakeOffset(1.0F, 0.0F);
		screenShakeOffset.RadRotate(g_DrawRandomGenerator.RandomNormalNum() * c_PI);
		screenShakeOffset *= screen.ScreenShakeMagnitude * m_ScreenShakeStrength * screenShakeScale;

		newOffset += screenShakeOffset;
	} else {
		screen.ScreenShakeMagnitude = 0;
	}

	SetOffset(newOffset, screenId);

	screen.DeltaOffset = screen.Offset - oldOffset;
	screen.ScrollTimer.Reset();
}
