#pragma once

#include "Vector.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace RTE {

	/// Cheap, allocation-free model of the motion of hot gases and smoke, shared by the particle classes.
	/// Applies buoyancy, turbulent advection and drag to a particle's velocity. Turbulence is sampled from a
	/// precomputed, smoothly interpolated curl noise table, so a particle costs a handful of multiplies per frame.
	class PyroParticle {

	public:
		/// Clears all properties back to their defaults.
		void Clear() { *this = PyroParticle(); }

		/// Whether any pyro effect is configured. Allows regular particles to skip the update entirely.
		/// @return Whether any pyro effect is configured.
		bool IsActive() const { return m_Buoyancy != 0.0F || m_Turbulence != 0.0F || m_Drag != 0.0F; }

		/// Gets the fraction of heat left, based on the particle's age and lifetime.
		/// @param age Age of the particle, in milliseconds.
		/// @param lifetime Lifetime of the particle, in milliseconds. 0 means unlimited.
		/// @return Heat fraction from 0 to the configured heat.
		float GetHeat(unsigned long age, unsigned long lifetime) const {
			float heat = m_Heat;
			if (lifetime > 0) {
				heat *= std::max(0.0F, 1.0F - (static_cast<float>(age) / static_cast<float>(lifetime)));
			}
			return heat;
		}

		/// Updates a particle's velocity with buoyancy, turbulence and drag.
		/// @param velocity The particle's velocity, modified in place, in m/s.
		/// @param position The particle's position, in scene pixels.
		/// @param age Age of the particle, in milliseconds.
		/// @param lifetime Lifetime of the particle, in milliseconds. 0 means unlimited.
		/// @param deltaTime Time step, in seconds.
		void Update(Vector& velocity, const Vector& position, unsigned long age, unsigned long lifetime, float deltaTime) const {
			if (!IsActive() || deltaTime <= 0.0F) {
				return;
			}

			// Heat fades over the particle's life, so fire rises fast and then slows down as it cools into smoke.
			const float heat = GetHeat(age, lifetime);

			if (m_Buoyancy != 0.0F) {
				// Positive Y is down in this engine, so buoyancy pulls towards negative Y.
				velocity.m_Y -= m_Buoyancy * heat * deltaTime;
			}

			if (m_Turbulence != 0.0F) {
				const Vector turbulence = SampleTurbulence(position + velocity * deltaTime);
				velocity += turbulence * (m_Turbulence * deltaTime);
			}

			if (m_Drag != 0.0F) {
				// Implicit Euler damping. Stable for any drag value and time step, unlike an explicit step.
				velocity *= 1.0F / (1.0F + m_Drag * deltaTime);
			}
		}

		float m_Buoyancy = 0.0F; //!< Upward acceleration at full heat, in m/s^2.
		float m_Turbulence = 0.0F; //!< Amplitude of the turbulent acceleration, in m/s^2.
		float m_Drag = 0.0F; //!< Velocity damping per second.
		float m_Heat = 1.0F; //!< Initial heat, 0 to 1. Scales buoyancy and fades over the particle's lifetime.

	private:
		static constexpr int c_TurbulenceTableSize = 64; //!< Width and height of the turbulence table. Must be a power of two.
		static constexpr int c_TurbulenceTableMask = c_TurbulenceTableSize - 1;
		static constexpr float c_TurbulenceCellSize = 32.0F; //!< Size in pixels of one turbulence cell.

		/// Hashes integer coordinates to a pseudo random value between 0 and 1.
		/// @param x X coordinate.
		/// @param y Y coordinate.
		/// @return Pseudo random value between 0 and 1.
		static float Hash(int x, int y) {
			std::uint32_t hash = static_cast<std::uint32_t>(x) * 374761393U + static_cast<std::uint32_t>(y) * 668265263U;
			hash = (hash ^ (hash >> 13)) * 1274126177U;
			hash ^= hash >> 16;
			return static_cast<float>(hash & 0xFFFFFFU) / static_cast<float>(0x1000000);
		}

		/// Smoothly interpolated value noise, wrapping at the table edges.
		/// @param x X coordinate in table space.
		/// @param y Y coordinate in table space.
		/// @return Noise value between 0 and 1.
		static float Potential(float x, float y) {
			const int x0 = static_cast<int>(std::floor(x));
			const int y0 = static_cast<int>(std::floor(y));
			const float tx = x - static_cast<float>(x0);
			const float ty = y - static_cast<float>(y0);
			const float sx = tx * tx * (3.0F - 2.0F * tx);
			const float sy = ty * ty * (3.0F - 2.0F * ty);

			const float n00 = Hash(x0 & c_TurbulenceTableMask, y0 & c_TurbulenceTableMask);
			const float n10 = Hash((x0 + 1) & c_TurbulenceTableMask, y0 & c_TurbulenceTableMask);
			const float n01 = Hash(x0 & c_TurbulenceTableMask, (y0 + 1) & c_TurbulenceTableMask);
			const float n11 = Hash((x0 + 1) & c_TurbulenceTableMask, (y0 + 1) & c_TurbulenceTableMask);

			const float nx0 = n00 + (n10 - n00) * sx;
			const float nx1 = n01 + (n11 - n01) * sx;
			return nx0 + (nx1 - nx0) * sy;
		}

		/// Builds the curl noise table once. The curl of a scalar potential gives a divergence free field,
		/// which makes the smoke curl into wisps instead of clumping or dispersing unnaturally.
		static std::array<Vector, c_TurbulenceTableSize * c_TurbulenceTableSize> MakeTurbulenceTable() {
			std::array<Vector, c_TurbulenceTableSize * c_TurbulenceTableSize> table{};
			constexpr float epsilon = 0.35F;
			for (int y = 0; y < c_TurbulenceTableSize; ++y) {
				for (int x = 0; x < c_TurbulenceTableSize; ++x) {
					const float potentialX = Potential(static_cast<float>(x) + epsilon, static_cast<float>(y)) - Potential(static_cast<float>(x) - epsilon, static_cast<float>(y));
					const float potentialY = Potential(static_cast<float>(x), static_cast<float>(y) + epsilon) - Potential(static_cast<float>(x), static_cast<float>(y) - epsilon);
					Vector direction(potentialY, -potentialX);
					const float magnitude = direction.GetMagnitude();
					if (magnitude > 0.0001F) {
						direction.m_X /= magnitude;
						direction.m_Y /= magnitude;
					}
					table[y * c_TurbulenceTableSize + x] = direction;
				}
			}
			return table;
		}

		/// Gets the turbulence table, building it on first use.
		/// @return The turbulence table.
		static const std::array<Vector, c_TurbulenceTableSize * c_TurbulenceTableSize>& GetTurbulenceTable() {
			static const std::array<Vector, c_TurbulenceTableSize * c_TurbulenceTableSize> table = MakeTurbulenceTable();
			return table;
		}

		/// Samples the turbulence field with bilinear interpolation, wrapping at the edges.
		/// @param position Position to sample at, in scene pixels.
		/// @return A unit length turbulence vector.
		static Vector SampleTurbulence(const Vector& position) {
			const auto& table = GetTurbulenceTable();

			const float scaledX = position.m_X / c_TurbulenceCellSize;
			const float scaledY = position.m_Y / c_TurbulenceCellSize;
			const int x0 = static_cast<int>(std::floor(scaledX));
			const int y0 = static_cast<int>(std::floor(scaledY));
			const float tx = scaledX - static_cast<float>(x0);
			const float ty = scaledY - static_cast<float>(y0);

			const int xa = x0 & c_TurbulenceTableMask;
			const int xb = (x0 + 1) & c_TurbulenceTableMask;
			const int ya = y0 & c_TurbulenceTableMask;
			const int yb = (y0 + 1) & c_TurbulenceTableMask;

			const Vector& v00 = table[ya * c_TurbulenceTableSize + xa];
			const Vector& v10 = table[ya * c_TurbulenceTableSize + xb];
			const Vector& v01 = table[yb * c_TurbulenceTableSize + xa];
			const Vector& v11 = table[yb * c_TurbulenceTableSize + xb];

			const Vector top(v00.m_X + (v10.m_X - v00.m_X) * tx, v00.m_Y + (v10.m_Y - v00.m_Y) * tx);
			const Vector bottom(v01.m_X + (v11.m_X - v01.m_X) * tx, v01.m_Y + (v11.m_Y - v01.m_Y) * tx);
			return Vector(top.m_X + (bottom.m_X - top.m_X) * ty, top.m_Y + (bottom.m_Y - top.m_Y) * ty);
		}
	};
} // namespace RTE
