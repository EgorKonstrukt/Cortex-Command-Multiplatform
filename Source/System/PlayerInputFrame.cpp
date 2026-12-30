#include "PlayerInputFrame.h"

#include "DeterminismChecker.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RTE;

namespace {
	void WriteU16LE(std::vector<uint8_t>& out, uint16_t value) {
		out.push_back(static_cast<uint8_t>(value & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
	}

	void WriteU32LE(std::vector<uint8_t>& out, uint32_t value) {
		out.push_back(static_cast<uint8_t>(value & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
	}

	void WriteMask40LE(std::vector<uint8_t>& out, uint64_t value) {
		for (int i = 0; i < 5; ++i) {
			out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFFu));
		}
	}

	bool ReadU8(const uint8_t* data, size_t size, size_t& offset, uint8_t& value) {
		if (offset + 1 > size) {
			return false;
		}
		value = data[offset++];
		return true;
	}

	bool ReadU16LE(const uint8_t* data, size_t size, size_t& offset, uint16_t& value) {
		if (offset + 2 > size) {
			return false;
		}
		value = static_cast<uint16_t>(data[offset]) | (static_cast<uint16_t>(data[offset + 1]) << 8);
		offset += 2;
		return true;
	}

	bool ReadU32LE(const uint8_t* data, size_t size, size_t& offset, uint32_t& value) {
		if (offset + 4 > size) {
			return false;
		}
		value = static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) | (static_cast<uint32_t>(data[offset + 2]) << 16) | (static_cast<uint32_t>(data[offset + 3]) << 24);
		offset += 4;
		return true;
	}

	bool ReadMask40LE(const uint8_t* data, size_t size, size_t& offset, uint64_t& value) {
		if (offset + 5 > size) {
			return false;
		}
		value = 0;
		for (int i = 0; i < 5; ++i) {
			value |= static_cast<uint64_t>(data[offset + i]) << (i * 8);
		}
		offset += 5;
		if (value > PlayerInputFrame::c_MaskMax) {
			return false;
		}
		return true;
	}
} // namespace

void PlayerInputFrame::Reset() {
	*this = PlayerInputFrame();
}

bool PlayerInputFrame::SetHeldMask(uint64_t mask) {
	if (mask > c_MaskMax) {
		return false;
	}
	m_HeldMask = mask;
	return true;
}

bool PlayerInputFrame::SetPressedMask(uint64_t mask) {
	if (mask > c_MaskMax) {
		return false;
	}
	m_PressedMask = mask;
	return true;
}

bool PlayerInputFrame::SetReleasedMask(uint64_t mask) {
	if (mask > c_MaskMax) {
		return false;
	}
	m_ReleasedMask = mask;
	return true;
}

bool PlayerInputFrame::GetElementState(int element, InputElementState state) const {
	if (element < 0 || element >= c_ElementCount) {
		return false;
	}
	const uint64_t bit = uint64_t{1} << element;
	switch (state) {
		case InputElementState::Held:
			return (m_HeldMask & bit) != 0;
		case InputElementState::Pressed:
			return (m_PressedMask & bit) != 0;
		case InputElementState::Released:
			return (m_ReleasedMask & bit) != 0;
		default:
			return false;
	}
}

void PlayerInputFrame::SetElementHeld(int element, bool value) {
	if (element < 0 || element >= c_ElementCount) {
		return;
	}
	if (value) {
		m_HeldMask |= uint64_t{1} << element;
	} else {
		m_HeldMask &= ~(uint64_t{1} << element);
	}
}

void PlayerInputFrame::SetElementPressed(int element, bool value) {
	if (element < 0 || element >= c_ElementCount) {
		return;
	}
	if (value) {
		m_PressedMask |= uint64_t{1} << element;
	} else {
		m_PressedMask &= ~(uint64_t{1} << element);
	}
}

void PlayerInputFrame::SetElementReleased(int element, bool value) {
	if (element < 0 || element >= c_ElementCount) {
		return;
	}
	if (value) {
		m_ReleasedMask |= uint64_t{1} << element;
	} else {
		m_ReleasedMask &= ~(uint64_t{1} << element);
	}
}

bool PlayerInputFrame::GetMouseButtonState(int button, InputElementState state) const {
	if (button < 0 || button >= MouseButtons::MAX_MOUSE_BUTTONS) {
		return false;
	}
	const uint8_t bit = static_cast<uint8_t>(1u << button);
	switch (state) {
		case InputElementState::Held:
			return (m_MouseButtonsHeld & bit) != 0;
		case InputElementState::Pressed:
			return (m_MouseButtonsPressed & bit) != 0;
		case InputElementState::Released:
			return (m_MouseButtonsReleased & bit) != 0;
		default:
			return false;
	}
}

int16_t PlayerInputFrame::QuantizeAnalog(float value) {
	const long rounded = std::lround(std::clamp(value, -1.0F, 1.0F) * static_cast<float>(c_AnalogQuantScale));
	return static_cast<int16_t>(std::clamp(rounded, static_cast<long>(std::numeric_limits<int16_t>::min()), static_cast<long>(std::numeric_limits<int16_t>::max())));
}

float PlayerInputFrame::DequantizeAnalog(int16_t value) {
	return static_cast<float>(value) / static_cast<float>(c_AnalogQuantScale);
}

int16_t PlayerInputFrame::QuantizeMouseDelta(float value) {
	const long rounded = std::lround(value * static_cast<float>(c_MouseDeltaQuantScale));
	return static_cast<int16_t>(std::clamp(rounded, static_cast<long>(std::numeric_limits<int16_t>::min()), static_cast<long>(std::numeric_limits<int16_t>::max())));
}

float PlayerInputFrame::DequantizeMouseDelta(int16_t value) {
	return static_cast<float>(value) / static_cast<float>(c_MouseDeltaQuantScale);
}

int16_t PlayerInputFrame::QuantizeWheel(float value) {
	const long rounded = std::lround(value * static_cast<float>(c_WheelQuantScale));
	return static_cast<int16_t>(std::clamp(rounded, static_cast<long>(std::numeric_limits<int16_t>::min()), static_cast<long>(std::numeric_limits<int16_t>::max())));
}

float PlayerInputFrame::DequantizeWheel(int16_t value) {
	return static_cast<float>(value) / static_cast<float>(c_WheelQuantScale);
}

int32_t PlayerInputFrame::QuantizeAbsolute(float value) {
	const long rounded = std::lround(value);
	return static_cast<int32_t>(std::clamp(rounded, static_cast<long>(c_AbsoluteMouseMin), static_cast<long>(c_AbsoluteMouseMax)));
}

uint16_t PlayerInputFrame::QuantizeDigitalAimSpeed(float speed) {
	const long rounded = std::lround(std::max(0.0F, speed) * static_cast<float>(c_DigitalAimSpeedQuantScale));
	return static_cast<uint16_t>(std::clamp(rounded, 0L, static_cast<long>(std::numeric_limits<uint16_t>::max())));
}

float PlayerInputFrame::DequantizeDigitalAimSpeed(uint16_t speed) {
	return static_cast<float>(speed) / static_cast<float>(c_DigitalAimSpeedQuantScale);
}

void PlayerInputFrame::SetAnalogMove(float x, float y) {
	m_AnalogMoveX = QuantizeAnalog(x);
	m_AnalogMoveY = QuantizeAnalog(y);
}

Vector PlayerInputFrame::GetAnalogMove() const {
	return Vector(DequantizeAnalog(m_AnalogMoveX), DequantizeAnalog(m_AnalogMoveY));
}

void PlayerInputFrame::SetAnalogAim(float x, float y) {
	m_AnalogAimX = QuantizeAnalog(x);
	m_AnalogAimY = QuantizeAnalog(y);
}

Vector PlayerInputFrame::GetAnalogAim() const {
	return Vector(DequantizeAnalog(m_AnalogAimX), DequantizeAnalog(m_AnalogAimY));
}

void PlayerInputFrame::SetAnalogCursor(float x, float y) {
	m_AnalogCursorX = QuantizeAnalog(x);
	m_AnalogCursorY = QuantizeAnalog(y);
}

Vector PlayerInputFrame::GetAnalogCursor() const {
	return Vector(DequantizeAnalog(m_AnalogCursorX), DequantizeAnalog(m_AnalogCursorY));
}

void PlayerInputFrame::SetMouseDelta(float x, float y) {
	m_MouseDeltaX = QuantizeMouseDelta(x);
	m_MouseDeltaY = QuantizeMouseDelta(y);
}

Vector PlayerInputFrame::GetMouseDelta() const {
	return Vector(DequantizeMouseDelta(m_MouseDeltaX), DequantizeMouseDelta(m_MouseDeltaY));
}

void PlayerInputFrame::SetAbsoluteMousePosition(float x, float y) {
	m_AbsoluteMouseX = QuantizeAbsolute(x);
	m_AbsoluteMouseY = QuantizeAbsolute(y);
}

Vector PlayerInputFrame::GetAbsoluteMousePosition() const {
	return Vector(static_cast<float>(m_AbsoluteMouseX), static_cast<float>(m_AbsoluteMouseY));
}

void PlayerInputFrame::SetMouseWheel(float wheel) {
	m_MouseWheel = QuantizeWheel(wheel);
}

float PlayerInputFrame::GetMouseWheel() const {
	return DequantizeWheel(m_MouseWheel);
}

void PlayerInputFrame::SetDigitalAimSpeed(float speed) {
	m_DigitalAimSpeed = QuantizeDigitalAimSpeed(speed);
}

float PlayerInputFrame::GetDigitalAimSpeed() const {
	return DequantizeDigitalAimSpeed(m_DigitalAimSpeed);
}

std::vector<uint8_t> PlayerInputFrame::Serialize() const {
	std::vector<uint8_t> out;
	out.reserve(c_SerializedSize);
	WriteMask40LE(out, m_HeldMask);
	WriteMask40LE(out, m_PressedMask);
	WriteMask40LE(out, m_ReleasedMask);
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogMoveX));
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogMoveY));
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogAimX));
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogAimY));
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogCursorX));
	WriteU16LE(out, static_cast<uint16_t>(m_AnalogCursorY));
	WriteU16LE(out, static_cast<uint16_t>(m_MouseDeltaX));
	WriteU16LE(out, static_cast<uint16_t>(m_MouseDeltaY));
	WriteU32LE(out, static_cast<uint32_t>(m_AbsoluteMouseX));
	WriteU32LE(out, static_cast<uint32_t>(m_AbsoluteMouseY));
	WriteU16LE(out, static_cast<uint16_t>(m_MouseWheel));
	out.push_back(m_MouseButtonsHeld);
	out.push_back(m_MouseButtonsPressed);
	out.push_back(m_MouseButtonsReleased);
	out.push_back(m_Modifiers);
	out.push_back(m_DeviceClass);
	WriteU16LE(out, m_DigitalAimSpeed);
	return out;
}

