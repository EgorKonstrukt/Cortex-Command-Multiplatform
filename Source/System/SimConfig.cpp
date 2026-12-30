#include "SimConfig.h"

#include "Constants.h"
#include "DeterminismChecker.h"
#include "LuaMan.h"
#include "RTETools.h"
#include "SettingsMan.h"
#include "TimerMan.h"

#include <algorithm>
#include <string>

using namespace RTE;

bool SimConfig::s_FrozenForMatch = false;
bool SimConfig::s_PreparedForLaunch = false;
SimConfig SimConfig::s_Active;

namespace {
	void WriteU8(std::vector<uint8_t>& out, uint8_t value) {
		out.push_back(value);
	}

	void WriteU32LE(std::vector<uint8_t>& out, uint32_t value) {
		out.push_back(static_cast<uint8_t>(value & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 16) & 0xFFu));
		out.push_back(static_cast<uint8_t>((value >> 24) & 0xFFu));
	}

	bool ReadU32LE(const uint8_t* data, size_t size, size_t& offset, uint32_t& value) {
		if (offset + 4 > size) {
			return false;
		}
		value = static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) | (static_cast<uint32_t>(data[offset + 2]) << 16) | (static_cast<uint32_t>(data[offset + 3]) << 24);
		offset += 4;
		return true;
	}

	struct RawSettingsSnapshot {
		int32_t AIUpdateInterval = 2;
		int32_t NumberOfLuaStatesOverride = -1;
		bool ForceImmediatePathingRequestCompletion = false;
		int32_t PathFinderGridNodeSize = 24;
		uint32_t SeedOffset = 0;
		float DeltaTimeSecs = c_DefaultDeltaTimeS;
		bool Valid = false;
	};

	RawSettingsSnapshot s_RawSettings;

	void CaptureRawSettingsSnapshotIfNeeded() {
		if (s_RawSettings.Valid) {
			return;
		}
		s_RawSettings.AIUpdateInterval = g_SettingsMan.GetAIUpdateInterval();
		s_RawSettings.NumberOfLuaStatesOverride = g_SettingsMan.GetStoredNumberOfLuaStatesOverride();
		s_RawSettings.ForceImmediatePathingRequestCompletion = g_SettingsMan.GetForceImmediatePathingRequestCompletion();
		s_RawSettings.PathFinderGridNodeSize = g_SettingsMan.GetPathFinderGridNodeSize();
		s_RawSettings.SeedOffset = GetRNGSeedOffset();
		const float deltaTime = g_TimerMan.GetDeltaTimeSecs();
		s_RawSettings.DeltaTimeSecs = deltaTime > 0.0F ? deltaTime : c_DefaultDeltaTimeS;
		s_RawSettings.Valid = true;
	}

	void RestoreRawSettings() {
		if (!s_RawSettings.Valid) {
			return;
		}
		g_SettingsMan.SetAIUpdateInterval(s_RawSettings.AIUpdateInterval);
		g_SettingsMan.SetNumberOfLuaStatesOverride(s_RawSettings.NumberOfLuaStatesOverride);
		g_SettingsMan.SetForceImmediatePathingRequestCompletion(s_RawSettings.ForceImmediatePathingRequestCompletion);
		g_SettingsMan.SetPathFinderGridNodeSize(s_RawSettings.PathFinderGridNodeSize);
		SetRNGSeedOffset(s_RawSettings.SeedOffset);
		g_TimerMan.SetDeltaTimeSecs(s_RawSettings.DeltaTimeSecs);
	}
} // namespace

SimConfig SimConfig::CaptureFromCurrentSettings() {
	SimConfig config;
	config.SeedOffset = GetRNGSeedOffset();
	config.AIUpdateInterval = g_SettingsMan.GetAIUpdateInterval();
	config.NumberOfLuaStatesOverride = g_SettingsMan.GetStoredNumberOfLuaStatesOverride();
	config.ForceImmediatePathingRequestCompletion = g_SettingsMan.GetForceImmediatePathingRequestCompletion() ? 1 : 0;
	config.PathFinderGridNodeSize = g_SettingsMan.GetPathFinderGridNodeSize();
	config.SimTickRateHz = c_FixedSimTickRateHz;
	config.Normalize();
	return config;
}

