#pragma once

namespace RTE {

	/// A lightweight DSP configuration object for the audio backend.
	/// The first-pass miniaudio backend stores filter/compressor/limiter parameters for setup and
	/// introspection, but does not yet process audio through custom node graph DSPs. See the
	/// completion report for the documented parity deviation.
	class AudioDsp {

	public:
		/// The type of processing this DSP represents.
		enum class Type {
			LowPass,
			Compressor,
			Limiter,
			MultibandEq
		};

		static constexpr int c_MaxParameters = 8;

		/// Constructor. Creates an invalid DSP object; call Create() to initialize it.
		AudioDsp();
		/// Destructor.
		~AudioDsp() = default;

		/// Initializes this DSP object with the given type.
		/// @param type The type of processing to represent.
		/// @return Whether the DSP object is valid after initialization.
		bool Create(Type type);

		/// Invalidates this DSP object and clears its parameters.
		void Destroy();

		/// Gets whether this DSP object has been initialized.
		/// @return Whether this DSP object is valid.
		bool IsValid() const { return m_Valid; }

		/// Gets the type of processing this DSP represents.
		/// @return The DSP type.
		Type GetType() const { return m_Type; }

		/// Sets a float parameter by index, storing it for later use/introspection.
		/// @param index Parameter index, in [0, c_MaxParameters).
		/// @param value Parameter value.
		void SetParameterFloat(int index, float value);

		/// Gets a float parameter by index.
		/// @param index Parameter index, in [0, c_MaxParameters).
		/// @return The stored parameter value, or 0 if out of range.
		float GetParameterFloat(int index) const;

		/// Sets whether this DSP is considered active.
		/// @param active Whether processing should be active.
		void SetActive(bool active) { m_Active = active; }

		/// Gets whether this DSP is considered active.
		/// @return Whether processing is active.
		bool IsActive() const { return m_Active; }

	private:
		Type m_Type = Type::LowPass; //!< The configured DSP type.
		bool m_Valid = false; //!< Whether Create() succeeded.
		bool m_Active = true; //!< Logical active flag.
		float m_Parameters[c_MaxParameters] = {}; //!< Stored float parameters.
	};

} // namespace RTE