bool PlayerInputFrame::Deserialize(const uint8_t* data, size_t size) {
	if (!data || size < c_SerializedSize) {
		return false;
	}

	PlayerInputFrame frame;
	size_t offset = 0;
	uint64_t mask = 0;
	if (!ReadMask40LE(data, size, offset, mask) || !frame.SetHeldMask(mask)) {
		return false;
	}
	if (!ReadMask40LE(data, size, offset, mask) || !frame.SetPressedMask(mask)) {
		return false;
	}
	if (!ReadMask40LE(data, size, offset, mask) || !frame.SetReleasedMask(mask)) {
		return false;
	}

	uint16_t value16 = 0;
	uint32_t value32 = 0;
	const auto readSigned16 = [&](int16_t& out) {
		if (!ReadU16LE(data, size, offset, value16)) {
			return false;
		}
		out = static_cast<int16_t>(value16);
		return true;
	};
	if (!readSigned16(frame.m_AnalogMoveX) || !readSigned16(frame.m_AnalogMoveY) || !readSigned16(frame.m_AnalogAimX) || !readSigned16(frame.m_AnalogAimY) || !readSigned16(frame.m_AnalogCursorX) || !readSigned16(frame.m_AnalogCursorY) || !readSigned16(frame.m_MouseDeltaX) || !readSigned16(frame.m_MouseDeltaY)) {
		return false;
	}
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	frame.m_AbsoluteMouseX = static_cast<int32_t>(value32);
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	frame.m_AbsoluteMouseY = static_cast<int32_t>(value32);
	if (frame.m_AbsoluteMouseX < c_AbsoluteMouseMin || frame.m_AbsoluteMouseX > c_AbsoluteMouseMax || frame.m_AbsoluteMouseY < c_AbsoluteMouseMin || frame.m_AbsoluteMouseY > c_AbsoluteMouseMax) {
		return false;
	}
	if (!readSigned16(frame.m_MouseWheel)) {
		return false;
	}
	if (!ReadU8(data, size, offset, frame.m_MouseButtonsHeld) || !ReadU8(data, size, offset, frame.m_MouseButtonsPressed) || !ReadU8(data, size, offset, frame.m_MouseButtonsReleased) || !ReadU8(data, size, offset, frame.m_Modifiers) || !ReadU8(data, size, offset, frame.m_DeviceClass) || !ReadU16LE(data, size, offset, frame.m_DigitalAimSpeed)) {
		return false;
	}
	if (frame.m_DeviceClass >= InputDevice::DEVICE_COUNT) {
		return false;
	}
	if (((frame.m_MouseButtonsHeld | frame.m_MouseButtonsPressed | frame.m_MouseButtonsReleased) & static_cast<uint8_t>(~c_MouseButtonMask)) != 0 || (frame.m_Modifiers & static_cast<uint8_t>(~c_ModifierMask)) != 0) {
		return false;
	}

	*this = frame;
	return true;
}

