#include "TouchControls.h"

#ifdef __ANDROID__

#include "UInputMan.h"
#include "ActivityMan.h"
#include "GameActivity.h"
#include "MenuMan.h"
#include "WindowMan.h"
#include "SettingsMan.h"
#include "Actor.h"
#include "AHuman.h"
#include "ACrab.h"
#include "ACraft.h"
#include "ACDropShip.h"
#include "ACRocket.h"
#include "HeldDevice.h"
#include "HDFirearm.h"
#include "Magazine.h"
#include "ThrownDevice.h"
#include "MovableMan.h"
#include "SceneMan.h"
#include "GUI/imgui/imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>

using namespace RTE;

namespace {
	constexpr int kInputStateHeld = 0;
	constexpr int kInputStatePressed = 1;
	constexpr int kInputStateReleased = 2;
	constexpr float kPieDragRadius = 140.0F; // In layout units.
	constexpr float kAutoFireThreshold = 0.30F;

	inline float LengthSq(float x, float y) { return x * x + y * y; }

	inline ImU32 ColorU32(int r, int g, int b, int a) { return IM_COL32(r, g, b, a); }
}

TouchControls::TouchControls() {
	m_PointerFinger = 0;
	m_PointerFingerActive = false;
}

void TouchControls::Reset() {
	ClearControlState();
	m_Fingers.clear();
	m_ActiveTouches.clear();
	m_BlockedFingers.clear();
	m_PointerFinger = 0;
	m_PointerFingerActive = false;
	m_PointerRawDown = false;
	m_PointerPressPending = false;
	m_PointerHasPosition = false;
	m_PieDragging = false;
	m_PieAimActive = false;
	m_PieDragVector.Reset();
	m_Context = ControlContext::None;
	m_LastActor = nullptr;
	m_ShowReload = false;
	m_ShowPickup = false;
	m_ShowDrop = false;
	m_ShowSwap = false;
	m_StatusText.clear();
	m_Initialized = false;
	m_HasPreviousMode = false;
}

void TouchControls::ComputeLayout(float windowWidth, float windowHeight) {
	m_WindowWidth = windowWidth;
	m_WindowHeight = windowHeight;
	m_LayoutScale = g_SettingsMan.GetTouchControlsScale();
	m_LayoutLeftHanded = g_SettingsMan.TouchControlsLeftHanded();
	m_Unit = (windowHeight / 1200.0F) * m_LayoutScale;
	if (m_Unit <= 0.0F) {
		m_Unit = 1.0F;
	}
	const float w = windowWidth;
	const float h = windowHeight;
	const float u = m_Unit;

	m_StickRadius = 120.0F * u;
	m_StickBaseRadius = 150.0F * u;
	m_StickKnobRadius = 62.0F * u;

	const float moveHomeX = m_LayoutLeftHanded ? 0.87F : 0.13F;
	const float aimHomeX = m_LayoutLeftHanded ? 0.13F : 0.87F;
	m_LeftStickHomeX = moveHomeX * w;
	m_LeftStickHomeY = 0.70F * h;
	m_RightStickHomeX = aimHomeX * w;
	m_RightStickHomeY = 0.70F * h;

	auto setButton = [&](ButtonId id, float nx, float ny, float radius, const char* label) {
		ButtonLayout& button = m_Buttons[static_cast<int>(id)];
		const float xPosition = m_LayoutLeftHanded ? (1.0F - nx) : nx;
		button.x = xPosition * w;
		button.y = ny * h;
		button.radius = radius * u;
		button.label = label;
	};

	// Right-hand action cluster (right thumb reaches up from the aim stick).
	setButton(ButtonId::Pie, 0.82F, 0.37F, 64.0F, "PIE");
	setButton(ButtonId::Fire, 0.945F, 0.37F, 66.0F, "FIRE");
	// Second fire button appears on the opposite side of the aim stick while aiming, so the other thumb can shoot.
	setButton(ButtonId::AimFire, 0.26F, 0.82F, 60.0F, "FIRE");
	setButton(ButtonId::Jump, 0.945F, 0.54F, 58.0F, "JUMP");
	setButton(ButtonId::Reload, 0.84F, 0.52F, 48.0F, "RELOAD");
	setButton(ButtonId::SwapNext, 0.72F, 0.42F, 46.0F, "SWAP+");
	setButton(ButtonId::SwapPrev, 0.72F, 0.565F, 42.0F, "SWAP-");

	// Left-hand utility cluster.
	setButton(ButtonId::Prone, 0.06F, 0.40F, 46.0F, "PRONE");
	setButton(ButtonId::Pickup, 0.145F, 0.37F, 42.0F, "PICK");
	setButton(ButtonId::Drop, 0.225F, 0.37F, 42.0F, "DROP");
	setButton(ButtonId::PrevActor, 0.055F, 0.16F, 40.0F, "PREV");
	setButton(ButtonId::NextActor, 0.125F, 0.16F, 40.0F, "NEXT");

	// Craft / rocket flight controls. They share the stick home areas, which are unused by those actor types.
	setButton(ButtonId::CraftUp, 0.87F, 0.70F, 105.0F, "THRUST");
	setButton(ButtonId::CraftDown, 0.66F, 0.83F, 64.0F, "RETRO");
	setButton(ButtonId::CraftTurnLeft, 0.12F, 0.74F, 82.0F, "TURN L");
	setButton(ButtonId::CraftTurnRight, 0.32F, 0.74F, 82.0F, "TURN R");

	// Top-right corner.
	setButton(ButtonId::Pause, 0.965F, 0.085F, 42.0F, "II");
}

bool TouchControls::FindButtonAt(float x, float y, int& outButton) const {
	for (int i = 0; i < ButtonCount; ++i) {
		if (!IsButtonVisible(i)) {
			continue;
		}
		if (i == static_cast<int>(ButtonId::AimFire) && !m_AimFireVisible) {
			continue;
		}
		const ButtonLayout& button = m_Buttons[i];
		const float hitRadius = button.radius * 1.12F;
		if (LengthSq(x - button.x, y - button.y) <= hitRadius * hitRadius) {
			outButton = i;
			return true;
		}
	}
	return false;
}

bool TouchControls::IsBlocked(SDL_FingerID id) const {
	return std::find(m_BlockedFingers.begin(), m_BlockedFingers.end(), id) != m_BlockedFingers.end();
}

void TouchControls::Unblock(SDL_FingerID id) {
	m_BlockedFingers.erase(std::remove(m_BlockedFingers.begin(), m_BlockedFingers.end(), id), m_BlockedFingers.end());
}

