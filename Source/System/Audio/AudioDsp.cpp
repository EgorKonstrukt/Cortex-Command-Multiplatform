#include "AudioDsp.h"

using namespace RTE;

AudioDsp::AudioDsp() {
	for (float& parameter: m_Parameters) {
		parameter = 0.0F;
	}
}

bool AudioDsp::Create(Type type) {
	m_Type = type;
	m_Valid = true;
	m_Active = true;
	for (float& parameter: m_Parameters) {
		parameter = 0.0F;
	}
	return true;
}

void AudioDsp::Destroy() {
	m_Valid = false;
	m_Active = false;
	for (float& parameter: m_Parameters) {
		parameter = 0.0F;
	}
}

void AudioDsp::SetParameterFloat(int index, float value) {
	if (index < 0 || index >= c_MaxParameters) {
		return;
	}
	m_Parameters[index] = value;
}

float AudioDsp::GetParameterFloat(int index) const {
	if (index < 0 || index >= c_MaxParameters) {
		return 0.0F;
	}
	return m_Parameters[index];
}