void PlayerInputFrame::HashState(StateHasher& hasher) const {
	hasher.Add(m_HeldMask);
	hasher.Add(m_PressedMask);
	hasher.Add(m_ReleasedMask);
	hasher.Add(m_AnalogMoveX);
	hasher.Add(m_AnalogMoveY);
	hasher.Add(m_AnalogAimX);
	hasher.Add(m_AnalogAimY);
	hasher.Add(m_AnalogCursorX);
	hasher.Add(m_AnalogCursorY);
	hasher.Add(m_MouseDeltaX);
	hasher.Add(m_MouseDeltaY);
	hasher.Add(m_AbsoluteMouseX);
	hasher.Add(m_AbsoluteMouseY);
	hasher.Add(m_MouseWheel);
	hasher.Add(m_MouseButtonsHeld);
	hasher.Add(m_MouseButtonsPressed);
	hasher.Add(m_MouseButtonsReleased);
	hasher.Add(m_Modifiers);
	hasher.Add(m_DeviceClass);
	hasher.Add(m_DigitalAimSpeed);
}

bool PlayerInputFrame::operator==(const PlayerInputFrame& rhs) const {
	return m_HeldMask == rhs.m_HeldMask && m_PressedMask == rhs.m_PressedMask && m_ReleasedMask == rhs.m_ReleasedMask && m_AnalogMoveX == rhs.m_AnalogMoveX && m_AnalogMoveY == rhs.m_AnalogMoveY && m_AnalogAimX == rhs.m_AnalogAimX && m_AnalogAimY == rhs.m_AnalogAimY && m_AnalogCursorX == rhs.m_AnalogCursorX && m_AnalogCursorY == rhs.m_AnalogCursorY && m_MouseDeltaX == rhs.m_MouseDeltaX && m_MouseDeltaY == rhs.m_MouseDeltaY && m_AbsoluteMouseX == rhs.m_AbsoluteMouseX && m_AbsoluteMouseY == rhs.m_AbsoluteMouseY && m_MouseWheel == rhs.m_MouseWheel && m_MouseButtonsHeld == rhs.m_MouseButtonsHeld && m_MouseButtonsPressed == rhs.m_MouseButtonsPressed && m_MouseButtonsReleased == rhs.m_MouseButtonsReleased && m_Modifiers == rhs.m_Modifiers && m_DeviceClass == rhs.m_DeviceClass && m_DigitalAimSpeed == rhs.m_DigitalAimSpeed;
}
