#pragma once

#include "Constants.h"
#include "Vector.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace RTE {

	class StateHasher;

	/// A per-tick, integer-quantized snapshot of one player's simulation input.
	/// The logical wire size is exactly 48 bytes. All fields are serialized explicitly,
	/// field by field, in little-endian order; no packed structs are used.
	class PlayerInputFrame {

	public:
		/// State of an input element or mouse button within a frame.
		enum class InputElementState : uint8_t {
			Held = 0,
			Pressed = 1,
			Released = 2
		};

		/// Modifier key bits stored in the frame.
		enum ModifierBits : uint8_t {
			ModifierLCtrl = 1u << 0,
			ModifierRCtrl = 1u << 1,
			ModifierLAlt = 1u << 2,
			ModifierRAlt = 1u << 3,
			ModifierLShift = 1u << 4,
			ModifierRShift = 1u << 5
		};

		static constexpr int c_ElementCount = InputElements::INPUT_COUNT; //!< Number of simulation input elements, 34.
		static constexpr int c_MaskBitCount = 34; //!< Number of bits used by each element bitmask.
		static constexpr int c_MaskSerializedBytes = 5; //!< 34 bits fit in 5 bytes.
		static constexpr uint8_t c_MouseButtonMask = static_cast<uint8_t>((1u << MouseButtons::MAX_MOUSE_BUTTONS) - 1u); //!< Valid bits for mouse button held/pressed/released masks.
		static constexpr uint8_t c_ModifierMask = static_cast<uint8_t>(ModifierLCtrl | ModifierRCtrl | ModifierLAlt | ModifierRAlt | ModifierLShift | ModifierRShift); //!< Valid bits for the modifier key mask.
		static constexpr size_t c_SerializedSize = 48; //!< Logical encoded size in bytes, per player per tick.
		static constexpr uint64_t c_MaskMax = (uint64_t{1} << c_MaskBitCount) - 1; //!< Highest valid element bitmask value.
		static constexpr int16_t c_AnalogQuantScale = 32767; //!< Quantization scale for normalized analog values [-1, 1].
		static constexpr int16_t c_MouseDeltaQuantScale = 16; //!< Quantization scale for mouse movement (1/16 pixel).
		static constexpr int16_t c_WheelQuantScale = 16; //!< Quantization scale for mouse wheel movement (1/16 tick).
		static constexpr uint16_t c_DigitalAimSpeedQuantScale = 256; //!< Quantization scale for digital aim speed (1/256 multiplier).
		static constexpr int32_t c_AbsoluteMouseMax = 1000000; //!< Clamp for absolute mouse coordinates.
		static constexpr int32_t c_AbsoluteMouseMin = -1000000; //!< Clamp for absolute mouse coordinates.

		static_assert(c_ElementCount == 34, "PlayerInputFrame element bitmasks assume 34 input elements.");
		static_assert(c_SerializedSize == static_cast<size_t>(c_MaskSerializedBytes * 3 + 8 * 2 + 8 + 2 + 3 + 2 + 2), "PlayerInputFrame serialized size arithmetic must stay at 48 bytes.");

		/// Resets every field to zero/neutral.
		void Reset();

		/// Gets whether an input element is in the given state.
		/// @param element The input element index.
		/// @param state The state to query.
		/// @return Whether the element is in that state. Out-of-range elements return false.
		bool GetElementState(int element, InputElementState state) const;

		bool IsElementHeld(int element) const { return GetElementState(element, InputElementState::Held); }
		bool IsElementPressed(int element) const { return GetElementState(element, InputElementState::Pressed); }
		bool IsElementReleased(int element) const { return GetElementState(element, InputElementState::Released); }

		/// Sets the held bit for an input element.
		void SetElementHeld(int element, bool value);
		/// Sets the pressed bit for an input element.
		void SetElementPressed(int element, bool value);
		/// Sets the released bit for an input element.
		void SetElementReleased(int element, bool value);

		uint64_t GetHeldMask() const { return m_HeldMask; }
		uint64_t GetPressedMask() const { return m_PressedMask; }
		uint64_t GetReleasedMask() const { return m_ReleasedMask; }
		bool SetHeldMask(uint64_t mask);
		bool SetPressedMask(uint64_t mask);
		bool SetReleasedMask(uint64_t mask);

		/// Gets whether a mouse button is in the given state.
		/// @param button The mouse button index.
		/// @param state The state to query.
		/// @return Whether the button is in that state.
		bool GetMouseButtonState(int button, InputElementState state) const;
		bool IsMouseButtonHeld(int button) const { return GetMouseButtonState(button, InputElementState::Held); }
		bool IsMouseButtonPressed(int button) const { return GetMouseButtonState(button, InputElementState::Pressed); }
		bool IsMouseButtonReleased(int button) const { return GetMouseButtonState(button, InputElementState::Released); }

		/// Sets the mouse button held/pressed/released bitmasks. Rejects masks with bits outside c_MouseButtonMask.
		/// @return Whether all three masks were valid and stored.
		bool SetMouseButtonMasks(uint8_t held, uint8_t pressed, uint8_t released) {
			if (((held | pressed | released) & static_cast<uint8_t>(~c_MouseButtonMask)) != 0) {
				return false;
			}
			m_MouseButtonsHeld = held;
			m_MouseButtonsPressed = pressed;
			m_MouseButtonsReleased = released;
			return true;
		}
		uint8_t GetMouseButtonsHeldMask() const { return m_MouseButtonsHeld; }
		uint8_t GetMouseButtonsPressedMask() const { return m_MouseButtonsPressed; }
		uint8_t GetMouseButtonsReleasedMask() const { return m_MouseButtonsReleased; }

		/// Quantizes and sets the analog movement vector.
		void SetAnalogMove(float x, float y);
		/// Sets the already-quantized analog movement vector fields directly.
		void SetAnalogMoveRaw(int16_t x, int16_t y) {
			m_AnalogMoveX = x;
			m_AnalogMoveY = y;
		}
		/// Gets the dequantized analog movement vector.
		Vector GetAnalogMove() const;

		/// Quantizes and sets the analog aim vector.
		void SetAnalogAim(float x, float y);
		/// Sets the already-quantized analog aim vector fields directly.
		void SetAnalogAimRaw(int16_t x, int16_t y) {
			m_AnalogAimX = x;
			m_AnalogAimY = y;
		}
		/// Gets the dequantized analog aim vector.
		Vector GetAnalogAim() const;

		/// Quantizes and sets the analog cursor vector.
		void SetAnalogCursor(float x, float y);
		/// Sets the already-quantized analog cursor vector fields directly.
		void SetAnalogCursorRaw(int16_t x, int16_t y) {
			m_AnalogCursorX = x;
			m_AnalogCursorY = y;
		}
		/// Gets the dequantized analog cursor vector.
		Vector GetAnalogCursor() const;

		/// Quantizes and sets the relative mouse delta.
		void SetMouseDelta(float x, float y);
		/// Sets the already-quantized relative mouse delta fields directly.
		void SetMouseDeltaRaw(int16_t x, int16_t y) {
			m_MouseDeltaX = x;
			m_MouseDeltaY = y;
		}
		/// Gets the dequantized relative mouse delta.
		Vector GetMouseDelta() const;

		/// Sets the absolute mouse position in window coordinates.
		void SetAbsoluteMousePosition(float x, float y);
		/// Sets the absolute mouse position fields directly.
		void SetAbsoluteMousePositionRaw(int32_t x, int32_t y) {
			m_AbsoluteMouseX = x;
			m_AbsoluteMouseY = y;
		}
		/// Gets the absolute mouse position.
		Vector GetAbsoluteMousePosition() const;

		/// Quantizes and sets the precise mouse wheel movement.
		void SetMouseWheel(float wheel);
		/// Sets the already-quantized mouse wheel field directly.
		void SetMouseWheelRaw(int16_t wheel) { m_MouseWheel = wheel; }
		/// Gets the dequantized precise mouse wheel movement.
		float GetMouseWheel() const;

		/// Sets the modifier key bitmask. Rejects bits outside c_ModifierMask.
		/// @return Whether the mask was valid and stored.
		bool SetModifiers(uint8_t modifiers) {
			if ((modifiers & static_cast<uint8_t>(~c_ModifierMask)) != 0) {
				return false;
			}
			m_Modifiers = modifiers;
			return true;
		}
		uint8_t GetModifiers() const { return m_Modifiers; }
		bool HasModifier(uint8_t modifierBit) const { return (m_Modifiers & modifierBit) != 0; }

		/// Sets the device class (InputDevice value). Rejects values outside DEVICE_COUNT.
		/// @param deviceClass The input device class to store.
		/// @return Whether the device class was valid and stored.
		bool SetDeviceClass(uint8_t deviceClass) {
			if (deviceClass >= InputDevice::DEVICE_COUNT) {
				return false;
			}
			m_DeviceClass = deviceClass;
			return true;
		}
		uint8_t GetDeviceClass() const { return m_DeviceClass; }

		/// Quantizes and sets the digital aim speed multiplier.
		void SetDigitalAimSpeed(float speed);
		/// Sets the already-quantized digital aim speed field directly.
		void SetDigitalAimSpeedRaw(uint16_t speed) { m_DigitalAimSpeed = speed; }
		/// Gets the dequantized digital aim speed multiplier.
		float GetDigitalAimSpeed() const;

		/// Explicitly serializes this frame into c_SerializedSize little-endian bytes.
		/// @return The encoded frame bytes.
		std::vector<uint8_t> Serialize() const;

		/// Explicitly decodes a frame from c_SerializedSize little-endian bytes.
		/// Validates element masks, absolute mouse range, mouse button bitmasks (c_MouseButtonMask),
		/// modifier bits (c_ModifierMask), and device class.
		/// @param data Pointer to the encoded bytes.
		/// @param size Number of available bytes; must be at least c_SerializedSize.
		/// @return Whether decoding succeeded with valid bounds and masks.
		bool Deserialize(const uint8_t* data, size_t size);

		/// Hides the state of this frame in a StateHasher, field by field.
		/// @param hasher The hasher to add the fields to.
		void HashState(StateHasher& hasher) const;

		/// Equality comparison of all logical fields.
		bool operator==(const PlayerInputFrame& rhs) const;
		bool operator!=(const PlayerInputFrame& rhs) const { return !(*this == rhs); }

		static int16_t QuantizeAnalog(float value);
		static float DequantizeAnalog(int16_t value);
		static int16_t QuantizeMouseDelta(float value);
		static float DequantizeMouseDelta(int16_t value);
		static int16_t QuantizeWheel(float value);
		static float DequantizeWheel(int16_t value);
		static int32_t QuantizeAbsolute(float value);
		static uint16_t QuantizeDigitalAimSpeed(float speed);
		static float DequantizeDigitalAimSpeed(uint16_t speed);

	private:
		uint64_t m_HeldMask = 0; //!< Bitmask of held input elements.
		uint64_t m_PressedMask = 0; //!< Bitmask of input elements pressed this tick.
		uint64_t m_ReleasedMask = 0; //!< Bitmask of input elements released this tick.

		int16_t m_AnalogMoveX = 0; //!< Quantized analog move X.
		int16_t m_AnalogMoveY = 0; //!< Quantized analog move Y.
		int16_t m_AnalogAimX = 0; //!< Quantized analog aim X.
		int16_t m_AnalogAimY = 0; //!< Quantized analog aim Y.
		int16_t m_AnalogCursorX = 0; //!< Quantized analog cursor X.
		int16_t m_AnalogCursorY = 0; //!< Quantized analog cursor Y.
		int16_t m_MouseDeltaX = 0; //!< Quantized relative mouse X.
		int16_t m_MouseDeltaY = 0; //!< Quantized relative mouse Y.
		int32_t m_AbsoluteMouseX = 0; //!< Absolute mouse X in window coordinates.
		int32_t m_AbsoluteMouseY = 0; //!< Absolute mouse Y in window coordinates.
		int16_t m_MouseWheel = 0; //!< Quantized precise wheel movement.
		uint8_t m_MouseButtonsHeld = 0; //!< Mouse buttons held bitmask.
		uint8_t m_MouseButtonsPressed = 0; //!< Mouse buttons pressed bitmask.
		uint8_t m_MouseButtonsReleased = 0; //!< Mouse buttons released bitmask.
		uint8_t m_Modifiers = 0; //!< Modifier key bitmask.
		uint8_t m_DeviceClass = 0; //!< InputDevice class used for this frame.
		uint16_t m_DigitalAimSpeed = 0; //!< Quantized digital aim speed multiplier.
	};
} // namespace RTE
