#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace RTE::UIAnimation {

	/// Gets a monotonic real-time clock in seconds shared by all procedural UI animations.
	inline double NowSeconds() {
		static const auto startTime = std::chrono::steady_clock::now();
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - startTime).count();
	}

	/// Computes a clamped frame delta and updates the stored last timestamp.
	inline float FrameDelta(float& lastTime) {
		const float now = static_cast<float>(NowSeconds());
		float delta = now - lastTime;
		if (delta < 0.0F || delta > 0.1F) {
			delta = 1.0F / 60.0F;
		}
		lastTime = now;
		return delta;
	}

	/// Frame-rate independent exponential smoothing.
	inline float ExpSmooth(float current, float target, float rate, float deltaTime) {
		return current + (target - current) * (1.0F - std::exp(-rate * deltaTime));
	}

	inline float Clamp01(float value) {
		return std::clamp(value, 0.0F, 1.0F);
	}

	inline float EaseOutCubic(float t) {
		t = Clamp01(t);
		const float inverted = 1.0F - t;
		return 1.0F - inverted * inverted * inverted;
	}

	inline float EaseInOutSine(float t) {
		t = Clamp01(t);
		return 0.5F - 0.5F * std::cos(t * 3.14159265F);
	}

	inline float EaseOutBack(float t) {
		t = Clamp01(t);
		constexpr float overshoot = 1.70158F;
		constexpr float overshootPlusOne = overshoot + 1.0F;
		const float shifted = t - 1.0F;
		return 1.0F + overshootPlusOne * shifted * shifted * shifted + overshoot * shifted * shifted;
	}

	/// Deterministic phase offset derived from a pointer address so sibling controls do not animate in lockstep.
	inline float PhaseFor(const void* pointer) {
		uintptr_t value = reinterpret_cast<uintptr_t>(pointer);
		value ^= value >> 16;
		value *= static_cast<uintptr_t>(0x45d9f3bU);
		value ^= value >> 16;
		return static_cast<float>(value & 0xFFFFU) / 65535.0F * 6.2831853F;
	}

	/// Smooth 0..1 sine pulse.
	inline float Pulse(float time, float speed, float phase = 0.0F) {
		return 0.5F + 0.5F * std::sin(time * speed + phase);
	}

	/// Simple deterministic hash for procedural frost grain in the compositor.
	inline float Hash(float x, float y) {
		const float value = std::sin(x * 127.1F + y * 311.7F) * 43758.5453F;
		return value - std::floor(value);
	}

	inline int LerpInt(int from, int to, float t) {
		return from + static_cast<int>(std::lround(static_cast<float>(to - from) * Clamp01(t)));
	}

} // namespace RTE::UIAnimation