void SimConfig::Normalize() {
	AIUpdateInterval = std::clamp(AIUpdateInterval, c_MinAIUpdateInterval, c_MaxAIUpdateInterval);
	NumberOfLuaStatesOverride = std::clamp(NumberOfLuaStatesOverride, c_MinLuaStatesOverride, c_MaxLuaStatesOverride);
	ForceImmediatePathingRequestCompletion = ForceImmediatePathingRequestCompletion != 0 ? 1 : 0;
	if (PathFinderGridNodeSize < c_MinPathFinderGridNodeSize) {
		PathFinderGridNodeSize = c_DefaultPathFinderGridNodeSize;
	} else if (PathFinderGridNodeSize > c_MaxPathFinderGridNodeSize) {
		PathFinderGridNodeSize = c_MaxPathFinderGridNodeSize;
	}
	SimTickRateHz = c_FixedSimTickRateHz;
}

bool SimConfig::Validate() const {
	return AIUpdateInterval >= c_MinAIUpdateInterval && AIUpdateInterval <= c_MaxAIUpdateInterval && NumberOfLuaStatesOverride >= c_MinLuaStatesOverride && NumberOfLuaStatesOverride <= c_MaxLuaStatesOverride && (ForceImmediatePathingRequestCompletion == 0 || ForceImmediatePathingRequestCompletion == 1) && PathFinderGridNodeSize >= c_MinPathFinderGridNodeSize && PathFinderGridNodeSize <= c_MaxPathFinderGridNodeSize && SimTickRateHz == c_FixedSimTickRateHz;
}

void SimConfig::Apply() const {
	if (!IsAnyFrozen()) {
		return;
	}
	SimConfig sanitized = *this;
	sanitized.Normalize();
	CaptureRawSettingsSnapshotIfNeeded();
	g_SettingsMan.SetAIUpdateInterval(sanitized.AIUpdateInterval);
	g_SettingsMan.SetNumberOfLuaStatesOverride(sanitized.NumberOfLuaStatesOverride);
	g_SettingsMan.SetForceImmediatePathingRequestCompletion(sanitized.ForceImmediatePathingRequestCompletion != 0);
	g_SettingsMan.SetPathFinderGridNodeSize(sanitized.PathFinderGridNodeSize);
	SetRNGSeedOffset(sanitized.SeedOffset);
	g_TimerMan.SetDeltaTimeSecs(c_DefaultDeltaTimeS);
}

void SimConfig::HashState(StateHasher& hasher) const {
	hasher.Add(SeedOffset);
	hasher.Add(AIUpdateInterval);
	hasher.Add(NumberOfLuaStatesOverride);
	hasher.Add(ForceImmediatePathingRequestCompletion);
	hasher.Add(PathFinderGridNodeSize);
	hasher.Add(SimTickRateHz);
}

std::vector<uint8_t> SimConfig::Encode() const {
	SimConfig sanitized = *this;
	sanitized.Normalize();
	std::vector<uint8_t> out;
	out.reserve(c_EncodedSize);
	WriteU8(out, c_EncodeVersion);
	WriteU32LE(out, sanitized.SeedOffset);
	WriteU32LE(out, static_cast<uint32_t>(sanitized.AIUpdateInterval));
	WriteU32LE(out, static_cast<uint32_t>(sanitized.NumberOfLuaStatesOverride));
	WriteU8(out, sanitized.ForceImmediatePathingRequestCompletion != 0 ? 1 : 0);
	WriteU32LE(out, static_cast<uint32_t>(sanitized.PathFinderGridNodeSize));
	WriteU32LE(out, sanitized.SimTickRateHz);
	return out;
}

bool SimConfig::Decode(const uint8_t* data, size_t size) {
	if (!data || size != c_EncodedSize) {
		return false;
	}
	size_t offset = 0;
	const uint8_t version = data[offset++];
	if (version != c_EncodeVersion) {
		return false;
	}
	SimConfig decoded;
	uint32_t value32 = 0;
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	decoded.SeedOffset = value32;
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	decoded.AIUpdateInterval = static_cast<int32_t>(value32);
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	decoded.NumberOfLuaStatesOverride = static_cast<int32_t>(value32);
	if (offset + 1 > size) {
		return false;
	}
	const uint8_t flag = data[offset++];
	if (flag > 1) {
		return false;
	}
	decoded.ForceImmediatePathingRequestCompletion = flag;
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	decoded.PathFinderGridNodeSize = static_cast<int32_t>(value32);
	if (!ReadU32LE(data, size, offset, value32)) {
		return false;
	}
	decoded.SimTickRateHz = value32;

	if (!decoded.Validate()) {
		return false;
	}
	*this = decoded;
	return true;
}