void TouchControls::BlockActiveFingers() {
	auto block = [&](SDL_FingerID id) {
		if (!IsBlocked(id)) {
			m_BlockedFingers.push_back(id);
		}
	};
	for (const FingerInfo& finger: m_Fingers) {
		block(finger.id);
	}
	if (m_PointerFingerActive) {
		block(m_PointerFinger);
	}
	m_Fingers.clear();
	m_PointerFinger = 0;
	m_PointerFingerActive = false;
	m_PointerRawDown = false;
	m_PointerPressPending = false;
	m_PointerDragged = false;
	m_PointerTapStage = 0;
	m_PieDragging = false;
	m_PieAimActive = false;
	m_PieDragVector.Reset();
}

void TouchControls::ClearControlState() {
	m_ButtonPrev = m_ButtonCur;
	m_ButtonCur.fill(false);
	m_ButtonPressPending.fill(false);
	m_ProneToggle = false;
	m_LeftStickActive = false;
	m_RightStickActive = false;
	m_AimFireVisible = false;
	m_PieDragging = false;
	m_PieAimActive = false;
	m_PieDragVector.Reset();
	m_MoveVector.Reset();
	m_AimVector.Reset();
	m_ElementPrev = m_ElementCur;
	m_ElementCur.fill(false);
}

TouchControls::FingerInfo* TouchControls::FindFinger(SDL_FingerID id) {
	for (FingerInfo& finger: m_Fingers) {
		if (finger.id == id) {
			return &finger;
		}
	}
	return nullptr;
}

const TouchControls::FingerInfo* TouchControls::FindFinger(SDL_FingerID id) const {
	for (const FingerInfo& finger: m_Fingers) {
		if (finger.id == id) {
			return &finger;
		}
	}
	return nullptr;
}

bool TouchControls::AnyFingerOnButton(int buttonIndex) const {
	for (const FingerInfo& finger: m_Fingers) {
		if ((finger.role == FingerRole::Button || finger.role == FingerRole::PieDrag) && finger.button == buttonIndex) {
			return true;
		}
	}
	return false;
}

void TouchControls::HandleFingerEvent(const SDL_Event& event) {
	const float windowWidth = static_cast<float>(g_WindowMan.GetWindowResX());
	const float windowHeight = static_cast<float>(g_WindowMan.GetWindowResY());
	if (windowWidth <= 0.0F || windowHeight <= 0.0F) {
		return;
	}
	if (!m_Initialized || std::fabs(windowWidth - m_WindowWidth) > 0.5F || std::fabs(windowHeight - m_WindowHeight) > 0.5F ||
	    std::fabs(g_SettingsMan.GetTouchControlsScale() - m_LayoutScale) > 0.001F || g_SettingsMan.TouchControlsLeftHanded() != m_LayoutLeftHanded) {
		ComputeLayout(windowWidth, windowHeight);
		m_Initialized = true;
	}

	const SDL_TouchFingerEvent& fingerEvent = event.tfinger;
	const SDL_FingerID id = fingerEvent.fingerID;
	const float x = fingerEvent.x * windowWidth;
	const float y = fingerEvent.y * windowHeight;

	// Keep the raw active-touch list up to date for multi-touch consumers such as the scenario planet view.
	if (event.type == SDL_EVENT_FINGER_DOWN) {
		bool found = false;
		for (ActiveTouch& touch: m_ActiveTouches) {
			if (touch.id == id) {
				touch.x = x;
				touch.y = y;
				found = true;
				break;
			}
		}
		if (!found) {
			m_ActiveTouches.push_back(ActiveTouch{id, x, y});
		}
	} else if (event.type == SDL_EVENT_FINGER_MOTION) {
		for (ActiveTouch& touch: m_ActiveTouches) {
			if (touch.id == id) {
				touch.x = x;
				touch.y = y;
				break;
			}
		}
	} else if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
		for (auto it = m_ActiveTouches.begin(); it != m_ActiveTouches.end(); ++it) {
			if (it->id == id) {
				m_ActiveTouches.erase(it);
				break;
			}
		}
	}

	if (IsBlocked(id)) {
		if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
			Unblock(id);
		}
		return;
	}

	switch (event.type) {
		case SDL_EVENT_FINGER_DOWN: {
			if (m_PointerMode) {
				if (!m_PointerFingerActive) {
					m_PointerFinger = id;
					m_PointerFingerActive = true;
					m_PointerX = x;
					m_PointerY = y;
					m_PointerDownX = x;
					m_PointerDownY = y;
					m_PointerDragged = false;
					m_PointerTapStage = 0;
					if (m_PointerRelativeMode) {
						// Drag pans the relative cursor; a tap (no drag) synthesizes a click on release.
						m_PointerRawDown = false;
						m_PointerPressPending = false;
					} else {
						m_PointerRawDown = true;
						m_PointerPressPending = true;
					}
				}
			} else if (m_OverlayActive) {
				HandleGameplayDown(id, x, y);
			}
			break;
		}
		case SDL_EVENT_FINGER_MOTION: {
			if (m_PointerMode) {
				if (m_PointerFingerActive && id == m_PointerFinger) {
					m_PointerX = x;
					m_PointerY = y;
					if (m_PointerRelativeMode && !m_PointerDragged) {
						const float dragX = x - m_PointerDownX;
						const float dragY = y - m_PointerDownY;
						if (dragX * dragX + dragY * dragY > (22.0F * m_Unit) * (22.0F * m_Unit)) {
							m_PointerDragged = true;
						}
					}
				}
			} else if (m_OverlayActive) {
				HandleGameplayMotion(id, x, y);
			}
			break;
		}
		case SDL_EVENT_FINGER_UP:
		case SDL_EVENT_FINGER_CANCELED: {
			if (m_PointerMode) {
				if (m_PointerFingerActive && id == m_PointerFinger) {
					if (m_PointerRelativeMode) {
						if (!m_PointerDragged && event.type == SDL_EVENT_FINGER_UP) {
							m_PointerTapStage = 1;
						}
					} else {
						m_PointerRawDown = false;
					}
					m_PointerFinger = 0;
					m_PointerFingerActive = false;
				}
			} else if (m_OverlayActive) {
				HandleGameplayUp(id);
			}
			break;
		}
		default:
			break;
	}
}

