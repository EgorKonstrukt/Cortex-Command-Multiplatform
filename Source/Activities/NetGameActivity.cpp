#include "NetGameActivity.h"

#include "ActivityMan.h"
#include "Constants.h"
#include "FrameMan.h"
#include "MultiplayerMan.h"

#include <array>

using namespace RTE;

ConcreteClassInfo(NetGameActivity, GameActivity, 0);

NetGameActivity::NetGameActivity() {
	Clear();
}

NetGameActivity::~NetGameActivity() {
	Destroy(true);
}

void NetGameActivity::Clear() {
	m_NetworkCompatible = true;
	m_LastOverlayMessage.clear();
	m_NetworkOverlayShown = false;
	m_NetworkFaultHandled = false;
}

int NetGameActivity::Create() {
	if (GameActivity::Create() < 0) {
		return -1;
	}
	m_NetworkCompatible = true;
	if (m_Description.empty()) {
		m_Description = "Offline 16-slot network test activity with one local screen and 15 AI/scripted slots.";
	}
	return 0;
}

int NetGameActivity::Create(const NetGameActivity& reference) {
	if (GameActivity::Create(reference) < 0) {
		return -1;
	}
	m_NetworkCompatible = true;
	return 0;
}

int NetGameActivity::ReadProperty(const std::string_view& propName, Reader& reader) {
	return GameActivity::ReadProperty(propName, reader);
}

int NetGameActivity::Save(Writer& writer) const {
	return GameActivity::Save(writer);
}

void NetGameActivity::Destroy(bool notInherited) {
	if (!notInherited) {
		GameActivity::Destroy();
	}
	Clear();
}

void NetGameActivity::SetupPlayers() {
	if (g_MultiplayerMan.HasRoster()) {
		std::array<NetRosterEntry, Players::MaxPlayerCount> roster{};
		uint8_t totalSlots = 0;
		uint8_t localSlot = 0;
		if (g_MultiplayerMan.GetRoster(roster, totalSlots, localSlot)) {
			for (int player = Players::PlayerOne; player < Players::MaxPlayerCount; ++player) {
				m_IsActive[player] = false;
				m_IsHuman[player] = false;
				m_IsRemote[player] = false;
				m_Team[player] = Teams::NoTeam;
			}
			for (uint8_t slot = 0; slot < Players::MaxPlayerCount; ++slot) {
				const NetRosterEntry& entry = roster[slot];
				if (!entry.Active) {
					continue;
				}
				m_IsActive[slot] = true;
				m_IsHuman[slot] = entry.Human;
				m_IsRemote[slot] = entry.Human && slot != localSlot;
				m_Team[slot] = (entry.Team < Teams::MaxTeamCount) ? static_cast<int>(entry.Team) : static_cast<int>(slot);
			}
			// The local human slot is always active and owns the single local screen (screen 0).
			if (localSlot < Players::MaxPlayerCount) {
				m_IsActive[localSlot] = true;
				m_IsHuman[localSlot] = true;
				m_IsRemote[localSlot] = false;
				if (m_Team[localSlot] < Teams::TeamOne || m_Team[localSlot] >= Teams::MaxTeamCount) {
					m_Team[localSlot] = static_cast<int>(localSlot);
				}
			}
			GameActivity::SetupPlayers();
			return;
		}
	}

	// Host/local slot 0 always owns screen 0.
	m_IsActive[Players::PlayerOne] = true;
	m_IsHuman[Players::PlayerOne] = true;
	m_IsRemote[Players::PlayerOne] = false;
	if (m_Team[Players::PlayerOne] < Teams::TeamOne || m_Team[Players::PlayerOne] >= Teams::MaxTeamCount) {
		m_Team[Players::PlayerOne] = Teams::TeamOne;
	}

	// Fill any unconfigured slots 1-15 as AI on teams 2-16. A preset may explicitly mark remote humans.
	for (int player = Players::PlayerTwo; player < Players::MaxPlayerCount; ++player) {
		if (!m_IsActive[player]) {
			m_IsActive[player] = true;
			m_IsHuman[player] = false;
			m_IsRemote[player] = false;
			m_Team[player] = player;
		} else if (m_Team[player] < Teams::TeamOne || m_Team[player] >= Teams::MaxTeamCount) {
			m_Team[player] = player;
		}
	}

	GameActivity::SetupPlayers();
}

void NetGameActivity::RefreshNetworkOverlay() {
	if (!g_MultiplayerMan.IsNetRequested()) {
		return;
	}
	std::string message = g_MultiplayerMan.GetOverlayMessage();
	const MultiplayerMan::Status status = g_MultiplayerMan.GetStatus();
	if (status.NetEnabled && status.MatchRunning && !status.FatalError) {
		std::string statusLine;
		if (status.RttMicroseconds > 0) {
			const uint32_t pingMs = (status.RttMicroseconds + 500U) / 1000U;
			const uint32_t jitterMs = (status.JitterMicroseconds + 500U) / 1000U;
			statusLine = "ping " + std::to_string(pingMs) + "ms jitter " + std::to_string(jitterMs) + "ms";
		}
		if (status.BundlesRejected > 0) {
			if (!statusLine.empty()) {
				statusLine += " ";
			}
			statusLine += "rejected " + std::to_string(status.BundlesRejected);
		}
		if (!statusLine.empty()) {
			if (!message.empty()) {
				message += " | ";
			}
			message += statusLine;
		}
	}
	if (!message.empty()) {
		if (message != m_LastOverlayMessage || !m_NetworkOverlayShown) {
			g_FrameMan.ClearScreenText(0);
			g_FrameMan.SetScreenText(message, 0, 0, -1, true);
			m_LastOverlayMessage = message;
			m_NetworkOverlayShown = true;
		}
	} else if (m_NetworkOverlayShown) {
		g_FrameMan.ClearScreenText(0);
		m_LastOverlayMessage.clear();
		m_NetworkOverlayShown = false;
	}
}

void NetGameActivity::EndForNetworkFault() {
	if (!m_NetworkFaultHandled) {
		m_NetworkFaultHandled = true;
		m_ActivityState = ActivityState::Over;
		if (g_ActivityMan.IsInActivity() && g_ActivityMan.GetActivity() == this) {
			// End() is GameActivity::End (not Update), so this cannot recurse back into the fault path.
			g_ActivityMan.EndActivity();
			g_ActivityMan.SetInActivity(false);
		}
	}
	RefreshNetworkOverlay();
}

void NetGameActivity::Update() {
	if (g_MultiplayerMan.IsNetRequested()) {
		const MultiplayerMan::Status status = g_MultiplayerMan.GetStatus();
		if (status.HostLost || status.DesyncPaused || status.FatalError) {
			EndForNetworkFault();
			return;
		}
	}
	GameActivity::Update();
	RefreshNetworkOverlay();
}
