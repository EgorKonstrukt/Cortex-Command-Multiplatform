#include "NetGameActivity.h"

#include "ActivityMan.h"
#include "AHuman.h"
#include "ACrab.h"
#include "Constants.h"
#include "Controller.h"
#include "FrameMan.h"
#include "MovableMan.h"
#include "MultiplayerMan.h"
#include "NetProtocol.h"
#include "System.h"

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
	m_ConfirmPrompt.clear();
	m_AppliedControlMode.fill(255);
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
			m_AppliedControlMode.fill(255);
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
				// Initial roster state is already applied by Activity::Start/InitAIs; only later transitions
				// (SlotControlOrder applied at a tick boundary) trigger deterministic controller switching.
				m_AppliedControlMode[slot] = entry.ControlMode;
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

void NetGameActivity::ApplySlotControlModeToActor(uint8_t slot, uint8_t mode) {
	if (slot >= Players::MaxPlayerCount) {
		return;
	}
	Actor* actor = m_ControlledActor[slot];
	if (!actor || !g_MovableMan.IsActor(actor)) {
		return;
	}
	switch (static_cast<NetProtocol::SlotControlMode>(mode)) {
		case NetProtocol::SlotControlMode::Human:
			actor->SetControllerMode(Controller::CIM_PLAYER, slot);
			break;
		case NetProtocol::SlotControlMode::AI:
			// Deterministic AI takeover: switch the slot's actor to the AI controller with a fixed AI mode
			// on every peer (same path as GameActivity::InitAIs non-CPU teams).
			actor->SetControllerMode(Controller::CIM_AI);
			if (dynamic_cast<AHuman*>(actor) || dynamic_cast<ACrab*>(actor)) {
				actor->SetAIMode(AHuman::AIMODE_SENTRY);
			}
			break;
		case NetProtocol::SlotControlMode::NoInput:
			// Deterministic no-input takeover: freeze the actor's controller instead of giving it AI behaviour.
			actor->SetControllerMode(Controller::CIM_DISABLED);
			break;
		default:
			break;
	}
}

void NetGameActivity::SetConfirmPrompt(const std::string& prompt) {
	m_ConfirmPrompt = prompt;
}

void NetGameActivity::ApplyNetworkRosterStates() {
	if (!g_MultiplayerMan.IsNetRequested() || !g_MultiplayerMan.HasRoster()) {
		return;
	}
	std::array<NetRosterEntry, Players::MaxPlayerCount> roster{};
	uint8_t totalSlots = 0;
	uint8_t localSlot = 0;
	if (!g_MultiplayerMan.GetRoster(roster, totalSlots, localSlot)) {
		return;
	}
	for (uint8_t slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		const NetRosterEntry& entry = roster[slot];
		if (!entry.Active) {
			continue;
		}
		m_IsActive[slot] = true;
		m_IsHuman[slot] = entry.Human;
		m_IsRemote[slot] = entry.Human && slot != localSlot;
		if (m_Team[slot] < Teams::TeamOne || m_Team[slot] >= Teams::MaxTeamCount) {
			m_Team[slot] = (entry.Team < Teams::MaxTeamCount) ? static_cast<int>(entry.Team) : static_cast<int>(slot);
		}
	}
	if (localSlot < Players::MaxPlayerCount) {
		m_IsActive[localSlot] = true;
		m_IsHuman[localSlot] = roster[localSlot].Human;
		m_IsRemote[localSlot] = false;
	}
	// Apply slot-control mode transitions exactly once per change at this simulation tick boundary.
	for (uint8_t slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		const NetRosterEntry& entry = roster[slot];
		if (!entry.Active) {
			continue;
		}
		const uint8_t mode = entry.ControlMode < static_cast<uint8_t>(NetProtocol::SlotControlMode::Count) ? entry.ControlMode : static_cast<uint8_t>(NetProtocol::SlotControlMode::AI);
		if (m_AppliedControlMode[slot] != mode) {
			m_AppliedControlMode[slot] = mode;
			ApplySlotControlModeToActor(slot, mode);
		}
	}
}

void NetGameActivity::RefreshNetworkOverlay() {
	if (!g_MultiplayerMan.IsNetRequested()) {
		return;
	}
	// Overlay-only (never mutates simulation-visible roster/control state).
	std::string message = g_MultiplayerMan.GetOverlayMessage();
	const MultiplayerMan::Status status = g_MultiplayerMan.GetStatus();
	if (status.NetEnabled && (status.MatchRunning || status.Paused) && !status.FatalError) {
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
		if (status.AiControlledMask != 0) {
			if (!statusLine.empty()) {
				statusLine += " ";
			}
			statusLine += "AI/no-input slots";
			for (uint8_t slot = 0; slot < 16; ++slot) {
				if ((status.AiControlledMask & static_cast<uint16_t>(1U << slot)) != 0) {
					statusLine += (statusLine.back() == 's' ? " " : ",") + std::to_string(static_cast<int>(slot) + 1);
				}
			}
			// Phase 10 restart-only fallback: a dropped human slot stays deterministic AI; rejoin is disabled.
			statusLine += " (rejoin disabled - restart match)";
		}
		if (status.SurrenderedMask != 0) {
			if (!statusLine.empty()) {
				statusLine += " ";
			}
			statusLine += "surrendered";
			bool first = true;
			for (uint8_t slot = 0; slot < 16; ++slot) {
				if ((status.SurrenderedMask & static_cast<uint16_t>(1U << slot)) != 0) {
					statusLine += (first ? " " : ",") + std::to_string(static_cast<int>(slot) + 1);
					first = false;
				}
			}
		}
		if (!statusLine.empty()) {
			if (!message.empty()) {
				message += " | ";
			}
			message += statusLine;
		}
	}
	if (!m_ConfirmPrompt.empty()) {
		if (!message.empty()) {
			message += " | ";
		}
		message += m_ConfirmPrompt;
	}
	// Headless runs have no screen surface: never mutate screen text as an overlay side effect.
	if (System::IsInHeadlessMode()) {
		m_LastOverlayMessage = message;
		m_NetworkOverlayShown = !message.empty();
		return;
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
		ApplyNetworkRosterStates();
	}
	GameActivity::Update();
	RefreshNetworkOverlay();
}