void TouchControls::HandleGameplayDown(SDL_FingerID id, float x, float y) {
	int button = -1;
	if (FindButtonAt(x, y, button)) {
		FingerInfo finger;
		finger.id = id;
		finger.x = x;
		finger.y = y;
		finger.button = button;
		if (button == static_cast<int>(ButtonId::Pie)) {
			finger.role = FingerRole::PieDrag;
			finger.originX = m_Buttons[button].x;
			finger.originY = m_Buttons[button].y;
			m_PieDragging = true;
			m_PieDragVector.Reset();
		} else {
			finger.role = FingerRole::Button;
		}
		if (!AnyFingerOnButton(button)) {
			m_ButtonPressPending[button] = true;
		}
		m_Fingers.push_back(finger);
		return;
	}

	const bool onMoveSide = m_LayoutLeftHanded ? (x > m_WindowWidth * 0.54F) : (x < m_WindowWidth * 0.46F);
	const bool onAimSide = m_LayoutLeftHanded ? (x < m_WindowWidth * 0.46F) : (x > m_WindowWidth * 0.54F);
	if (ContextUsesMoveStick() && !m_LeftStickActive && onMoveSide && y > m_WindowHeight * 0.30F) {
		FingerInfo finger;
		finger.id = id;
		finger.x = x;
		finger.y = y;
		finger.role = FingerRole::LeftStick;
		finger.originX = x;
		finger.originY = y;
		m_LeftStickActive = true;
		m_Fingers.push_back(finger);
		return;
	}
	if (ContextUsesAimStick() && !m_RightStickActive && onAimSide && y > m_WindowHeight * 0.60F) {
		FingerInfo finger;
		finger.id = id;
		finger.x = x;
		finger.y = y;
		finger.role = FingerRole::RightStick;
		finger.originX = x;
		finger.originY = y;
		m_RightStickActive = true;
		m_Fingers.push_back(finger);
		return;
	}
}

void TouchControls::HandleGameplayMotion(SDL_FingerID id, float x, float y) {
	FingerInfo* finger = FindFinger(id);
	if (!finger) {
		return;
	}
	finger->x = x;
	finger->y = y;
	if (finger->role == FingerRole::PieDrag) {
		const float dx = x - finger->originX;
		const float dy = y - finger->originY;
		const float maxRadius = kPieDragRadius * m_Unit;
		const float magnitude = std::sqrt(LengthSq(dx, dy));
		if (magnitude > 0.001F && maxRadius > 0.001F) {
			const float clamped = std::clamp(magnitude / maxRadius, 0.0F, 1.0F);
			m_PieDragVector.SetXY(dx / magnitude * clamped, dy / magnitude * clamped);
		} else {
			m_PieDragVector.Reset();
		}
	}
}

void TouchControls::HandleGameplayUp(SDL_FingerID id) {
	for (auto it = m_Fingers.begin(); it != m_Fingers.end(); ++it) {
		if (it->id == id) {
			m_Fingers.erase(it);
			break;
		}
	}
	m_LeftStickActive = false;
	m_RightStickActive = false;
	m_PieDragging = false;
	// Keep m_PieDragVector so the release tick still selects the slice the player dragged toward.
	for (const FingerInfo& finger: m_Fingers) {
		if (finger.role == FingerRole::LeftStick) {
			m_LeftStickActive = true;
		} else if (finger.role == FingerRole::RightStick) {
			m_RightStickActive = true;
		} else if (finger.role == FingerRole::PieDrag) {
			m_PieDragging = true;
		}
	}
}

bool TouchControls::TryGetStickVector(float originX, float originY, float x, float y, float deadZone, Vector& outVector) const {
	const float dx = x - originX;
	const float dy = y - originY;
	const float magnitude = std::sqrt(LengthSq(dx, dy)) / std::max(0.001F, m_StickRadius);
	if (magnitude <= deadZone) {
		outVector.Reset();
		return false;
	}
	const float scaledMagnitude = std::min(1.0F, (magnitude - deadZone) / (1.0F - deadZone));
	outVector.SetXY(dx / (magnitude * m_StickRadius) * scaledMagnitude, dy / (magnitude * m_StickRadius) * scaledMagnitude);
	return true;
}

void TouchControls::ApplyPointerMouse(float x, float y, bool held, bool heldChanged, float deltaX, float deltaY) {
	UInputMan& input = g_UInputMan;
	auto applyToMouse = [&](auto& mouse) {
		mouse.position.SetXY(x, y);
		if (heldChanged) {
			mouse.change[MouseButtons::MOUSE_LEFT] = true;
			mouse.state[MouseButtons::MOUSE_LEFT] = held;
		}
		if (deltaX != 0.0F || deltaY != 0.0F) {
			mouse.relativeMotion.m_X += deltaX;
			mouse.relativeMotion.m_Y += deltaY;
		}
	};

	applyToMouse(input.m_MouseStates[0]);

	SDL_MouseID schemeMouse = 0;
	if (input.m_EnableMultiMouseKeyboard && input.m_ControlScheme[Players::PlayerOne].GetDevice() == InputDevice::DEVICE_MOUSE_KEYB) {
		schemeMouse = input.m_ControlScheme[Players::PlayerOne].GetDeviceID().mouseKeyboard.mouse;
	}
	if (schemeMouse != 0) {
		applyToMouse(input.m_MouseStates[schemeMouse]);
	}
}

void TouchControls::UpdateMode() {
	bool overlayActive = false;
	bool pointerMode = true;
	bool relativePointer = false;
	if (g_ActivityMan.IsInActivity() && !g_MenuMan.GetIsInMenuScreen()) {
		const GameActivity* gameActivity = dynamic_cast<const GameActivity*>(g_ActivityMan.GetActivity());
		if (!gameActivity) {
			pointerMode = true;
		} else {
			switch (gameActivity->GetTouchCursorMode(Players::PlayerOne)) {
				case GameActivity::TouchCursorMode::Overlay:
					overlayActive = true;
					pointerMode = false;
					break;
				case GameActivity::TouchCursorMode::RelativePointer:
					pointerMode = true;
					relativePointer = true;
					break;
				case GameActivity::TouchCursorMode::AbsolutePointer:
				default:
					pointerMode = true;
					break;
			}
		}
	}

	if (!m_HasPreviousMode || pointerMode != m_PointerMode || overlayActive != m_OverlayActive || relativePointer != m_PointerRelativeMode) {
		BlockActiveFingers();
		ClearControlState();
		m_PointerMode = pointerMode;
		m_OverlayActive = overlayActive;
		m_PointerRelativeMode = relativePointer;
		m_HasPreviousMode = true;
	}
}

