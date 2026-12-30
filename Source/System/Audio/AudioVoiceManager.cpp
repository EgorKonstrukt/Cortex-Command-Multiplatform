#include "AudioVoiceManager.h"

using namespace RTE;

AudioVoiceManager::AudioVoiceManager() {
	Initialize();
}

void AudioVoiceManager::Initialize(int maxRealVoices, int maxVirtualVoices) {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	m_MaxRealVoices = maxRealVoices < 0 ? 0 : maxRealVoices;
	m_MaxVirtualVoices = maxVirtualVoices < 0 ? 0 : maxVirtualVoices;
	m_RealVoiceCount = 0;
	m_VirtualVoiceCount = 0;
}

void AudioVoiceManager::Reset() {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	m_RealVoiceCount = 0;
	m_VirtualVoiceCount = 0;
}

bool AudioVoiceManager::AcquireVoice(bool allowVirtual, bool* outIsReal) {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	if (m_RealVoiceCount < m_MaxRealVoices) {
		m_RealVoiceCount++;
		if (outIsReal) {
			*outIsReal = true;
		}
		return true;
	}
	if (allowVirtual && m_VirtualVoiceCount < m_MaxVirtualVoices) {
		m_VirtualVoiceCount++;
		if (outIsReal) {
			*outIsReal = false;
		}
		return true;
	}
	return false;
}

void AudioVoiceManager::ReleaseVoice(bool wasReal) {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	if (wasReal) {
		if (m_RealVoiceCount > 0) {
			m_RealVoiceCount--;
		}
	} else {
		if (m_VirtualVoiceCount > 0) {
			m_VirtualVoiceCount--;
		}
	}
}

int AudioVoiceManager::GetMaxRealVoices() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_MaxRealVoices;
}

int AudioVoiceManager::GetMaxVirtualVoices() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_MaxVirtualVoices;
}

int AudioVoiceManager::GetRealVoiceCount() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_RealVoiceCount;
}

int AudioVoiceManager::GetVirtualVoiceCount() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_VirtualVoiceCount;
}

int AudioVoiceManager::GetTotalVoiceCount() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_RealVoiceCount + m_VirtualVoiceCount;
}

bool AudioVoiceManager::HasFreeRealVoice() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_RealVoiceCount < m_MaxRealVoices;
}

bool AudioVoiceManager::HasFreeVirtualVoice() const {
	std::scoped_lock<std::mutex> lock(m_Mutex);
	return m_VirtualVoiceCount < m_MaxVirtualVoices;
}