void SimConfig::PrepareForLaunch(bool deterministicOrScriptedLaunch) {
	if (s_PreparedForLaunch) {
		return;
	}
	if (s_FrozenForMatch) {
		if (!s_Active.Validate()) {
			RTEAbort("SimConfig::PrepareForLaunch called with an invalid frozen match config!");
		}
		// Capture the raw host settings before applying the frozen seed offset/settings so a later guard can restore them.
		CaptureRawSettingsSnapshotIfNeeded();
		s_PreparedForLaunch = true;
		SetRNGSeedOffset(s_Active.SeedOffset);
		SeedRNG();
		s_Active.Apply();
		return;
	}
	if (!deterministicOrScriptedLaunch) {
		return;
	}
	SimConfig config = CaptureFromCurrentSettings();
	// Deterministic/scripted runs must not depend on host-specific hardware concurrency or local override.
	config.NumberOfLuaStatesOverride = c_DeterministicLuaStateCount;
	config.Normalize();
	s_Active = config;
	s_PreparedForLaunch = true;
	SetRNGSeedOffset(s_Active.SeedOffset);
	SeedRNG();
	s_Active.Apply();
}

bool SimConfig::FreezeForMatch(const SimConfig& config) {
	if (!config.Validate()) {
		return false;
	}
	s_Active = config;
	if (s_Active.NumberOfLuaStatesOverride < 0) {
		s_Active.NumberOfLuaStatesOverride = c_DeterministicLuaStateCount;
	}
	s_FrozenForMatch = true;
	s_Active.Apply();
	return true;
}

void SimConfig::ClearFrozenMatchConfig() {
	s_FrozenForMatch = false;
	if (!s_PreparedForLaunch && s_RawSettings.Valid) {
		RestoreRawSettings();
		s_RawSettings = RawSettingsSnapshot();
	}
}

bool SimConfig::IsFrozenForMatch() {
	return s_FrozenForMatch;
}

bool SimConfig::IsAnyFrozen() {
	return s_FrozenForMatch || s_PreparedForLaunch;
}

bool SimConfig::IsLaunchPrepared() {
	return s_PreparedForLaunch;
}

int SimConfig::GetRequiredLuaStateCount() {
	if (!IsAnyFrozen()) {
		return -1;
	}
	return s_Active.NumberOfLuaStatesOverride >= 0 ? s_Active.NumberOfLuaStatesOverride : c_DeterministicLuaStateCount;
}

const SimConfig& SimConfig::GetActive() {
	return s_Active;
}

void SimConfig::CaptureAndApplyAtActivityStart() {
	if (!IsAnyFrozen()) {
		s_Active = CaptureFromCurrentSettings();
		return;
	}
	if (!s_Active.Validate()) {
		s_Active.Normalize();
	}
	if (g_LuaMan.IsInitialized()) {
		const int requiredLuaStates = GetRequiredLuaStateCount();
		const int expectedLuaStates = LuaMan::GetClampedLuaStateCount(requiredLuaStates);
		if (requiredLuaStates >= 0 && static_cast<int>(g_LuaMan.GetThreadedScriptStates().size()) != expectedLuaStates) {
			RTEAbort("SimConfig requires " + std::to_string(expectedLuaStates) + " threaded Lua states but LuaMan initialized " + std::to_string(g_LuaMan.GetThreadedScriptStates().size()) + "!");
		}
		if (g_LuaMan.GetInitializedSeedOffset() != s_Active.SeedOffset) {
			RTEAbort("SimConfig requires RNG seed offset " + std::to_string(s_Active.SeedOffset) + " but LuaMan initialized with " + std::to_string(g_LuaMan.GetInitializedSeedOffset()) + "!");
		}
	}
	s_Active.Apply();
}

SimConfig::PersistenceGuard::PersistenceGuard() {
	if (IsAnyFrozen() && s_RawSettings.Valid) {
		RestoreRawSettings();
		m_Restored = true;
	}
}

SimConfig::PersistenceGuard::~PersistenceGuard() {
	if (m_Restored && IsAnyFrozen()) {
		s_Active.Apply();
	}
}