void TouchControls::Update() {
	const float windowWidth = static_cast<float>(g_WindowMan.GetWindowResX());
	const float windowHeight = static_cast<float>(g_WindowMan.GetWindowResY());
	if (windowWidth <= 0.0F || windowHeight <= 0.0F) {
		return;
	}
	if (!m_Initialized || std::fabs(windowWidth - m_WindowWidth) > 0.5F || std::fabs(windowHeight - m_WindowHeight) > 0.5F ||
	    std::fabs(g_SettingsMan.GetTouchControlsScale() - m_LayoutScale) > 0.001F || g_SettingsMan.TouchControlsLeftHanded() != m_LayoutLeftHanded) {
		ComputeLayout(windowWidth, windowHeight);
		m_Initialized = true;
	}

	UpdateMode();

	if (m_PointerMode) {
		bool pointerHeld = false;
		if (m_PointerRelativeMode) {
			if (m_PointerTapStage == 1) {
				pointerHeld = true;
				m_PointerTapStage = 2;
			} else {
				pointerHeld = false;
				if (m_PointerTapStage == 2) {
					m_PointerTapStage = 0;
				}
			}
		} else if (m_PointerPressPending) {
			pointerHeld = true;
			m_PointerPressPending = false;
		} else {
			pointerHeld = m_PointerRawDown;
		}
		const bool heldChanged = pointerHeld != m_PointerAppliedHeld;
		float deltaX = 0.0F;
		float deltaY = 0.0F;
		if (m_PointerHasPosition) {
			deltaX = m_PointerX - m_PointerLastAppliedX;
			deltaY = m_PointerY - m_PointerLastAppliedY;
		}
		m_PointerLastAppliedX = m_PointerX;
		m_PointerLastAppliedY = m_PointerY;
		m_PointerHasPosition = true;
		ApplyPointerMouse(m_PointerX, m_PointerY, pointerHeld, heldChanged, deltaX, deltaY);
		m_PointerAppliedHeld = pointerHeld;

		// Release any gameplay elements that were still held when switching into cursor mode.
		m_ElementPrev = m_ElementCur;
		m_ElementCur.fill(false);
		return;
	}

	// Leaving pointer mode: make sure a synthesized click cannot remain stuck down.
	if (m_PointerAppliedHeld) {
		ApplyPointerMouse(m_PointerX, m_PointerY, false, true, 0.0F, 0.0F);
		m_PointerAppliedHeld = false;
	}
	m_PointerHasPosition = false;

	UpdateGameplayElements();
}

void TouchControls::UpdateContext() {
	Activity* activity = g_ActivityMan.GetActivity();
	const Actor* actor = activity ? activity->GetControlledActor(Players::PlayerOne) : nullptr;

	const bool actorChanged = (actor != m_LastActor);
	m_LastActor = actor;

	m_ShowReload = false;
	m_ShowPickup = false;
	m_ShowDrop = false;
	m_ShowSwap = false;
	m_StatusText.clear();
	m_Context = ControlContext::None;

	if (!actor || actor->IsDead() || actor->GetStatus() == Actor::INACTIVE) {
		if (actorChanged) {
			m_ProneToggle = false;
			m_PieDragging = false;
			m_PieAimActive = false;
			m_PieDragVector.Reset();
		}
		return;
	}

	auto appendWeaponStatus = [this](const HeldDevice* heldDevice) {
		if (!heldDevice) {
			return;
		}
		if (const HDFirearm* firearm = dynamic_cast<const HDFirearm*>(heldDevice)) {
			m_StatusText += " | ";
			m_StatusText += firearm->GetPresetName();
			if (const Magazine* magazine = firearm->GetMagazine()) {
				const int capacity = magazine->GetCapacity();
				if (capacity > 0) {
					char ammo[48];
					std::snprintf(ammo, sizeof(ammo), " %d/%d", std::max(0, magazine->GetRoundCount()), capacity);
					m_StatusText += ammo;
				} else {
					m_StatusText += " INF";
				}
			}
		} else {
			m_StatusText += " | ";
			m_StatusText += heldDevice->GetPresetName();
		}
	};

	if (const AHuman* human = dynamic_cast<const AHuman*>(actor)) {
		m_Context = ControlContext::Human;
		m_StatusText = "SOLDIER";

		const HeldDevice* equipped = human->GetEquippedItem();
		const HeldDevice* bgEquipped = human->GetEquippedBGItem();
		appendWeaponStatus(equipped ? equipped : bgEquipped);

		if (const HDFirearm* firearm = dynamic_cast<const HDFirearm*>(equipped)) {
			m_ShowReload = !firearm->IsFull();
		}
		m_ShowPickup = human->GetItemInReach() != nullptr;
		m_ShowDrop = equipped != nullptr || bgEquipped != nullptr;
		m_ShowSwap = human->GetInventorySize() > 0;
	} else if (const ACrab* crab = dynamic_cast<const ACrab*>(actor)) {
		const bool isTurret = crab->HasObjectInGroup("Turrets");
		m_Context = isTurret ? ControlContext::Turret : ControlContext::Mech;
		m_StatusText = isTurret ? "TURRET" : "MECH";
		m_ShowReload = !crab->FirearmsAreFull();
		m_ShowPickup = false;
		m_ShowDrop = false;
		m_ShowSwap = false;
		if (const HeldDevice* mounted = dynamic_cast<const HeldDevice*>(crab->GetEquippedItem())) {
			appendWeaponStatus(mounted);
		}
	} else if (dynamic_cast<const ACDropShip*>(actor)) {
		m_Context = ControlContext::DropShip;
		m_StatusText = "DROPSHIP";
	} else if (dynamic_cast<const ACRocket*>(actor)) {
		m_Context = ControlContext::Rocket;
		m_StatusText = "ROCKET";
	} else if (dynamic_cast<const ACraft*>(actor)) {
		m_Context = ControlContext::Craft;
		m_StatusText = "CRAFT";
	}

	if (m_Context != ControlContext::Human) {
		m_ProneToggle = false;
	}
	if (!ContextUsesPie()) {
		m_PieDragging = false;
		m_PieAimActive = false;
		m_PieDragVector.Reset();
	}
	if (actorChanged) {
		m_AimFireVisible = false;
	}
}

