#include "NetGameActivity.h"

#include "Constants.h"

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
