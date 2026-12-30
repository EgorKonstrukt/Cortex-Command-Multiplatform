#pragma once

#ifdef __ANDROID__

#include <SDL3/SDL.h>

#include <array>
#include <vector>

#include "Constants.h"
#include "Vector.h"

namespace RTE {

/// On-screen touch controls for Android.
/// - In menus and cursor-driven game modes it translates single touches into the normal mouse pointer/left button.
/// - During normal gameplay it draws a dual-stick + action button overlay and feeds analog move/aim and input elements into UInputMan.
class TouchControls {
public:
	enum class ButtonId {
		Pie = 0,
		Fire,
		AimFire,
		Jump,
		Prone,
		Reload,
		SwapNext,
		SwapPrev,
		Pickup,
		Drop,
		PrevActor,
		NextActor,
		Pause,
		Count
	};
	static constexpr int ButtonCount = static_cast<int>(ButtonId::Count);

	TouchControls();

	/// Releases all tracked touches and control state (used on level/mode changes).
	void Reset();

	/// Handles raw SDL finger events (routed from PollSDLEvents).
	void HandleFingerEvent(const SDL_Event& event);

	/// Updates derived control states. Called once per UInputMan::Update tick.
	void Update();

	/// Draws the overlay with ImGui (called right before ImGui::Render).
	void Draw() const;

	/// Whether touch input is currently emulating the mouse pointer for menus and cursor-driven GUIs.
	bool IsPointerMode() const { return m_PointerMode && !m_OverlayActive; }

	/// Queries a touch-driven input element state. Returns false for elements not owned by the touch layer.
	bool GetElementState(int element, int inputState, bool& outState) const;

	/// Returns the touch movement vector when the gameplay overlay is active.
	bool GetAnalogMove(RTE::Vector& outMove) const;

	/// Returns the touch aim vector while a right stick finger or pie-menu drag is active.
	bool GetAnalogAim(RTE::Vector& outAim) const;

private:
	enum class FingerRole { None, LeftStick, RightStick, Button, PieDrag };

	struct FingerInfo {
		SDL_FingerID id{0};
		float x{0};
		float y{0};
		FingerRole role{FingerRole::None};
		int button{0};
		float originX{0};
		float originY{0};
	};

	struct ButtonLayout {
		float x{0};
		float y{0};
		float radius{0};
		const char* label{""};
	};

	// Layout helpers
	void ComputeLayout(float windowWidth, float windowHeight);
	bool FindButtonAt(float x, float y, int& outButton) const;

	// Finger bookkeeping
	bool IsBlocked(SDL_FingerID id) const;
	void Unblock(SDL_FingerID id);
	void BlockActiveFingers();
	void ClearControlState();
	FingerInfo* FindFinger(SDL_FingerID id);
	const FingerInfo* FindFinger(SDL_FingerID id) const;
	void HandleGameplayDown(SDL_FingerID id, float x, float y);
	void HandleGameplayMotion(SDL_FingerID id, float x, float y);
	void HandleGameplayUp(SDL_FingerID id);
	bool AnyFingerOnButton(int buttonIndex) const;
	bool TryGetStickVector(float originX, float originY, float x, float y, float deadZone, RTE::Vector& outVector) const;

	// Pointer mouse synthesis
	void ApplyPointerMouse(float x, float y, bool held, bool heldChanged, float deltaX, float deltaY);

	// Derived state
	void UpdateMode();
	void UpdateGameplayElements();
	bool IsMeleeWeaponEquipped() const;
	bool IsEnemyOnTarget() const;

	// Drawing helpers
	void DrawButton(int buttonIndex, float pressedAlpha, bool toggled) const;
	void DrawStick(float baseX, float baseY, bool active, const RTE::Vector& deflection, float red, float green, float blue, const char* label) const;

	bool m_Initialized{false};
	bool m_PointerMode{true};
	bool m_OverlayActive{false};
	bool m_HasPreviousMode{false};

	// Cached window/layout
	float m_WindowWidth{0};
	float m_WindowHeight{0};
	float m_Unit{1.0f};
	float m_LayoutScale{1.0f};
	bool m_LayoutLeftHanded{false};
	std::array<ButtonLayout, ButtonCount> m_Buttons{};
	float m_LeftStickHomeX{0};
	float m_LeftStickHomeY{0};
	float m_RightStickHomeX{0};
	float m_RightStickHomeY{0};
	float m_StickRadius{120.0f};
	float m_StickBaseRadius{150.0f};
	float m_StickKnobRadius{62.0f};

	// Fingers
	std::vector<FingerInfo> m_Fingers;
	std::vector<SDL_FingerID> m_BlockedFingers;

	// Pointer emulation
	SDL_FingerID m_PointerFinger{0};
	bool m_PointerFingerActive{false};
	bool m_PointerRawDown{false};
	bool m_PointerPressPending{false};
	bool m_PointerAppliedHeld{false};
	bool m_PointerRelativeMode{false};
	bool m_PointerDragged{false};
	float m_PointerDownX{0};
	float m_PointerDownY{0};
	int m_PointerTapStage{0}; //!< Relative pointer tap click: 0 none, 1 press on next update, 2 release on the update after.
	float m_PointerX{0};
	float m_PointerY{0};
	float m_PointerLastAppliedX{0};
	float m_PointerLastAppliedY{0};
	bool m_PointerHasPosition{false};

	// Gameplay buttons
	std::array<bool, ButtonCount> m_ButtonCur{};
	std::array<bool, ButtonCount> m_ButtonPrev{};
	std::array<bool, ButtonCount> m_ButtonPressPending{};
	bool m_ProneToggle{false};

	// Sticks
	bool m_LeftStickActive{false};
	bool m_RightStickActive{false};
	bool m_AimFireVisible{false};
	bool m_PieDragging{false};
	RTE::Vector m_MoveVector{};
	RTE::Vector m_AimVector{};
	RTE::Vector m_PieDragVector{};

	// Element states for this and previous update tick
	std::array<bool, RTE::InputElements::INPUT_COUNT> m_ElementCur{};
	std::array<bool, RTE::InputElements::INPUT_COUNT> m_ElementPrev{};
};

} // namespace RTE

#endif