bool TouchControls::IsButtonVisible(int buttonIndex) const {
	switch (static_cast<ButtonId>(buttonIndex)) {
		case ButtonId::Pause:
		case ButtonId::PrevActor:
		case ButtonId::NextActor:
			return true;
		case ButtonId::Fire:
			return m_Context != ControlContext::None;
		case ButtonId::AimFire:
			return ContextUsesAimStick();
		case ButtonId::Jump:
		case ButtonId::Prone:
			return m_Context == ControlContext::Human;
		case ButtonId::Reload:
			return ContextUsesAimStick() && m_ShowReload;
		case ButtonId::SwapNext:
		case ButtonId::SwapPrev:
			return m_Context == ControlContext::Human && m_ShowSwap;
		case ButtonId::Pickup:
			return m_Context == ControlContext::Human && m_ShowPickup;
		case ButtonId::Drop:
			return m_Context == ControlContext::Human && m_ShowDrop;
		case ButtonId::Pie:
			return ContextUsesPie();
		case ButtonId::CraftTurnLeft:
		case ButtonId::CraftTurnRight:
			return m_Context == ControlContext::Rocket || m_Context == ControlContext::Craft;
		case ButtonId::CraftUp:
		case ButtonId::CraftDown:
			return ContextIsCraft();
		default:
			return false;
	}
}

const char* TouchControls::GetButtonLabel(int buttonIndex) const {
	switch (static_cast<ButtonId>(buttonIndex)) {
		case ButtonId::Fire:
			return ContextIsCraft() ? "HATCH" : "FIRE";
		case ButtonId::AimFire:
			return "FIRE";
		case ButtonId::Jump:
			return "JUMP";
		case ButtonId::Prone:
			return "PRONE";
		case ButtonId::Reload:
			return "RELOAD";
		case ButtonId::SwapNext:
			return "SWAP+";
		case ButtonId::SwapPrev:
			return "SWAP-";
		case ButtonId::Pickup:
			return "PICK";
		case ButtonId::Drop:
			return "DROP";
		case ButtonId::PrevActor:
			return "PREV";
		case ButtonId::NextActor:
			return "NEXT";
		case ButtonId::Pause:
			return "II";
		case ButtonId::Pie:
			return "PIE";
		case ButtonId::CraftTurnLeft:
			return "TURN L";
		case ButtonId::CraftTurnRight:
			return "TURN R";
		case ButtonId::CraftUp:
			return m_Context == ControlContext::Rocket ? "THRUST" : "LIFT";
		case ButtonId::CraftDown:
			return m_Context == ControlContext::Rocket ? "RETRO" : "DOWN";
		default:
			return "";
	}
}

void TouchControls::UpdateGameplayElements() {
	UpdateContext();

	// Button states with a one-tick press latch so a quick tap between two updates still produces a Pressed edge.
	for (int i = 0; i < ButtonCount; ++i) {
		const bool rawHeld = AnyFingerOnButton(i);
		bool current = rawHeld;
		if (m_ButtonPressPending[i]) {
			current = true;
			m_ButtonPressPending[i] = false;
		}
		m_ButtonPrev[i] = m_ButtonCur[i];
		m_ButtonCur[i] = current;
	}
	const int pieButtonIndex = static_cast<int>(ButtonId::Pie);
	const bool pieReleaseFrame = m_ButtonPrev[pieButtonIndex] && !m_ButtonCur[pieButtonIndex];
	const bool pieCursorActive = ContextUsesPie() && (m_ButtonCur[pieButtonIndex] || pieReleaseFrame);

	// Toggle / one-shot actions.
	if (m_Context == ControlContext::Human && m_ButtonCur[static_cast<int>(ButtonId::Prone)] && !m_ButtonPrev[static_cast<int>(ButtonId::Prone)]) {
		m_ProneToggle = !m_ProneToggle;
	}
	if (m_ButtonCur[static_cast<int>(ButtonId::Pause)] && !m_ButtonPrev[static_cast<int>(ButtonId::Pause)]) {
		if (g_ActivityMan.IsInActivity()) {
			g_ActivityMan.PauseActivity(true, false);
		}
	}

	const float deadZone = g_SettingsMan.GetTouchStickDeadzone();
	const float aimSensitivity = g_SettingsMan.GetTouchAimSensitivity();
	Vector move(0, 0);
	Vector rightStick(0, 0);
	for (const FingerInfo& finger: m_Fingers) {
		if (finger.role == FingerRole::LeftStick) {
			TryGetStickVector(finger.originX, finger.originY, finger.x, finger.y, deadZone, move);
		} else if (finger.role == FingerRole::RightStick) {
			TryGetStickVector(finger.originX, finger.originY, finger.x, finger.y, deadZone, rightStick);
		}
	}
	if (!ContextUsesMoveStick()) {
		move.Reset();
	}
	if (!ContextUsesAimStick()) {
		rightStick.Reset();
	}

	const float rawRightMagnitude = rightStick.GetMagnitude();
	m_AimFireVisible = ContextUsesAimStick() && ((m_RightStickActive && rawRightMagnitude > 0.05F) || AnyFingerOnButton(static_cast<int>(ButtonId::AimFire)));
	m_PieAimActive = pieCursorActive;
	Vector aim = pieCursorActive ? m_PieDragVector : rightStick;
	if (!pieCursorActive) {
		aim *= aimSensitivity;
		aim.CapMagnitude(1.0F);
	}
	if (!ContextUsesAimStick()) {
		aim.Reset();
	}
	m_MoveVector = move;
	m_AimVector = aim;

	m_ElementPrev = m_ElementCur;
	m_ElementCur.fill(false);

	auto setElement = [&](int element, bool value) {
		m_ElementCur[element] = value;
	};
	auto isButtonHeld = [&](ButtonId button) {
		return m_ButtonCur[static_cast<int>(button)];
	};

	const bool human = m_Context == ControlContext::Human;
	const bool mech = m_Context == ControlContext::Mech;
	const bool combat = ContextUsesAimStick();
	const bool craft = ContextIsCraft();
	const bool usesMove = ContextUsesMoveStick();

	const float moveX = move.GetX();
	const float moveY = move.GetY();

	const bool craftUpHeld = isButtonHeld(ButtonId::CraftUp);
	const bool craftDownHeld = isButtonHeld(ButtonId::CraftDown);
	const bool turnLeftHeld = isButtonHeld(ButtonId::CraftTurnLeft);
	const bool turnRightHeld = isButtonHeld(ButtonId::CraftTurnRight);

	setElement(InputElements::INPUT_L_LEFT, (usesMove && moveX < -0.25F) || (craft && turnLeftHeld));
	setElement(InputElements::INPUT_L_RIGHT, (usesMove && moveX > 0.25F) || (craft && turnRightHeld));
	setElement(InputElements::INPUT_L_UP, (usesMove && moveY < -0.45F) || (craft && craftUpHeld));
	setElement(InputElements::INPUT_L_DOWN, (usesMove && moveY > 0.45F) || (craft && craftDownHeld));
	setElement(InputElements::INPUT_MOVE_FAST, (human || mech) && std::fabs(moveX) > 0.85F);
	setElement(InputElements::INPUT_JUMP, human && (isButtonHeld(ButtonId::Jump) || moveY < -0.55F));
	setElement(InputElements::INPUT_CROUCH, human && moveY > 0.65F);
	setElement(InputElements::INPUT_PRONE, human && m_ProneToggle);
	setElement(InputElements::INPUT_PIEMENU_ANALOG, ContextUsesPie() && isButtonHeld(ButtonId::Pie));

	bool autoFire = false;
	if (combat && g_SettingsMan.TouchAutoFireEnabled() && m_RightStickActive && rawRightMagnitude > kAutoFireThreshold) {
		// Melee weapons swing automatically while aiming; firearms auto-fire only when an enemy is lined up on the crosshair.
		autoFire = IsMeleeWeaponEquipped() || IsEnemyOnTarget();
	}
	const bool fireButton = isButtonHeld(ButtonId::Fire);
	const bool aimFire = combat && isButtonHeld(ButtonId::AimFire);
	setElement(InputElements::INPUT_FIRE, combat ? (fireButton || aimFire || autoFire) : fireButton);

	setElement(InputElements::INPUT_WEAPON_RELOAD, combat && isButtonHeld(ButtonId::Reload));
	setElement(InputElements::INPUT_WEAPON_CHANGE_NEXT, human && isButtonHeld(ButtonId::SwapNext));
	setElement(InputElements::INPUT_WEAPON_CHANGE_PREV, human && isButtonHeld(ButtonId::SwapPrev));
	setElement(InputElements::INPUT_WEAPON_PICKUP, human && isButtonHeld(ButtonId::Pickup));
	setElement(InputElements::INPUT_WEAPON_DROP, human && isButtonHeld(ButtonId::Drop));
	setElement(InputElements::INPUT_NEXT, isButtonHeld(ButtonId::NextActor));
	setElement(InputElements::INPUT_PREV, isButtonHeld(ButtonId::PrevActor));
}

bool TouchControls::IsMeleeWeaponEquipped() const {
	Activity* activity = g_ActivityMan.GetActivity();
	if (!activity) {
		return false;
	}
	const Actor* actor = activity->GetControlledActor(Players::PlayerOne);
	if (!actor) {
		return false;
	}
	const HeldDevice* device = nullptr;
	if (const AHuman* human = dynamic_cast<const AHuman*>(actor)) {
		device = human->GetEquippedItem();
	} else if (const ACrab* crab = dynamic_cast<const ACrab*>(actor)) {
		device = dynamic_cast<const HeldDevice*>(crab->GetEquippedItem());
	}
	if (!device) {
		return false;
	}
	// Non-firearm, non-thrown held devices are melee weapons/tools (swords, clubs, shields, etc.).
	return dynamic_cast<const HDFirearm*>(device) == nullptr && dynamic_cast<const ThrownDevice*>(device) == nullptr;
}

bool TouchControls::IsEnemyOnTarget() const {
	Activity* activity = g_ActivityMan.GetActivity();
	if (!activity) {
		return false;
	}
	const Actor* actor = activity->GetControlledActor(Players::PlayerOne);
	if (!actor || actor->IsDead() || actor->GetStatus() == Actor::INACTIVE) {
		return false;
	}

	const Vector aimPos = actor->GetEyePos();
	Vector aimDirection(1.0F, 0.0F);
	aimDirection.RadRotate(actor->GetAimAngle(true));
	const int actorTeam = actor->GetTeam();
	constexpr float maxAimRange = 1100.0F;

	for (int team = Activity::TeamOne; team < Activity::MaxTeamCount; ++team) {
		if (team == actorTeam) {
			continue;
		}
		std::list<Actor*>* roster = g_MovableMan.GetTeamRoster(team);
		if (!roster) {
			continue;
		}
		for (Actor* enemy : *roster) {
			if (!enemy || enemy == actor || enemy->IsDead() || enemy->GetStatus() == Actor::INACTIVE || enemy->GetTeam() == actorTeam) {
				continue;
			}
			const Vector toEnemy = g_SceneMan.ShortestDistance(aimPos, enemy->GetPos(), false);
			const float along = toEnemy.GetX() * aimDirection.GetX() + toEnemy.GetY() * aimDirection.GetY();
			if (along <= 0.0F || along > maxAimRange) {
				continue;
			}
			const float perpendicular = std::fabs(toEnemy.GetX() * aimDirection.GetY() - toEnemy.GetY() * aimDirection.GetX());
			const float tolerance = std::max(10.0F, enemy->GetRadius() + 6.0F);
			if (perpendicular > tolerance) {
				continue;
			}
			// Verify nothing solid blocks the shot before the enemy.
			const MOID hitID = g_SceneMan.CastMORay(aimPos, toEnemy, actor->GetRootID(), Activity::NoTeam, 0, false, 2);
			if (hitID == g_NoMOID) {
				continue;
			}
			MovableObject* hitMO = g_MovableMan.GetMOFromID(hitID);
			MovableObject* hitRoot = hitMO ? hitMO->GetRootParent() : nullptr;
			if (hitRoot == enemy) {
				return true;
			}
		}
	}
	return false;
}

bool TouchControls::GetElementState(int element, int inputState, bool& outState) const {
	if (element < 0 || element >= InputElements::INPUT_COUNT) {
		return false;
	}
	switch (element) {
		case InputElements::INPUT_L_LEFT:
		case InputElements::INPUT_L_RIGHT:
		case InputElements::INPUT_L_UP:
		case InputElements::INPUT_L_DOWN:
		case InputElements::INPUT_MOVE_FAST:
		case InputElements::INPUT_JUMP:
		case InputElements::INPUT_CROUCH:
		case InputElements::INPUT_PRONE:
		case InputElements::INPUT_FIRE:
		case InputElements::INPUT_PIEMENU_ANALOG:
		case InputElements::INPUT_WEAPON_RELOAD:
		case InputElements::INPUT_WEAPON_CHANGE_NEXT:
		case InputElements::INPUT_WEAPON_CHANGE_PREV:
		case InputElements::INPUT_WEAPON_PICKUP:
		case InputElements::INPUT_WEAPON_DROP:
		case InputElements::INPUT_NEXT:
		case InputElements::INPUT_PREV:
			break;
		default:
			return false;
	}

	const bool current = m_ElementCur[element];
	const bool previous = m_ElementPrev[element];
	if (inputState == kInputStateHeld) {
		outState = current;
	} else if (inputState == kInputStatePressed) {
		outState = current && !previous;
	} else if (inputState == kInputStateReleased) {
		outState = !current && previous;
	} else {
		outState = false;
	}
	return true;
}

bool TouchControls::GetAnalogMove(Vector& outMove) const {
	if (m_PointerMode || !m_OverlayActive || !ContextUsesMoveStick()) {
		return false;
	}
	outMove = m_MoveVector;
	return true;
}

bool TouchControls::GetAnalogAim(Vector& outAim) const {
	if (m_PointerMode || !m_OverlayActive || !ContextUsesAimStick()) {
		return false;
	}
	if (!m_RightStickActive && !m_PieAimActive) {
		return false;
	}
	outAim = m_AimVector;
	return true;
}

void TouchControls::DrawButton(int buttonIndex, float pressedAlpha, bool toggled) const {
	const ButtonLayout& button = m_Buttons[buttonIndex];
	const bool pressed = m_ButtonCur[buttonIndex] || toggled;

	int r = 205;
	int g = 210;
	int b = 220;
	switch (static_cast<ButtonId>(buttonIndex)) {
		case ButtonId::Pie: r = 255; g = 165; b = 55; break;
		case ButtonId::Fire:
			if (ContextIsCraft()) {
				r = 255; g = 150; b = 80;
			} else {
				r = 255; g = 85; b = 85;
			}
			break;
		case ButtonId::AimFire: r = 255; g = 120; b = 80; break;
		case ButtonId::Jump: r = 95; g = 170; b = 255; break;
		case ButtonId::Prone: r = 175; g = 130; b = 255; break;
		case ButtonId::Reload: r = 120; g = 225; b = 200; break;
		case ButtonId::Pause: r = 255; g = 220; b = 110; break;
		case ButtonId::CraftUp: r = 95; g = 205; b = 255; break;
		case ButtonId::CraftDown: r = 255; g = 160; b = 95; break;
		case ButtonId::CraftTurnLeft:
		case ButtonId::CraftTurnRight: r = 255; g = 210; b = 110; break;
		default: break;
	}

	ImDrawList* drawList = ImGui::GetForegroundDrawList();
	const ImVec2 center(button.x, button.y);
	const float u = m_Unit || 1.0F;
	const float opacity = g_SettingsMan.GetTouchControlsOpacity();
	auto fade = [opacity](int alpha) { return static_cast<int>(std::lround(static_cast<float>(alpha) * opacity)); };

	// Dark tinted body keeps icons readable over bright terrain and sky.
	const int fillR = (r * 36 + 18 * 64) / 100;
	const int fillG = (g * 36 + 20 * 64) / 100;
	const int fillB = (b * 36 + 26 * 64) / 100;
	drawList->AddCircleFilled(center, button.radius, ColorU32(fillR, fillG, fillB, pressed ? fade(static_cast<int>(pressedAlpha * 240.0F)) : fade(185)), 48);
	drawList->AddCircle(center, button.radius, ColorU32(r, g, b, pressed ? fade(250) : fade(190)), 48, std::max(2.0F, 3.5F * u));
	drawList->AddCircle(center, button.radius + 2.2F * u, ColorU32(0, 0, 0, fade(120)), 48, std::max(1.5F, 2.0F * u));

	// Pie button shows its drag direction as a small knob sliding inside the circle.
	if (static_cast<ButtonId>(buttonIndex) == ButtonId::Pie && m_PieDragging) {
		const float knobRadius = button.radius * 0.34F;
		const ImVec2 knob(button.x + m_PieDragVector.GetX() * button.radius * 0.55F, button.y + m_PieDragVector.GetY() * button.radius * 0.55F);
		drawList->AddCircleFilled(knob, knobRadius, ColorU32(255, 245, 220, fade(235)), 32);
	}

	const char* label = GetButtonLabel(buttonIndex);
	if (label && label[0] != '\0') {
		ImFont* font = ImGui::GetFont();
		const float fontSize = (button.radius >= 90.0F ? 29.0F : 24.0F) * u;
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, label);
		const ImVec2 textPos(button.x - textSize.x * 0.5F, button.y - textSize.y * 0.5F);
		const ImVec2 shadowOffset(1.5F * u, 1.5F * u);
		drawList->AddText(font, fontSize, ImVec2(textPos.x + shadowOffset.x, textPos.y + shadowOffset.y), ColorU32(0, 0, 0, fade(230)), label);
		drawList->AddText(font, fontSize, textPos, ColorU32(255, 255, 255, pressed ? fade(255) : fade(240)), label);
	}
}

void TouchControls::DrawStick(float baseX, float baseY, bool active, const Vector& deflection, float red, float green, float blue, const char* label) const {
	ImDrawList* drawList = ImGui::GetForegroundDrawList();
	const float u = m_Unit || 1.0F;
	const float opacity = g_SettingsMan.GetTouchControlsOpacity();
	auto fade = [opacity](int alpha) { return static_cast<int>(std::lround(static_cast<float>(alpha) * opacity)); };
	const int ri = static_cast<int>(red);
	const int gi = static_cast<int>(green);
	const int bi = static_cast<int>(blue);

	// Dark translucent base + colored ring.
	drawList->AddCircleFilled(ImVec2(baseX, baseY), m_StickBaseRadius, ColorU32(12, 16, 24, fade(active ? 150 : 105)), 64);
	drawList->AddCircle(ImVec2(baseX, baseY), m_StickBaseRadius, ColorU32(ri, gi, bi, fade(active ? 240 : 175)), 64, std::max(2.5F, 4.0F * u));
	drawList->AddCircle(ImVec2(baseX, baseY), m_StickBaseRadius + 2.5F * u, ColorU32(0, 0, 0, fade(120)), 64, std::max(1.5F, 2.0F * u));

	// Small directional chevrons.
	const float arrowOffset = m_StickBaseRadius * 0.78F;
	const float arrowSize = 14.0F * u;
	const ImU32 arrowColor = ColorU32(255, 255, 255, fade(active ? 205 : 130));
	// Left
	drawList->AddTriangleFilled(ImVec2(baseX - arrowOffset - arrowSize, baseY), ImVec2(baseX - arrowOffset + arrowSize * 0.6F, baseY - arrowSize), ImVec2(baseX - arrowOffset + arrowSize * 0.6F, baseY + arrowSize), arrowColor);
	// Right
	drawList->AddTriangleFilled(ImVec2(baseX + arrowOffset + arrowSize, baseY), ImVec2(baseX + arrowOffset - arrowSize * 0.6F, baseY - arrowSize), ImVec2(baseX + arrowOffset - arrowSize * 0.6F, baseY + arrowSize), arrowColor);
	// Up
	drawList->AddTriangleFilled(ImVec2(baseX, baseY - arrowOffset - arrowSize), ImVec2(baseX - arrowSize, baseY - arrowOffset + arrowSize * 0.6F), ImVec2(baseX + arrowSize, baseY - arrowOffset + arrowSize * 0.6F), arrowColor);
	// Down
	drawList->AddTriangleFilled(ImVec2(baseX, baseY + arrowOffset + arrowSize), ImVec2(baseX - arrowSize, baseY + arrowOffset - arrowSize * 0.6F), ImVec2(baseX + arrowSize, baseY + arrowOffset - arrowSize * 0.6F), arrowColor);

	const float knobX = baseX + deflection.GetX() * m_StickRadius;
	const float knobY = baseY + deflection.GetY() * m_StickRadius;
	drawList->AddCircleFilled(ImVec2(knobX, knobY), m_StickKnobRadius + 2.0F * u, ColorU32(0, 0, 0, fade(130)), 48);
	drawList->AddCircleFilled(ImVec2(knobX, knobY), m_StickKnobRadius, ColorU32(ri, gi, bi, fade(active ? 235 : 190)), 48);
	drawList->AddCircle(ImVec2(knobX, knobY), m_StickKnobRadius, ColorU32(255, 255, 255, fade(active ? 245 : 200)), 48, std::max(2.0F, 3.0F * u));

	if (label) {
		ImFont* font = ImGui::GetFont();
		const float fontSize = 24.0F * u;
		const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, label);
		const ImVec2 textPos(baseX - textSize.x * 0.5F, baseY + m_StickBaseRadius + 8.0F * u);
		drawList->AddText(font, fontSize, ImVec2(textPos.x + 1.5F * u, textPos.y + 1.5F * u), ColorU32(0, 0, 0, fade(225)), label);
		drawList->AddText(font, fontSize, textPos, ColorU32(255, 255, 255, fade(active ? 245 : 215)), label);
	}
}

void TouchControls::Draw() const {
	if (!m_OverlayActive || m_PointerMode || !m_Initialized || ImGui::GetCurrentContext() == nullptr) {
		return;
	}

	// Active left stick base is drawn at the finger's touch-down origin; when idle it is hinted at its home position.
	float leftBaseX = m_LeftStickHomeX;
	float leftBaseY = m_LeftStickHomeY;
	for (const FingerInfo& finger: m_Fingers) {
		if (finger.role == FingerRole::LeftStick) {
			leftBaseX = finger.originX;
			leftBaseY = finger.originY;
			break;
		}
	}
	float rightBaseX = m_RightStickHomeX;
	float rightBaseY = m_RightStickHomeY;
	Vector rightDeflection(0, 0);
	for (const FingerInfo& finger: m_Fingers) {
		if (finger.role == FingerRole::RightStick) {
			rightBaseX = finger.originX;
			rightBaseY = finger.originY;
			const float dx = finger.x - finger.originX;
			const float dy = finger.y - finger.originY;
			const float magnitude = std::sqrt(LengthSq(dx, dy)) / std::max(0.001F, m_StickRadius);
			const float deadZone = g_SettingsMan.GetTouchStickDeadzone();
			if (magnitude > deadZone) {
				float scaled = std::min(1.0F, (magnitude - deadZone) / (1.0F - deadZone));
				scaled = std::min(1.0F, scaled * g_SettingsMan.GetTouchAimSensitivity());
				rightDeflection.SetXY(dx / (magnitude * m_StickRadius) * scaled, dy / (magnitude * m_StickRadius) * scaled);
			}
			break;
		}
	}

	if (ContextUsesMoveStick()) {
		const char* moveLabel = (m_Context == ControlContext::DropShip || m_Context == ControlContext::Craft) ? "FLY" : "MOVE";
		DrawStick(leftBaseX, leftBaseY, m_LeftStickActive, m_MoveVector, 90.0F, 190.0F, 255.0F, moveLabel);
	}
	if (ContextUsesAimStick()) {
		DrawStick(rightBaseX, rightBaseY, m_RightStickActive, rightDeflection, 140.0F, 235.0F, 125.0F, "AIM");
	}

	for (int i = 0; i < ButtonCount; ++i) {
		if (!IsButtonVisible(i)) {
			continue;
		}
		if (static_cast<ButtonId>(i) == ButtonId::AimFire && !m_AimFireVisible && !AnyFingerOnButton(i)) {
			continue;
		}
		const bool toggled = (static_cast<ButtonId>(i) == ButtonId::Prone) && m_ProneToggle;
		DrawButton(i, 0.80F, toggled);
	}

	DrawStatusPill();
}

void TouchControls::DrawStatusPill() const {
	if (m_StatusText.empty() || ImGui::GetCurrentContext() == nullptr) {
		return;
	}
	ImDrawList* drawList = ImGui::GetForegroundDrawList();
	const float u = m_Unit || 1.0F;
	const float opacity = g_SettingsMan.GetTouchControlsOpacity();
	auto fade = [opacity](int alpha) { return static_cast<int>(std::lround(static_cast<float>(alpha) * opacity)); };
	ImFont* font = ImGui::GetFont();
	const float fontSize = 23.0F * u;
	const ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0F, m_StatusText.c_str());
	const float padX = 18.0F * u;
	const float padY = 7.0F * u;
	const float centerX = m_WindowWidth * 0.5F;
	const float centerY = m_WindowHeight - 34.0F * u;
	const ImVec2 min(centerX - textSize.x * 0.5F - padX, centerY - textSize.y * 0.5F - padY);
	const ImVec2 max(centerX + textSize.x * 0.5F + padX, centerY + textSize.y * 0.5F + padY);
	drawList->AddRectFilled(min, max, ColorU32(10, 15, 25, fade(175)), (max.y - min.y) * 0.5F);
	drawList->AddRect(min, max, ColorU32(120, 145, 185, fade(150)), (max.y - min.y) * 0.5F, 0, std::max(1.5F, 2.0F * u));
	drawList->AddText(font, fontSize, ImVec2(centerX - textSize.x * 0.5F, centerY - textSize.y * 0.5F), ColorU32(238, 242, 249, fade(240)), m_StatusText.c_str());
}

#endif
