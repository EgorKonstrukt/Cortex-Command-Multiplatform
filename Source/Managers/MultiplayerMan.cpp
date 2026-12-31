#include "MultiplayerMan.h"

#include "ConsoleMan.h"
#include "DeterminismChecker.h"
#include "GameVersion.h"
#include "NetConnection.h"
#include "NetProtocol.h"
#include "NetSocket.h"
#include "SimConfig.h"
#include "UInputMan.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <iostream>
#include <iterator>
#include <map>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace RTE;

namespace {

	uint64_t NowUs() {
		return NetProtocol::GetMonotonicTimeMicroseconds();
	}

	void AdvanceSessionTo(NetProtocol::SessionState& state, NetProtocol::SessionState target) {
		int guard = 0;
		while (state != target && guard++ < 8) {
			const NetProtocol::SessionState next = static_cast<NetProtocol::SessionState>(static_cast<uint8_t>(state) + 1);
			if (!NetProtocol::AdvanceSessionState(state, next)) {
				break;
			}
		}
	}

	bool IsClosedConnectionState(NetConnection::State state) {
		return state == NetConnection::State::Closed || state == NetConnection::State::Rejected || state == NetConnection::State::TimedOut || state == NetConnection::State::RateLimited || state == NetConnection::State::ProtocolError;
	}

	std::span<const uint8_t> AsBytes(const std::vector<uint8_t>& data) {
		if (data.empty()) {
			return std::span<const uint8_t>();
		}
		return std::span<const uint8_t>(data.data(), data.size());
	}

	std::string FormatSlot(uint8_t slot) {
		return std::to_string(static_cast<int>(slot) + 1);
	}

	void NetLog(const std::string& message) {
		std::cerr << "NET: " << message << std::endl;
	}

	std::string FormatIPv4(uint32_t networkOrderAddress) {
		uint8_t octets[4] = {0, 0, 0, 0};
		std::memcpy(octets, &networkOrderAddress, sizeof(octets));
		return std::to_string(octets[0]) + "." + std::to_string(octets[1]) + "." + std::to_string(octets[2]) + "." + std::to_string(octets[3]);
	}

	std::string FormatAddress(const NetAddress& address) {
		if (address.Port == 0) {
			return "invalid";
		}
		return FormatIPv4(address.IPv4NetworkOrder) + ":" + std::to_string(address.Port);
	}

	const char* IoStatusName(NetSocket::IoStatus status) {
		switch (status) {
			case NetSocket::IoStatus::Ok:
				return "Ok";
			case NetSocket::IoStatus::WouldBlock:
				return "WouldBlock";
			case NetSocket::IoStatus::Closed:
				return "Closed";
			default:
				return "Error";
		}
	}

} // namespace

namespace RTE {

	struct MultiplayerMan::Impl {
		struct HostPeer {
			std::unique_ptr<NetConnection> Conn;
			NetAddress TcpPeer;
			NetAddress UdpPeer;
			uint8_t Slot = 0;
			bool Established = false;
			bool Ready = false;
			std::string Name;
			bool LoggedUdpPeer = false;
			bool LoggedBroadcastAttempt = false;
			bool LoggedBroadcastSkip = false;
			bool LoggedBroadcastEncodeFail = false;
			bool HasLoggedBroadcastFailure = false;
			int LastBroadcastFailureStatus = 0;
			size_t LastBroadcastFailureSent = 0;
		};

		struct PendingTick {
			std::array<bool, NetProtocol::c_MaxPlayers> Has{};
			std::array<PlayerInputFrame, NetProtocol::c_MaxPlayers> Frames{};
		};

		struct SentClientFrame {
			PlayerInputFrame Frame;
			uint64_t LastSentUs = 0;
		};

		NetLaunchConfig Config;
		Mode SessionMode = Mode::Offline;
		bool Configured = false;
		bool Started = false;
		bool ShuttingDown = false;

		// Host state.
		NetSocket ListenSocket;
		NetSocket UdpSocket;
		bool UdpBound = false;
		uint16_t HostTcpPort = 0;
		uint16_t HostUdpPort = 0;
		uint32_t NextSessionToken = 1;
		uint64_t NextHostNonce = 0x5254454C4F434B01ULL;
		std::vector<HostPeer> Clients;
		std::map<uint32_t, PendingTick> PendingByTick;
		std::map<uint32_t, NetProtocol::InputBundle> HostReadyBundles;
		std::map<uint32_t, NetProtocol::InputBundle> RebroadcastBundles; //!< Last ~8 built bundles, resent periodically for UDP loss recovery.
		uint64_t LastRebroadcastUs = 0;
		uint32_t NextHostBundleTick = 0;

		// Lockstep input teardown state (restores the pre-match input frame source).
		bool LockstepModeActive = false;
		UInputMan::InputFrameSource PriorInputFrameSource = UInputMan::InputFrameSource::Hardware;

		// Client state.
		std::unique_ptr<NetConnection> ClientConnection;
		NetAddress HostTcpAddress;
		NetAddress HostUdpAddress;
		bool HostUdpAddressValid = false;
		uint16_t LocalUdpPort = 0;
		uint64_t ConnectDeadlineUs = 0;
		uint64_t NextConnectAttemptUs = 0;
		uint64_t ClientNonce = 0x525445434C493031ULL;
		std::map<uint32_t, NetProtocol::InputBundle> ReceivedBundles;
		std::map<uint32_t, SentClientFrame> SentFrames;
		uint32_t HighestReceivedBundleTick = 0;
		bool HasHighestReceivedBundleTick = false;

		// Common session state.
		NetProtocol::SessionState SessionState = NetProtocol::SessionState::Idle;
		NetProtocol::StartConfigMessage StartConfig;
		std::array<NetRosterEntry, NetProtocol::c_MaxPlayers> Roster{};
		uint8_t TotalSlots = 2;
		uint8_t DesiredHumans = 2;
		uint8_t LocalSlot = 0;
		uint8_t DelayTicks = NetProtocol::c_LanInputDelayTicks;
		uint16_t HumanMask = 0;
		bool HasStartConfig = false;
		bool HostConfigSent = false;
		bool HostStartAckSent = false;
		bool EverEstablished = false;
		uint64_t LobbyDeadlineUs = 0;
		uint64_t HostConfigSentUs = 0;

		bool MatchRunning = false;
		bool MatchStarted = false;
		bool StartActivityPending = false;
		bool TickInProgress = false;
		uint32_t NextSimTick = 0;
		uint32_t CompletedSimTicks = 0;

		// Checksums / desync.
		std::map<uint32_t, uint64_t> HostChecksums;
		std::map<uint32_t, std::map<uint8_t, uint64_t>> PeerChecksums;
		uint64_t LastChecksumHash = 0;
		uint32_t LastChecksumTick = 0;
		bool DesyncPaused = false;
		NetProtocol::DesyncNotice DesyncInfo;

		// Waiting/status.
		bool Waiting = false;
		uint16_t WaitingSlotMask = 0;
		uint32_t WaitingTick = 0;
		uint64_t WaitStartUs = 0;
		bool StallDeadlineExceeded = false;
		uint16_t LastSentWaitMask = 0;
		uint32_t LastSentWaitTick = 0;
		uint64_t LastTickWaitSentUs = 0;
		uint16_t HostReportedWaitMask = 0;
		uint32_t HostReportedWaitTick = 0;
		bool HasHostReportedWait = false;

		// Errors/status counters.
		bool FatalError = false;
		bool HostLost = false;
		std::string ErrorDetail;
		uint32_t BundlesSent = 0;
		uint32_t BundlesReceived = 0;
		uint32_t BundlesRejected = 0;

		// One-shot diagnostics (bounded log output).
		bool LoggedHostBuiltBundle = false;
		bool LoggedHostUdpFallbackPeer = false;
		bool LoggedClientHostUdp = false;
		bool LoggedClientUdpRx = false;
		bool LoggedClientAcceptedBundle = false;
		bool LoggedBeginSimTick = false;
		bool LoggedClientRejectTooLarge = false;
		bool LoggedClientRejectDecodeFail = false;
		bool LoggedClientRejectTypeMismatch = false;
		bool LoggedClientRejectTokenOrSource = false;
		bool LoggedClientRejectBundleDecode = false;
		bool LoggedClientRejectTickWindow = false;
		bool LoggedClientRejectNotOrdered = false;
		bool LoggedClientRejectDuplicate = false;
		bool LoggedClientRejectTickAdvanced = false;
		uint32_t ChecksumsCompared = 0;
		uint32_t ChecksumMismatches = 0;
		uint64_t LastResendSweepUs = 0;
		uint64_t LastHeartbeatSlowUs = 0;

		LocalInputProvider InputProvider;

		~Impl() {
			CloseAll();
		}

		void CloseAll() {
			for (HostPeer& peer: Clients) {
				if (peer.Conn) {
					peer.Conn->Close();
				}
			}
			Clients.clear();
			if (ClientConnection) {
				ClientConnection->Close();
				ClientConnection.reset();
			}
			ListenSocket.Close();
			UdpSocket.Close();
			UdpBound = false;
		}

		void LeaveLockstepIfActive() {
			if (LockstepModeActive) {
				LockstepModeActive = false;
				g_UInputMan.LeaveLockstepInputMode(PriorInputFrameSource);
			}
		}

		void SetFatal(const std::string& detail) {
			const bool firstFailure = !FatalError;
			if (firstFailure) {
				FatalError = true;
				ErrorDetail = detail;
				g_ConsoleMan.PrintString("NET ERROR: " + detail);
				std::cerr << "NET ERROR: " << detail << std::endl;
			}
			MatchRunning = false;
			TickInProgress = false;
			Waiting = false;
			WaitingSlotMask = 0;
			StallDeadlineExceeded = false;
			LeaveLockstepIfActive();
			if (!firstFailure) {
				return;
			}
			// Best-effort final notify so peers observe an ended match/session; transports are closed by Poll/Destroy.
			const uint64_t nowUs = NowUs();
			if (SessionMode == Mode::Host) {
				if (!DesyncPaused) {
					for (HostPeer& peer: Clients) {
						if (peer.Conn && peer.Conn->IsEstablished()) {
							peer.Conn->RequestDisconnect(0, detail);
							peer.Conn->UpdateAt(nowUs);
						}
					}
				}
			} else if (SessionMode == Mode::Client && ClientConnection) {
				if (ClientConnection->IsEstablished() || ClientConnection->GetState() == NetConnection::State::Closing) {
					ClientConnection->RequestDisconnect(0, detail);
					ClientConnection->UpdateAt(nowUs);
				}
			}
		}

		void ResetForStart() {
			ShuttingDown = false;
			FatalError = false;
			HostLost = false;
			ErrorDetail.clear();
			DesyncPaused = false;
			DesyncInfo = NetProtocol::DesyncNotice();
			MatchRunning = false;
			MatchStarted = false;
			StartActivityPending = false;
			TickInProgress = false;
			HasStartConfig = false;
			HostConfigSent = false;
			HostStartAckSent = false;
			EverEstablished = false;
			LocalSlot = 0;
			DelayTicks = NetProtocol::c_LanInputDelayTicks;
			HumanMask = 0;
			NextSimTick = 0;
			CompletedSimTicks = 0;
			NextHostBundleTick = 0;
			PendingByTick.clear();
			HostReadyBundles.clear();
			RebroadcastBundles.clear();
			LastRebroadcastUs = 0;
			ReceivedBundles.clear();
			SentFrames.clear();
			HostChecksums.clear();
			PeerChecksums.clear();
			Roster = {};
			Waiting = false;
			WaitingSlotMask = 0;
			WaitingTick = 0;
			StallDeadlineExceeded = false;
			LastSentWaitMask = 0;
			LastSentWaitTick = 0;
			LastTickWaitSentUs = 0;
			HostReportedWaitMask = 0;
			HostReportedWaitTick = 0;
			HasHostReportedWait = false;
			BundlesSent = 0;
			BundlesReceived = 0;
			BundlesRejected = 0;
			LoggedHostBuiltBundle = false;
			LoggedHostUdpFallbackPeer = false;
			LoggedClientHostUdp = false;
			LoggedClientUdpRx = false;
			LoggedClientAcceptedBundle = false;
			LoggedBeginSimTick = false;
			LoggedClientRejectTooLarge = false;
			LoggedClientRejectDecodeFail = false;
			LoggedClientRejectTypeMismatch = false;
			LoggedClientRejectTokenOrSource = false;
			LoggedClientRejectBundleDecode = false;
			LoggedClientRejectTickWindow = false;
			LoggedClientRejectNotOrdered = false;
			LoggedClientRejectDuplicate = false;
			LoggedClientRejectTickAdvanced = false;
			ChecksumsCompared = 0;
			ChecksumMismatches = 0;
			LastChecksumHash = 0;
			LastChecksumTick = 0;
			HasHighestReceivedBundleTick = false;
			HighestReceivedBundleTick = 0;
		}

		void StartHost() {
			if (!ListenSocket.Listen(Config.Port, true)) {
				SetFatal("failed to bind TCP listen socket on port " + std::to_string(Config.Port));
				return;
			}
			HostTcpPort = ListenSocket.GetLocalPort();
			if (HostTcpPort == 0) {
				SetFatal("TCP listen socket has no local port");
				return;
			}
			if (!UdpSocket.BindUdp(Config.Port, true, false)) {
				SetFatal("failed to bind UDP input socket on port " + std::to_string(Config.Port));
				return;
			}
			HostUdpPort = UdpSocket.GetLocalPort();
			if (HostUdpPort == 0) {
				SetFatal("UDP input socket has no local port");
				return;
			}
			UdpBound = true;
			LocalSlot = 0;
			LobbyDeadlineUs = NowUs() + Config.JoinTimeoutMs * 1000ULL;
			SessionState = NetProtocol::SessionState::Idle;
			AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
			Started = true;
			NetLog("host started on port " + std::to_string(Config.Port));
		}

		void StartClient() {
			if (!NetAddress::ParseHostPort(Config.JoinHostPort, Config.Port, HostTcpAddress)) {
				SetFatal("invalid -net-join address '" + Config.JoinHostPort + "'");
				return;
			}
			if (!UdpSocket.BindUdp(0, true, false)) {
				SetFatal("failed to bind client UDP input socket");
				return;
			}
			UdpBound = true;
			LocalUdpPort = UdpSocket.GetLocalPort();
			if (LocalUdpPort == 0) {
				SetFatal("client UDP input socket has no local port");
				return;
			}
			ConnectDeadlineUs = NowUs() + Config.JoinTimeoutMs * 1000ULL;
			NextConnectAttemptUs = 0;
			SessionState = NetProtocol::SessionState::Idle;
			Started = true;
			NetLog("client started for " + Config.JoinHostPort + ":" + std::to_string(Config.Port));
		}

		void AddRosterEntry(NetProtocol::RosterEntry& out, uint8_t slot, bool active, bool human, bool remote, uint8_t team, uint8_t color, const std::string& name) {
			out.Slot = slot;
			out.Active = active;
			out.Human = human;
			out.Remote = remote;
			out.Team = team;
			out.ColorIndex = color;
			std::string normalized;
			if (!NetProtocol::NormalizePlayerName(name, normalized)) {
				normalized.clear();
			}
			out.PlayerName = normalized;
		}

		bool BuildHostRosterAndConfig() {
			const uint8_t totalSlots = std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
			const uint8_t humans = std::clamp<uint8_t>(Config.Humans, 2, totalSlots);
			TotalSlots = totalSlots;
			DesiredHumans = humans;
			StartConfig = NetProtocol::StartConfigMessage();
			StartConfig.TotalSlots = totalSlots;
			StartConfig.MatchStartTick = 0;
			StartConfig.ActivityType = Config.ActivityType;
			StartConfig.ActivityName = Config.ActivityName;
			StartConfig.ScenarioName = Config.ScenarioName;
			StartConfig.ModManifestDigest = {};
			SimConfig config = SimConfig::IsAnyFrozen() ? SimConfig::GetActive() : SimConfig::CaptureFromCurrentSettings();
			config.Normalize();
			if (config.NumberOfLuaStatesOverride < 0) {
				config.NumberOfLuaStatesOverride = SimConfig::c_DeterministicLuaStateCount;
				config.Normalize();
			}
			if (!config.Validate()) {
				SetFatal("invalid host simulation config");
				return false;
			}
			StartConfig.MatchSimConfig = config;
			StartConfig.Seed = config.SeedOffset;

			uint32_t maxRtt = 0;
			uint32_t maxJitter = 0;
			bool anySample = false;
			for (const HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->HasRttSample()) {
					anySample = true;
					maxRtt = std::max(maxRtt, peer.Conn->GetRttMicroseconds());
					maxJitter = std::max(maxJitter, peer.Conn->GetJitterMicroseconds());
				}
			}
			const NetProtocol::DelayDecision decision = NetProtocol::EvaluateInputDelay(maxRtt, maxJitter, anySample);
			if (decision.Status != NetProtocol::DelayPolicyStatus::Ok) {
				SetFatal("input delay above cap (" + std::string(NetProtocol::DelayPolicyStatusName(decision.Status)) + ")");
				return false;
			}
			StartConfig.DelayTicks = decision.DelayTicks;
			DelayTicks = decision.DelayTicks;

			StartConfig.Roster.clear();
			StartConfig.Roster.reserve(totalSlots);
			for (uint8_t slot = 0; slot < totalSlots; ++slot) {
				NetProtocol::RosterEntry entry;
				if (slot < humans) {
					std::string name;
					if (slot == 0) {
						name = Config.PlayerName.empty() ? "Host" : Config.PlayerName;
					} else {
						const std::string* peerName = nullptr;
						for (const HostPeer& peer: Clients) {
							if (peer.Slot == slot && !peer.Name.empty()) {
								peerName = &peer.Name;
								break;
							}
						}
						name = peerName ? *peerName : ("Client " + std::to_string(slot + 1));
					}
					AddRosterEntry(entry, slot, true, true, slot != 0, slot, slot, name);
				} else {
					AddRosterEntry(entry, slot, true, false, false, slot, slot, "AI " + std::to_string(slot + 1));
				}
				StartConfig.Roster.push_back(entry);
			}
			if (StartConfig.Roster.size() != totalSlots) {
				SetFatal("failed to build slot roster");
				return false;
			}
			HumanMask = NetProtocol::GetHumanSlotMask(StartConfig.Roster);
			for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
				Roster[slot] = NetRosterEntry();
			}
			for (const NetProtocol::RosterEntry& entry: StartConfig.Roster) {
				NetRosterEntry& out = Roster[entry.Slot];
				out.Slot = entry.Slot;
				out.Active = entry.Active;
				out.Human = entry.Human;
				out.Remote = entry.Remote;
				out.Team = entry.Team;
				out.ColorIndex = entry.ColorIndex;
				out.PlayerName = entry.PlayerName;
			}
			return true;
		}

		bool SendStartConfigToPeers() {
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeStartConfigPayload(StartConfig, payload)) {
				SetFatal("failed to encode StartConfig");
				return false;
			}
			for (HostPeer& peer: Clients) {
				if (!peer.Conn || !peer.Conn->IsEstablished() || !peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::StartConfig), payload)) {
					SetFatal("failed to send StartConfig");
					return false;
				}
			}
			HasStartConfig = true;
			HostConfigSent = true;
			HostConfigSentUs = NowUs();
			AdvanceSessionTo(SessionState, NetProtocol::SessionState::ConfigAck);
			NetLog("host sent StartConfig");
			return true;
		}

		bool SendStartAckToPeers() {
			NetProtocol::StartAckMessage ack;
			ack.StartTick = 0;
			ack.DelayTicks = StartConfig.DelayTicks;
			ack.ActiveHumanMask = HumanMask;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeStartAckPayload(ack, payload)) {
				SetFatal("failed to encode StartAck");
				return false;
			}
			for (HostPeer& peer: Clients) {
				if (!peer.Conn || !peer.Conn->IsEstablished() || !peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::StartAck), payload)) {
					SetFatal("failed to send StartAck");
					return false;
				}
			}
			// Flush queued StartAck bytes onto the wire before tick-0 UDP bundles are broadcast.
			const uint64_t flushUs = NowUs();
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished()) {
					peer.Conn->UpdateAt(flushUs);
				}
			}
			HostStartAckSent = true;
			NetLog("host sent StartAck");
			return true;
		}

		void PrefillHostTicks(uint32_t startTick, uint8_t delay) {
			for (uint32_t tick = startTick; tick < startTick + delay; ++tick) {
				PendingTick& pending = PendingByTick[tick];
				for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
					if ((HumanMask & static_cast<uint16_t>(1U << slot)) != 0) {
						pending.Has[slot] = true;
						pending.Frames[slot].Reset();
					}
				}
			}
		}

		void StartMatchCommon(bool hostSide, uint32_t startTick, uint8_t delay, uint16_t activeHumanMask) {
			DelayTicks = delay;
			HumanMask = activeHumanMask;
			NextSimTick = startTick;
			CompletedSimTicks = startTick;
			HostReadyBundles.clear();
			SentFrames.clear();
			for (auto it = ReceivedBundles.begin(); it != ReceivedBundles.end();) {
				if (it->first < startTick) {
					it = ReceivedBundles.erase(it);
				} else {
					++it;
				}
			}
			HostChecksums.clear();
			PeerChecksums.clear();
			TickInProgress = false;
			MatchRunning = true;
			MatchStarted = true;
			DesyncPaused = false;
			DesyncInfo = NetProtocol::DesyncNotice();
			StartActivityPending = true;
			Waiting = false;
			WaitingSlotMask = 0;
			WaitingTick = startTick;
			StallDeadlineExceeded = false;
			WaitStartUs = NowUs();
			LastSentWaitMask = 0;
			LastSentWaitTick = 0;
			LastTickWaitSentUs = 0;
			HasHostReportedWait = false;
			HostReportedWaitMask = 0;
			HostReportedWaitTick = 0;
			AdvanceSessionTo(SessionState, NetProtocol::SessionState::Started);
			NetLog(std::string(hostSide ? "host" : "client") + " StartMatchCommon startTick=" + std::to_string(startTick) + " delay=" + std::to_string(static_cast<int>(delay)) + " humanMask=" + std::to_string(activeHumanMask));
			PriorInputFrameSource = g_UInputMan.GetInputFrameSource();
			LockstepModeActive = true;
			// Enable hardware-capture mode before switching frame source so SDL gamepads stay open for local capture.
			g_UInputMan.SetLockstepHardwareCapture(!InputProvider);
			g_UInputMan.SetInputFrameSource(UInputMan::InputFrameSource::InjectedFrames);
			g_UInputMan.ResetLockstepInputState(startTick);
			RebroadcastBundles.clear();
			LastRebroadcastUs = NowUs();
			if (hostSide) {
				NextHostBundleTick = startTick;
				PrefillHostTicks(startTick, delay);
				TryBuildHostBundles();
			}
		}

		void BroadcastBundle(const NetProtocol::InputBundle& bundle) {
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeInputBundlePayload(bundle, payload)) {
				SetFatal("failed to encode ordered input bundle");
				return;
			}
			for (HostPeer& peer: Clients) {
				if (!peer.Conn || !peer.Conn->IsEstablished() || !peer.UdpPeer.IsValid()) {
					if (!peer.LoggedBroadcastSkip) {
						peer.LoggedBroadcastSkip = true;
						const char* reason = !peer.Conn ? "noConn" : (!peer.Conn->IsEstablished() ? "notEstablished" : "invalidUdpPeer");
						NetLog("host broadcast skip tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " reason=" + reason);
					}
					continue;
				}
				std::vector<uint8_t> packet;
				if (!NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), peer.Conn->GetSessionToken(), payload.data(), payload.size(), packet)) {
					if (!peer.LoggedBroadcastEncodeFail) {
						peer.LoggedBroadcastEncodeFail = true;
						NetLog("host broadcast encodeFail tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " bytes=" + std::to_string(payload.size()));
					}
					continue;
				}
				size_t sent = 0;
				const NetSocket::IoStatus status = UdpSocket.SendTo(packet.data(), packet.size(), peer.UdpPeer, sent);
				const bool failed = status != NetSocket::IoStatus::Ok || sent != packet.size();
				const bool firstAttempt = !peer.LoggedBroadcastAttempt;
				peer.LoggedBroadcastAttempt = true;
				if (firstAttempt) {
					NetLog("host broadcast tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " bytes=" + std::to_string(packet.size()) + " status=" + IoStatusName(status) + " sent=" + std::to_string(sent));
				}
				if (failed) {
					const int statusCode = static_cast<int>(status);
					if (!peer.HasLoggedBroadcastFailure || peer.LastBroadcastFailureStatus != statusCode || peer.LastBroadcastFailureSent != sent) {
						if (!firstAttempt) {
							NetLog("host broadcast failure tick=" + std::to_string(bundle.Tick) + " slot=" + FormatSlot(peer.Slot) + " status=" + IoStatusName(status) + " sent=" + std::to_string(sent));
						}
						peer.HasLoggedBroadcastFailure = true;
						peer.LastBroadcastFailureStatus = statusCode;
						peer.LastBroadcastFailureSent = sent;
					}
				} else {
					++BundlesSent;
				}
			}
		}

		void TryBuildHostBundles() {
			if (!MatchRunning || DesyncPaused || FatalError || SessionMode != Mode::Host || HumanMask == 0) {
				return;
			}
			for (;;) {
				auto it = PendingByTick.find(NextHostBundleTick);
				if (it == PendingByTick.end()) {
					return;
				}
				for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
					if ((HumanMask & static_cast<uint16_t>(1U << slot)) != 0 && !it->second.Has[slot]) {
						return;
					}
				}
				NetProtocol::InputBundle bundle;
				bundle.Tick = NextHostBundleTick;
				bundle.SlotMask = HumanMask;
				for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
					if ((HumanMask & static_cast<uint16_t>(1U << slot)) != 0) {
						bundle.Frames[slot] = it->second.Frames[slot];
					}
				}
				if (!LoggedHostBuiltBundle) {
					LoggedHostBuiltBundle = true;
					NetLog("host built bundle tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)) + " frames=" + std::to_string(static_cast<unsigned>(NetProtocol::GetInputBundleFrameCount(bundle))));
				}
				const uint32_t builtTick = NextHostBundleTick;
				HostReadyBundles[builtTick] = bundle;
				RebroadcastBundles[builtTick] = bundle;
				BroadcastBundle(bundle);
				PendingByTick.erase(it);
				++NextHostBundleTick;
				// Bound the resend cache to the last ~8 built ticks (never re-adds consumed ticks to HostReadyBundles).
				while (!RebroadcastBundles.empty() && RebroadcastBundles.begin()->first + 8 < NextHostBundleTick) {
					RebroadcastBundles.erase(RebroadcastBundles.begin());
				}
				// A fatal/desync raised while broadcasting must stop building further ticks immediately.
				if (FatalError || DesyncPaused || !MatchRunning) {
					return;
				}
			}
		}

		void RebroadcastHostBundles(uint64_t nowUs) {
			if (!MatchRunning || DesyncPaused || FatalError || SessionMode != Mode::Host) {
				return;
			}
			if (nowUs < LastRebroadcastUs || nowUs - LastRebroadcastUs < 100000ULL) {
				return;
			}
			bool anyEstablishedPeer = false;
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && peer.Conn->GetState() == NetConnection::State::Established && peer.UdpPeer.IsValid()) {
					anyEstablishedPeer = true;
					break;
				}
			}
			if (!anyEstablishedPeer || RebroadcastBundles.empty()) {
				return;
			}
			LastRebroadcastUs = nowUs;
			const uint32_t minTick = NextHostBundleTick > 8 ? NextHostBundleTick - 8 : 0;
			for (auto it = RebroadcastBundles.lower_bound(minTick); it != RebroadcastBundles.end(); ++it) {
				BroadcastBundle(it->second);
			}
		}

		void SendTickWaitToClients(uint32_t tick, uint16_t mask) {
			if (SessionMode != Mode::Host) {
				return;
			}
			NetProtocol::TickWaitMessage wait;
			wait.Tick = tick;
			wait.WaitingSlotMask = mask;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeTickWaitPayload(wait, payload)) {
				return;
			}
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished()) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::TickWait), payload);
				}
			}
			LastSentWaitMask = mask;
			LastSentWaitTick = tick;
			LastTickWaitSentUs = NowUs();
		}

		void UpdateHostWaiting(uint64_t nowUs) {
			if (!MatchRunning || DesyncPaused || TickInProgress || SessionMode != Mode::Host) {
				Waiting = false;
				WaitingSlotMask = 0;
				return;
			}
			TryBuildHostBundles();
			if (HostReadyBundles.find(NextSimTick) != HostReadyBundles.end()) {
				Waiting = false;
				WaitingSlotMask = 0;
				if (LastSentWaitMask != 0) {
					SendTickWaitToClients(NextSimTick, 0);
				}
				WaitStartUs = nowUs;
				StallDeadlineExceeded = false;
				return;
			}
			uint16_t missing = HumanMask;
			auto it = PendingByTick.find(NextSimTick);
			if (it != PendingByTick.end()) {
				for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
					if ((missing & static_cast<uint16_t>(1U << slot)) != 0 && it->second.Has[slot]) {
						missing &= static_cast<uint16_t>(~(1U << slot));
					}
				}
			}
			if (missing == 0) {
				// All frames exist but no bundle was built (should be built by TryBuildHostBundles).
				TryBuildHostBundles();
				if (HostReadyBundles.find(NextSimTick) != HostReadyBundles.end()) {
					Waiting = false;
					WaitingSlotMask = 0;
					if (LastSentWaitMask != 0) {
						SendTickWaitToClients(NextSimTick, 0);
					}
					return;
				}
			}
			if (!Waiting || WaitingTick != NextSimTick) {
				WaitStartUs = nowUs;
				StallDeadlineExceeded = false;
			}
			Waiting = true;
			WaitingTick = NextSimTick;
			WaitingSlotMask = missing;
			if (missing != LastSentWaitMask || LastSentWaitTick != NextSimTick || (nowUs >= LastTickWaitSentUs && nowUs - LastTickWaitSentUs > 500000ULL)) {
				SendTickWaitToClients(NextSimTick, missing);
			}
			if (nowUs >= WaitStartUs && nowUs - WaitStartUs > static_cast<uint64_t>(NetProtocol::c_MaxStallWaitMs) * 1000ULL) {
				StallDeadlineExceeded = true;
			}
		}

		void UpdateClientWaiting(uint64_t nowUs) {
			if (!MatchRunning || DesyncPaused || TickInProgress || SessionMode != Mode::Client) {
				Waiting = false;
				WaitingSlotMask = 0;
				return;
			}
			if (ReceivedBundles.find(NextSimTick) != ReceivedBundles.end()) {
				Waiting = false;
				WaitingSlotMask = 0;
				WaitStartUs = nowUs;
				StallDeadlineExceeded = false;
				return;
			}
			if (!Waiting || WaitingTick != NextSimTick) {
				WaitStartUs = nowUs;
				StallDeadlineExceeded = false;
			}
			Waiting = true;
			WaitingTick = NextSimTick;
			WaitingSlotMask = (HasHostReportedWait && HostReportedWaitTick == NextSimTick) ? HostReportedWaitMask : 0;
			if (nowUs >= WaitStartUs && nowUs - WaitStartUs > static_cast<uint64_t>(NetProtocol::c_MaxStallWaitMs) * 1000ULL) {
				StallDeadlineExceeded = true;
			}
		}

		void SendClientFrameToHost(uint32_t tick, const PlayerInputFrame& frame, uint64_t nowUs) {
			if (SessionMode != Mode::Client || !ClientConnection || !ClientConnection->IsEstablished() || !UdpBound || !HostUdpAddressValid) {
				return;
			}
			NetProtocol::InputBundle bundle;
			bundle.Tick = tick;
			bundle.SlotMask = static_cast<uint16_t>(1U << LocalSlot);
			bundle.Frames[LocalSlot] = frame;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeInputBundlePayload(bundle, payload)) {
				return;
			}
			std::vector<uint8_t> packet;
			if (!NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), ClientConnection->GetSessionToken(), payload.data(), payload.size(), packet)) {
				return;
			}
			size_t sent = 0;
			UdpSocket.SendTo(packet.data(), packet.size(), HostUdpAddress, sent);
			SentClientFrame stored;
			stored.Frame = frame;
			stored.LastSentUs = nowUs;
			SentFrames[tick] = stored;
		}

		void ResendClientFrames(uint64_t nowUs) {
			if (SessionMode != Mode::Client || !MatchRunning || DesyncPaused) {
				return;
			}
			for (auto it = SentFrames.begin(); it != SentFrames.end();) {
				if (it->first < NextSimTick || (HasHighestReceivedBundleTick && it->first <= HighestReceivedBundleTick)) {
					it = SentFrames.erase(it);
					continue;
				}
				if (nowUs >= it->second.LastSentUs && nowUs - it->second.LastSentUs >= 100000ULL) {
					if (!ClientConnection || !ClientConnection->IsEstablished() || !UdpBound || !HostUdpAddressValid) {
						break;
					}
					NetProtocol::InputBundle bundle;
					bundle.Tick = it->first;
					bundle.SlotMask = static_cast<uint16_t>(1U << LocalSlot);
					bundle.Frames[LocalSlot] = it->second.Frame;
					std::vector<uint8_t> payload;
					if (NetProtocol::EncodeInputBundlePayload(bundle, payload)) {
						std::vector<uint8_t> packet;
						if (NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket), ClientConnection->GetSessionToken(), payload.data(), payload.size(), packet)) {
							size_t sent = 0;
							UdpSocket.SendTo(packet.data(), packet.size(), HostUdpAddress, sent);
						}
					}
					it->second.LastSentUs = nowUs;
				}
				++it;
			}
			const uint32_t maxTick = NextSimTick + static_cast<uint32_t>(DelayTicks) + NetProtocol::c_MaxInputBundleLookaheadTicks * 2;
			while (!SentFrames.empty() && SentFrames.rbegin()->first > maxTick) {
				SentFrames.erase(std::prev(SentFrames.end()));
			}
		}

		void HandleHostControlMessage(HostPeer& peer, uint16_t type, const std::vector<uint8_t>& payload) {
			const std::span<const uint8_t> bytes = AsBytes(payload);
			switch (static_cast<NetProtocol::MessageType>(type)) {
				case NetProtocol::MessageType::StartReady: {
					NetProtocol::StartReadyMessage ready;
					if (!NetProtocol::DecodeStartReadyPayload(bytes, ready) || ready.Slot != peer.Slot || !HostConfigSent) {
						SetFatal("invalid StartReady from peer");
						return;
					}
					if (!peer.UdpPeer.IsValid()) {
						peer.UdpPeer = NetAddress::FromNetworkOrder(peer.TcpPeer.IPv4NetworkOrder, ready.UdpPort);
					}
					if (!peer.LoggedUdpPeer) {
						peer.LoggedUdpPeer = true;
						NetLog("host peer slot " + FormatSlot(peer.Slot) + " udpPeer " + FormatAddress(peer.UdpPeer) + " tcpIp " + FormatIPv4(peer.TcpPeer.IPv4NetworkOrder));
					}
					peer.Ready = true;
					NetLog("host received StartReady slot " + FormatSlot(peer.Slot));
					return;
				}
				case NetProtocol::MessageType::ChecksumReport: {
					NetProtocol::ChecksumReportMessage report;
					if (!NetProtocol::DecodeChecksumReportPayload(bytes, report) || report.Slot != peer.Slot) {
						SetFatal("invalid ChecksumReport from peer");
						return;
					}
					if (!MatchRunning) {
						return;
					}
					ReceivedPeerChecksum(peer.Slot, report.Tick, report.Hash);
					return;
				}
				case NetProtocol::MessageType::DesyncReport: {
					NetProtocol::DesyncNotice notice;
					if (!NetProtocol::DecodeDesyncNoticePayload(bytes, notice)) {
						SetFatal("invalid DesyncReport from peer");
						return;
					}
					if (!MatchRunning || DesyncPaused) {
						return;
					}
					if (notice.ReporterSlot != peer.Slot || notice.OffendingSlot >= TotalSlots || notice.OffendingSlot >= NetProtocol::c_MaxPlayers) {
						return;
					}
					if (notice.Tick == 0 || (notice.Tick % NetProtocol::c_ChecksumIntervalTicks) != 0 || notice.HostHash == notice.PeerHash) {
						return;
					}
					const auto hostIt = HostChecksums.find(notice.Tick);
					if (hostIt == HostChecksums.end() || hostIt->second != notice.HostHash) {
						return;
					}
					const NetProtocol::RosterEntry* offendingEntry = nullptr;
					for (const NetProtocol::RosterEntry& entry: StartConfig.Roster) {
						if (entry.Slot == notice.OffendingSlot) {
							offendingEntry = &entry;
							break;
						}
					}
					if (offendingEntry == nullptr || !offendingEntry->Active) {
						return;
					}
					TriggerDesync(notice, true);
					return;
				}
				default:
					SetFatal("unexpected control message from client");
					return;
			}
		}

		void ReceivedPeerChecksum(uint8_t slot, uint32_t checksumTick, uint64_t peerHash) {
			if (slot >= TotalSlots || slot >= NetProtocol::c_MaxPlayers || (HumanMask & static_cast<uint16_t>(1U << slot)) == 0) {
				return;
			}
			if (!NetProtocol::IsChecksumTickInWindow(checksumTick, CompletedSimTicks)) {
				return;
			}
			// Never accept reports for checksum boundaries that have already been pruned.
			if (!HostChecksums.empty() && checksumTick < HostChecksums.begin()->first) {
				return;
			}
			auto hostIt = HostChecksums.find(checksumTick);
			if (hostIt == HostChecksums.end()) {
				auto& slots = PeerChecksums[checksumTick];
				if (slots.size() >= NetProtocol::c_MaxPlayers && slots.find(slot) == slots.end()) {
					return;
				}
				slots[slot] = peerHash;
				while (PeerChecksums.size() > 4) {
					PeerChecksums.erase(PeerChecksums.begin());
				}
				return;
			}
			EvaluatePeerChecksum(slot, checksumTick, hostIt->second, peerHash);
		}

		void EvaluatePeerChecksum(uint8_t slot, uint32_t checksumTick, uint64_t hostHash, uint64_t peerHash) {
			NetProtocol::ChecksumComparison comparison;
			++ChecksumsCompared;
			if (NetProtocol::CompareChecksumReports(checksumTick, slot, hostHash, peerHash, comparison)) {
				return;
			}
			++ChecksumMismatches;
			NetProtocol::DesyncNotice notice;
			const NetProtocol::DesyncAction action = NetProtocol::EvaluateDesyncPause(checksumTick, hostHash, LocalSlot, slot, peerHash, DesyncPaused, notice);
			if (action == NetProtocol::DesyncAction::Pause) {
				TriggerDesync(notice, true);
			}
		}

		void HandleHostChecksumComputed(uint32_t checksumTick, uint64_t hostHash) {
			HostChecksums[checksumTick] = hostHash;
			LastChecksumHash = hostHash;
			LastChecksumTick = checksumTick;
			auto peerIt = PeerChecksums.find(checksumTick);
			if (peerIt != PeerChecksums.end()) {
				for (const auto& [slot, peerHash]: peerIt->second) {
					if (!DesyncPaused) {
						EvaluatePeerChecksum(slot, checksumTick, hostHash, peerHash);
					}
				}
				PeerChecksums.erase(peerIt);
			}
			// Keep the last two checksum boundaries (current and previous) per NET-PROTOCOL.md Section 8.4.
			if (checksumTick > NetProtocol::c_ChecksumIntervalTicks) {
				const uint32_t keepFrom = checksumTick - NetProtocol::c_ChecksumIntervalTicks;
				HostChecksums.erase(HostChecksums.begin(), HostChecksums.lower_bound(keepFrom));
				PeerChecksums.erase(PeerChecksums.begin(), PeerChecksums.lower_bound(keepFrom));
			}
		}

		void TriggerDesync(const NetProtocol::DesyncNotice& notice, bool broadcastFromHost) {
			if (DesyncPaused) {
				return;
			}
			DesyncPaused = true;
			DesyncInfo = notice;
			TickInProgress = false;
			Waiting = false;
			WaitingSlotMask = 0;
			MatchRunning = false;
			SetFatal("desync at tick " + std::to_string(notice.Tick) + " slot " + std::to_string(static_cast<int>(notice.OffendingSlot)) + " host=" + std::to_string(notice.HostHash) + " peer=" + std::to_string(notice.PeerHash));
			if (broadcastFromHost && SessionMode == Mode::Host) {
				std::vector<uint8_t> payload;
				if (NetProtocol::EncodeDesyncNoticePayload(notice, payload)) {
					for (HostPeer& peer: Clients) {
						if (peer.Conn && peer.Conn->IsEstablished()) {
							peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::DesyncPause), payload);
						}
					}
					const uint64_t flushUs = NowUs();
					for (HostPeer& peer: Clients) {
						if (peer.Conn && peer.Conn->IsEstablished()) {
							peer.Conn->UpdateAt(flushUs);
						}
					}
				}
			}
		}

		void HandleClientControlMessage(uint16_t type, const std::vector<uint8_t>& payload) {
			const std::span<const uint8_t> bytes = AsBytes(payload);
			switch (static_cast<NetProtocol::MessageType>(type)) {
				case NetProtocol::MessageType::StartConfig: {
					NetProtocol::StartConfigMessage config;
					if (!NetProtocol::DecodeStartConfigPayload(bytes, config)) {
						SetFatal("invalid StartConfig from host");
						return;
					}
					if (HasStartConfig) {
						SetFatal("duplicate StartConfig from host");
						return;
					}
					if (config.ActivityType != Config.ActivityType || config.ActivityName != Config.ActivityName || config.ScenarioName != Config.ScenarioName) {
						SetFatal("StartConfig activity/scenario mismatch");
						return;
					}
					if (LocalSlot >= config.TotalSlots) {
						SetFatal("assigned slot outside roster");
						return;
					}
					bool localSlotHuman = false;
					for (const NetProtocol::RosterEntry& entry: config.Roster) {
						if (entry.Slot == LocalSlot && entry.Active && entry.Human && entry.Remote) {
							localSlotHuman = true;
						}
					}
					if (!localSlotHuman) {
						SetFatal("local slot missing from host roster");
						return;
					}
					if (SimConfig::IsLaunchPrepared() && SimConfig::GetActive().SeedOffset != config.Seed) {
						const uint32_t localSeed = SimConfig::GetActive().SeedOffset;
						SetFatal("host seed " + std::to_string(config.Seed) + " != local launch seed " + std::to_string(localSeed) + "; launch all peers with the same -seed");
						return;
					}
					StartConfig = config;
					HasStartConfig = true;
					NetLog("client received StartConfig");
					TotalSlots = config.TotalSlots;
					DelayTicks = config.DelayTicks;
					HumanMask = NetProtocol::GetHumanSlotMask(config.Roster);
					for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
						Roster[slot] = NetRosterEntry();
					}
					for (const NetProtocol::RosterEntry& entry: config.Roster) {
						NetRosterEntry& out = Roster[entry.Slot];
						out.Slot = entry.Slot;
						out.Active = entry.Active;
						out.Human = entry.Human;
						out.Remote = entry.Remote;
						out.Team = entry.Team;
						out.ColorIndex = entry.ColorIndex;
						out.PlayerName = entry.PlayerName;
					}
					if (!SimConfig::FreezeForMatch(config.MatchSimConfig)) {
						SetFatal("failed to freeze host SimConfig");
						return;
					}
					AdvanceSessionTo(SessionState, NetProtocol::SessionState::ConfigAck);
					NetProtocol::StartReadyMessage ready;
					ready.Slot = LocalSlot;
					ready.UdpPort = LocalUdpPort;
					std::vector<uint8_t> readyPayload;
					if (!NetProtocol::EncodeStartReadyPayload(ready, readyPayload) || !ClientConnection || !ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::StartReady), readyPayload)) {
						SetFatal("failed to send StartReady");
						return;
					}
					AdvanceSessionTo(SessionState, NetProtocol::SessionState::Ready);
					NetLog("client sent StartReady");
					return;
				}
				case NetProtocol::MessageType::StartAck: {
					NetProtocol::StartAckMessage ack;
					if (!NetProtocol::DecodeStartAckPayload(bytes, ack)) {
						SetFatal("invalid StartAck from host");
						return;
					}
					if (!HasStartConfig || MatchStarted) {
						SetFatal("unexpected StartAck from host");
						return;
					}
					if (ack.DelayTicks != StartConfig.DelayTicks || ack.ActiveHumanMask != HumanMask || ack.StartTick != StartConfig.MatchStartTick) {
						SetFatal("StartAck does not match StartConfig");
						return;
					}
					NetLog("client received StartAck");
					StartMatchCommon(false, ack.StartTick, ack.DelayTicks, ack.ActiveHumanMask);
					return;
				}
				case NetProtocol::MessageType::DesyncPause: {
					NetProtocol::DesyncNotice notice;
					if (!NetProtocol::DecodeDesyncNoticePayload(bytes, notice)) {
						SetFatal("invalid DesyncPause from host");
						return;
					}
					DesyncPaused = true;
					DesyncInfo = notice;
					TickInProgress = false;
					Waiting = false;
					WaitingSlotMask = 0;
					MatchRunning = false;
					SetFatal("desync at tick " + std::to_string(notice.Tick) + " slot " + std::to_string(static_cast<int>(notice.OffendingSlot)) + " host=" + std::to_string(notice.HostHash) + " peer=" + std::to_string(notice.PeerHash));
					return;
				}
				case NetProtocol::MessageType::TickWait: {
					NetProtocol::TickWaitMessage wait;
					if (!NetProtocol::DecodeTickWaitPayload(bytes, wait)) {
						SetFatal("invalid TickWait from host");
						return;
					}
					if (wait.Tick >= NextSimTick || !MatchRunning) {
						HostReportedWaitTick = wait.Tick;
						HostReportedWaitMask = wait.WaitingSlotMask;
						HasHostReportedWait = true;
					}
					return;
				}
				default:
					SetFatal("unexpected control message from host");
					return;
			}
		}

		void PollHost(uint64_t nowUs) {
			// Drop closed non-established pending connections before accepting replacements so slots are not duplicated.
			// In the lobby phase (before StartConfig is sent) closed established peers are also dropped so their slot can be reused.
			if (!MatchStarted) {
				for (auto it = Clients.begin(); it != Clients.end();) {
					if ((!it->Conn || IsClosedConnectionState(it->Conn->GetState())) && (!it->Established || !HostConfigSent)) {
						it = Clients.erase(it);
					} else {
						++it;
					}
				}
			}
			// Accept new TCP connections while expected human peers remain (never accept during fatal/desync).
			if (!FatalError && !DesyncPaused) {
				for (;;) {
					NetAddress peerAddress;
					std::unique_ptr<NetSocket> accepted = ListenSocket.Accept(&peerAddress);
					if (!accepted) {
						break;
					}
					if (Clients.size() >= static_cast<size_t>(DesiredHumans - 1)) {
						accepted->Close();
						continue;
					}
					uint8_t slot = 0;
					for (uint8_t candidate = 1; candidate < DesiredHumans && candidate < NetProtocol::c_MaxPlayers; ++candidate) {
						bool used = false;
						for (const HostPeer& existing: Clients) {
							if (existing.Slot == candidate) {
								used = true;
								break;
							}
						}
						if (!used) {
							slot = candidate;
							break;
						}
					}
					if (slot == 0) {
						accepted->Close();
						continue;
					}
					HostPeer peer;
					peer.Slot = slot;
					peer.TcpPeer = peerAddress;
					peer.Conn = std::make_unique<NetConnection>();
					peer.Conn->SetHeartbeatIntervalMs(100);
					peer.Conn->SetHeartbeatTimeoutMs(15000);
					peer.Conn->AttachAcceptedSocket(std::move(accepted), peerAddress);
					NetProtocol::AdmissionPolicy policy;
					policy.GameVersion = c_VersionString;
					policy.ActivityName = Config.ActivityName;
					policy.ScenarioName = Config.ScenarioName;
					policy.ModManifestDigest = {};
					policy.CurrentPlayerCount = static_cast<uint8_t>(1 + Clients.size());
					policy.MaxPlayers = DesiredHumans;
					const uint32_t token = NextSessionToken++;
					if (NextSessionToken == 0) {
						NextSessionToken = 1;
					}
					const uint64_t nonce = NextHostNonce + static_cast<uint64_t>(token);
					peer.Conn->ConfigureHostHandshake(policy, slot, token, HostUdpPort, nonce);
					if (!peer.TcpPeer.IsValid()) {
						peer.TcpPeer = peer.Conn->GetRemoteAddress();
					}
					Clients.push_back(std::move(peer));
				}
			}

			// Update peers and process control messages.
			for (size_t index = 0; index < Clients.size();) {
				HostPeer& peer = Clients[index];
				if (peer.Conn) {
					peer.Conn->UpdateAt(nowUs);
					if (peer.Conn->IsEstablished()) {
						if (!peer.Established) {
							NetLog("host handshake established slot " + FormatSlot(peer.Slot));
						}
						peer.Established = true;
						EverEstablished = true;
						if (peer.Name.empty()) {
							peer.Name = peer.Conn->GetRemotePlayerName();
						}
					}
					uint16_t messageType = 0;
					std::vector<uint8_t> payload;
					while (peer.Conn && peer.Conn->PopMessage(messageType, payload)) {
						if (!FatalError) {
							HandleHostControlMessage(peer, messageType, payload);
						}
					}
				}
				const bool closed = !peer.Conn || IsClosedConnectionState(peer.Conn->GetState());
				if (closed && !MatchStarted) {
					// Lobby phase (!HostConfigSent): a closed peer (established or not) is simply removed and its slot freed.
					// Once StartConfig has been sent (start barrier begun), an established peer disconnect stays fatal.
					if (peer.Established && HostConfigSent) {
						SetFatal("peer disconnected before match start");
					} else {
						if (peer.Established) {
							NetLog("host removed closed lobby peer slot " + FormatSlot(peer.Slot));
						}
						Clients.erase(Clients.begin() + static_cast<std::ptrdiff_t>(index));
						continue;
					}
				}
				++index;
			}

			if (FatalError || DesyncPaused) {
				return;
			}

			if (!HostConfigSent) {
				if (nowUs > LobbyDeadlineUs) {
					SetFatal("lobby join timeout waiting for peers");
					return;
				}
				bool allReady = Clients.size() == static_cast<size_t>(DesiredHumans - 1);
				for (const HostPeer& peer: Clients) {
					if (!peer.Established) {
						allReady = false;
					}
				}
				if (allReady && !BuildHostRosterAndConfig()) {
					return;
				}
				if (allReady && !SendStartConfigToPeers()) {
					return;
				}
			}

			if (HostConfigSent && !HostStartAckSent) {
				if (nowUs >= HostConfigSentUs && nowUs - HostConfigSentUs > Config.JoinTimeoutMs * 1000ULL) {
					SetFatal("start ready timeout waiting for peers");
					return;
				}
				bool allReady = !Clients.empty();
				for (const HostPeer& peer: Clients) {
					if (!peer.Ready) {
						allReady = false;
					}
				}
				if (allReady) {
					if (!SimConfig::FreezeForMatch(StartConfig.MatchSimConfig)) {
						SetFatal("failed to freeze host SimConfig");
						return;
					}
					AdvanceSessionTo(SessionState, NetProtocol::SessionState::Ready);
					if (!SendStartAckToPeers()) {
						return;
					}
					StartMatchCommon(true, 0, StartConfig.DelayTicks, HumanMask);
				}
				return;
			}

			if (!MatchRunning) {
				return;
			}

			// Receive client single-slot UDP bundles.
			uint8_t buffer[2048];
			for (;;) {
				NetAddress source;
				size_t received = 0;
				const NetSocket::IoStatus status = UdpSocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
				if (status == NetSocket::IoStatus::WouldBlock) {
					break;
				}
				if (status != NetSocket::IoStatus::Ok) {
					break;
				}
				NetProtocol::UdpHeader header;
				const uint8_t* payloadPtr = nullptr;
				size_t payloadSize = 0;
				if (received > NetProtocol::c_MaxUdpPacketBytes || !NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPtr, payloadSize) || header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket)) {
					++BundlesRejected;
					continue;
				}
				HostPeer* matchedPeer = nullptr;
				for (HostPeer& peer: Clients) {
					if (peer.Conn && peer.Conn->IsEstablished() && peer.Conn->GetSessionToken() == header.SessionToken && peer.TcpPeer.IsValid() && source.IPv4NetworkOrder == peer.TcpPeer.IPv4NetworkOrder) {
						matchedPeer = &peer;
						break;
					}
				}
				if (!matchedPeer) {
					++BundlesRejected;
					continue;
				}
				if (matchedPeer->UdpPeer.IsValid() && source != matchedPeer->UdpPeer) {
					++BundlesRejected;
					continue;
				}
				if (!matchedPeer->UdpPeer.IsValid()) {
					matchedPeer->UdpPeer = source;
					if (!LoggedHostUdpFallbackPeer) {
						LoggedHostUdpFallbackPeer = true;
						NetLog("host peer slot " + FormatSlot(matchedPeer->Slot) + " udpPeer " + FormatAddress(matchedPeer->UdpPeer) + " fromSource");
					}
				}
				NetProtocol::InputBundle bundle;
				if (!NetProtocol::DecodeInputBundlePayload(std::span<const uint8_t>(payloadPtr, payloadSize), bundle)) {
					++BundlesRejected;
					continue;
				}
				const uint32_t minTick = NextHostBundleTick;
				const uint32_t maxTick = NextSimTick + static_cast<uint32_t>(DelayTicks) + NetProtocol::c_MaxInputBundleLookaheadTicks;
				NetProtocol::InputBundleRejectReason reason = NetProtocol::InputBundleRejectReason::None;
				if (!NetProtocol::ValidateInputBundleFromPeer(bundle, matchedPeer->Slot, HumanMask, minTick, maxTick, reason)) {
					++BundlesRejected;
					continue;
				}
				PendingTick& pending = PendingByTick[bundle.Tick];
				if (pending.Has[matchedPeer->Slot]) {
					++BundlesRejected;
					continue;
				}
				pending.Has[matchedPeer->Slot] = true;
				pending.Frames[matchedPeer->Slot] = bundle.Frames[matchedPeer->Slot];
				++BundlesReceived;
				TryBuildHostBundles();
			}

			UpdateHostWaiting(nowUs);
			RebroadcastHostBundles(nowUs);
		}

		void PollClient(uint64_t nowUs) {
			if (!ClientConnection) {
				if (nowUs < NextConnectAttemptUs) {
					return;
				}
				if (nowUs > ConnectDeadlineUs) {
					SetFatal("join timeout connecting to host");
					return;
				}
				NextConnectAttemptUs = nowUs + 200000ULL;
				auto connection = std::make_unique<NetConnection>();
				connection->SetHeartbeatIntervalMs(100);
				connection->SetHeartbeatTimeoutMs(15000);
				if (!connection->Connect(HostTcpAddress, 500)) {
					return;
				}
				NetProtocol::HandshakeRequest request;
				request.Magic = NetProtocol::c_ProtocolMagic;
				request.ProtocolVersion = NetProtocol::c_ProtocolVersion;
				request.GameVersion = c_VersionString;
				request.ActivityName = Config.ActivityName;
				request.ScenarioName = Config.ScenarioName;
				request.PlayerName = Config.PlayerName.empty() ? "Client" : Config.PlayerName;
				request.ModManifestDigest = {};
				request.ClientNonce = ClientNonce++;
				if (!connection->SendHandshakeRequest(request)) {
					return;
				}
				ClientConnection = std::move(connection);
			}

			ClientConnection->UpdateAt(nowUs);

			if (ClientConnection->IsEstablished() && !EverEstablished) {
				EverEstablished = true;
				LocalSlot = ClientConnection->GetAssignedSlot();
				HostUdpAddress = NetAddress::FromNetworkOrder(ClientConnection->GetRemoteAddress().IPv4NetworkOrder, ClientConnection->GetUdpPort());
				HostUdpAddressValid = HostUdpAddress.IsValid();
				if (!LoggedClientHostUdp) {
					LoggedClientHostUdp = true;
					NetLog("client hostUdp " + FormatAddress(HostUdpAddress) + " localUdpPort=" + std::to_string(LocalUdpPort));
				}
				if (!HostUdpAddressValid) {
					SetFatal("host UDP endpoint is invalid");
					return;
				}
				AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
				NetLog("client handshake established slot " + FormatSlot(LocalSlot));
			}

			uint16_t messageType = 0;
			std::vector<uint8_t> payload;
			while (ClientConnection && ClientConnection->PopMessage(messageType, payload)) {
				if (!FatalError) {
					HandleClientControlMessage(messageType, payload);
				}
			}

			const NetConnection::State state = ClientConnection->GetState();
			if (IsClosedConnectionState(state)) {
				if (FatalError) {
					// A fatal/desync path initiated the close; keep its error/overlay classification.
					return;
				}
				if (ClientConnection->HasReject()) {
					SetFatal(std::string("host rejected connection: ") + NetProtocol::HandshakeRejectReasonName(ClientConnection->GetRejectReason()) + " " + ClientConnection->GetRejectDetail());
				} else if (EverEstablished && MatchStarted && !ShuttingDown) {
					HostLost = true;
					MatchRunning = false;
					TickInProgress = false;
					SetFatal("host lost - match ended");
				} else if (!EverEstablished && nowUs <= ConnectDeadlineUs) {
					ClientConnection.reset();
					return;
				} else {
					SetFatal("connection to host closed");
				}
				return;
			}

			if (FatalError || DesyncPaused) {
				return;
			}

			if (!HasStartConfig) {
				if (nowUs > ConnectDeadlineUs) {
					SetFatal("start timeout waiting for StartConfig");
				}
				return;
			}

			// Receive ordered bundles from host (may arrive before or after StartAck).
			uint8_t buffer[2048];
			for (;;) {
				NetAddress source;
				size_t received = 0;
				const NetSocket::IoStatus status = UdpSocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
				if (status == NetSocket::IoStatus::WouldBlock) {
					break;
				}
				if (status != NetSocket::IoStatus::Ok) {
					break;
				}
				NetProtocol::UdpHeader header;
				const uint8_t* payloadPtr = nullptr;
				size_t payloadSize = 0;
				const bool tooLarge = received > NetProtocol::c_MaxUdpPacketBytes;
				const bool decoded = !tooLarge && NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPtr, payloadSize);
				const bool typeOk = decoded && header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket);
				const bool tokenMatch = decoded && ClientConnection && header.SessionToken == ClientConnection->GetSessionToken();
				const bool sourceMatch = decoded && source == HostUdpAddress;
				if (!LoggedClientUdpRx) {
					LoggedClientUdpRx = true;
					NetLog("client udp rx bytes=" + std::to_string(received) + " source=" + FormatAddress(source) + " expectedHost=" + FormatAddress(HostUdpAddress) + " tokenMatch=" + (tokenMatch ? "1" : "0") + " typeOk=" + (typeOk ? "1" : "0"));
				}
				if (tooLarge) {
					if (!LoggedClientRejectTooLarge) {
						LoggedClientRejectTooLarge = true;
						NetLog("client reject tooLarge bytes=" + std::to_string(received) + " limit=" + std::to_string(NetProtocol::c_MaxUdpPacketBytes));
					}
					++BundlesRejected;
					continue;
				}
				if (!decoded) {
					if (!LoggedClientRejectDecodeFail) {
						LoggedClientRejectDecodeFail = true;
						NetLog("client reject decodeFail bytes=" + std::to_string(received));
					}
					++BundlesRejected;
					continue;
				}
				if (!typeOk) {
					if (!LoggedClientRejectTypeMismatch) {
						LoggedClientRejectTypeMismatch = true;
						NetLog("client reject typeMismatch type=" + std::to_string(header.Type));
					}
					++BundlesRejected;
					continue;
				}
				if (!tokenMatch || !sourceMatch) {
					if (!LoggedClientRejectTokenOrSource) {
						LoggedClientRejectTokenOrSource = true;
						NetLog("client reject tokenOrSource tokenMatch=" + std::string(tokenMatch ? "1" : "0") + " sourceMatch=" + std::string(sourceMatch ? "1" : "0"));
					}
					++BundlesRejected;
					continue;
				}
				NetProtocol::InputBundle bundle;
				if (!NetProtocol::DecodeInputBundlePayload(std::span<const uint8_t>(payloadPtr, payloadSize), bundle)) {
					if (!LoggedClientRejectBundleDecode) {
						LoggedClientRejectBundleDecode = true;
						NetLog("client reject bundleDecode payloadBytes=" + std::to_string(payloadSize));
					}
					++BundlesRejected;
					continue;
				}
				// Late/duplicate bundles from bounded host rebroadcast are ignored quietly (never fatal, not an error).
				if (bundle.Tick < NextSimTick || ReceivedBundles.find(bundle.Tick) != ReceivedBundles.end()) {
					continue;
				}
				if (bundle.Tick > NextSimTick + static_cast<uint32_t>(DelayTicks) + NetProtocol::c_MaxInputBundleLookaheadTicks) {
					if (!LoggedClientRejectTickWindow) {
						LoggedClientRejectTickWindow = true;
						NetLog("client reject tickWindow tick=" + std::to_string(bundle.Tick) + " nextTick=" + std::to_string(NextSimTick) + " delay=" + std::to_string(static_cast<int>(DelayTicks)) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)));
					}
					++BundlesRejected;
					continue;
				}
				NetProtocol::InputBundleRejectReason reason = NetProtocol::InputBundleRejectReason::None;
				if (!NetProtocol::ValidateOrderedBundleFromHost(bundle, HumanMask, bundle.Tick, reason)) {
					if (!LoggedClientRejectNotOrdered) {
						LoggedClientRejectNotOrdered = true;
						NetLog("client reject notOrdered tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)) + " reason=" + NetProtocol::InputBundleRejectReasonName(reason));
					}
					++BundlesRejected;
					continue;
				}
				ReceivedBundles[bundle.Tick] = bundle;
				if (!LoggedClientAcceptedBundle) {
					LoggedClientAcceptedBundle = true;
					NetLog("client accepted bundle tick=" + std::to_string(bundle.Tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)));
				}
				++BundlesReceived;
				if (!HasHighestReceivedBundleTick || bundle.Tick > HighestReceivedBundleTick) {
					HighestReceivedBundleTick = bundle.Tick;
					HasHighestReceivedBundleTick = true;
				}
			}

			if (MatchRunning) {
				UpdateClientWaiting(nowUs);
				if (nowUs >= LastResendSweepUs && nowUs - LastResendSweepUs >= 50000ULL) {
					ResendClientFrames(nowUs);
					LastResendSweepUs = nowUs;
				}
			}
		}

		bool CaptureLocalFrame(uint32_t targetTick, PlayerInputFrame& outFrame) {
			outFrame.Reset();
			if (InputProvider) {
				InputProvider(targetTick, static_cast<int>(LocalSlot), outFrame);
				return true;
			}
			g_UInputMan.CaptureLocalInputFrameForSlot(static_cast<int>(LocalSlot), outFrame);
			return true;
		}

		const NetProtocol::InputBundle* GetReadyBundleForNextTick() const {
			if (!MatchRunning || DesyncPaused || FatalError || HostLost || TickInProgress) {
				return nullptr;
			}
			if (SessionMode == Mode::Host) {
				auto it = HostReadyBundles.find(NextSimTick);
				return it == HostReadyBundles.end() ? nullptr : &it->second;
			}
			if (SessionMode == Mode::Client) {
				auto it = ReceivedBundles.find(NextSimTick);
				return it == ReceivedBundles.end() ? nullptr : &it->second;
			}
			return nullptr;
		}

		bool ReadyForNextTick() const {
			return GetReadyBundleForNextTick() != nullptr;
		}
	};

} // namespace RTE

MultiplayerMan::MultiplayerMan() :
    m_Impl(std::make_unique<Impl>()) {}

MultiplayerMan::~MultiplayerMan() {
	if (m_Impl) {
		m_Impl->CloseAll();
	}
}

void MultiplayerMan::Configure(const NetLaunchConfig& config) {
	m_Impl->Config = config;
	m_Impl->Configured = config.Enabled;
	if (!config.Enabled) {
		m_Impl->SessionMode = Mode::Offline;
		return;
	}
	m_Impl->SessionMode = config.Mode == static_cast<uint8_t>(Mode::Host) ? Mode::Host : Mode::Client;
	std::string normalizedName;
	if (!NetProtocol::NormalizePlayerName(config.PlayerName.empty() ? (m_Impl->SessionMode == Mode::Host ? "Host" : "Client") : config.PlayerName, normalizedName)) {
		normalizedName.clear();
	}
	m_Impl->Config.PlayerName = normalizedName;
	m_Impl->Config.Slots = std::clamp<uint8_t>(config.Slots, 2, NetProtocol::c_MaxPlayers);
	m_Impl->Config.Humans = std::clamp<uint8_t>(config.Humans, 2, m_Impl->Config.Slots);
	m_Impl->DesiredHumans = m_Impl->Config.Humans;
	m_Impl->TotalSlots = m_Impl->Config.Slots;
}

bool MultiplayerMan::IsNetRequested() const {
	return m_Impl->Configured;
}

void MultiplayerMan::Start() {
	if (!m_Impl->Configured || m_Impl->Started) {
		return;
	}
	m_Impl->ResetForStart();
	m_Impl->DesiredHumans = m_Impl->Config.Humans;
	m_Impl->TotalSlots = m_Impl->Config.Slots;
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->StartHost();
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->StartClient();
	}
}

void MultiplayerMan::SetLocalInputProvider(LocalInputProvider provider) {
	m_Impl->InputProvider = std::move(provider);
}

void MultiplayerMan::Poll() {
	if (!m_Impl->Configured || !m_Impl->Started || m_Impl->ShuttingDown) {
		return;
	}
	const uint64_t nowUs = NowUs();
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->PollHost(nowUs);
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->PollClient(nowUs);
	}
}

bool MultiplayerMan::ConsumeStartActivityRequest(std::string& outActivityType, std::string& outActivityName) {
	if (!m_Impl->StartActivityPending) {
		return false;
	}
	m_Impl->StartActivityPending = false;
	outActivityType = m_Impl->StartConfig.ActivityType.empty() ? m_Impl->Config.ActivityType : m_Impl->StartConfig.ActivityType;
	outActivityName = m_Impl->StartConfig.ActivityName.empty() ? m_Impl->Config.ActivityName : m_Impl->StartConfig.ActivityName;
	return true;
}

bool MultiplayerMan::IsMatchRunning() const {
	return m_Impl->MatchRunning;
}

bool MultiplayerMan::IsTickReady() const {
	return m_Impl->ReadyForNextTick();
}

bool MultiplayerMan::BeginSimTick() {
	if (m_Impl->TickInProgress) {
		return false;
	}
	const NetProtocol::InputBundle* bundlePtr = m_Impl->GetReadyBundleForNextTick();
	if (!bundlePtr) {
		return false;
	}
	const uint32_t tick = m_Impl->NextSimTick;
	NetProtocol::InputBundle bundle = *bundlePtr;
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->HostReadyBundles.erase(tick);
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->ReceivedBundles.erase(tick);
	}
	NetProtocol::InputBundleRejectReason reason = NetProtocol::InputBundleRejectReason::None;
	if (!NetProtocol::ValidateOrderedBundleFromHost(bundle, m_Impl->HumanMask, tick, reason)) {
		m_Impl->SetFatal(std::string("ordered bundle validation failed: ") + NetProtocol::InputBundleRejectReasonName(reason) + " tick=" + std::to_string(tick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)) + " humanMask=" + std::to_string(static_cast<unsigned>(m_Impl->HumanMask)));
		return false;
	}
	if (!g_UInputMan.ApplyLockstepOrderedBundle(tick, bundle.Frames, bundle.SlotMask)) {
		m_Impl->SetFatal("UInputMan rejected lockstep bundle at tick " + std::to_string(tick) + " nextTick=" + std::to_string(m_Impl->NextSimTick) + " mask=" + std::to_string(static_cast<unsigned>(bundle.SlotMask)));
		return false;
	}
	if (!m_Impl->LoggedBeginSimTick) {
		m_Impl->LoggedBeginSimTick = true;
		NetLog(std::string(m_Impl->SessionMode == Mode::Host ? "host" : "client") + " beginSimTick tick=" + std::to_string(tick));
	}
	m_Impl->TickInProgress = true;
	m_Impl->Waiting = false;
	m_Impl->WaitingSlotMask = 0;
	m_Impl->StallDeadlineExceeded = false;

	// Capture the local frame for tick T+D once per tick and pipeline it to the host.
	const uint32_t targetTick = tick + static_cast<uint32_t>(m_Impl->DelayTicks);
	PlayerInputFrame localFrame;
	m_Impl->CaptureLocalFrame(targetTick, localFrame);
	const uint64_t nowUs = NowUs();
	if (m_Impl->SessionMode == Mode::Host) {
		Impl::PendingTick& pending = m_Impl->PendingByTick[targetTick];
		if (!pending.Has[m_Impl->LocalSlot]) {
			pending.Has[m_Impl->LocalSlot] = true;
			pending.Frames[m_Impl->LocalSlot] = localFrame;
		}
		m_Impl->TryBuildHostBundles();
	} else if (m_Impl->SessionMode == Mode::Client) {
		m_Impl->SendClientFrameToHost(targetTick, localFrame, nowUs);
	}
	return true;
}

void MultiplayerMan::OnSimTickCompleted() {
	if (!m_Impl->TickInProgress) {
		return;
	}
	const uint32_t completedTick = m_Impl->NextSimTick + 1;
	const uint32_t checksumBoundary = completedTick;
	if (checksumBoundary % NetProtocol::c_ChecksumIntervalTicks == 0) {
		const uint64_t hash = DeterminismChecker::ComputeSimStateHash(true);
		m_Impl->LastChecksumHash = hash;
		m_Impl->LastChecksumTick = checksumBoundary;
		if (m_Impl->SessionMode == Mode::Host) {
			m_Impl->HandleHostChecksumComputed(checksumBoundary, hash);
		} else if (m_Impl->SessionMode == Mode::Client && m_Impl->ClientConnection && m_Impl->ClientConnection->IsEstablished()) {
			NetProtocol::ChecksumReportMessage report;
			report.Tick = checksumBoundary;
			report.Slot = m_Impl->LocalSlot;
			report.Reserved = 0;
			report.Hash = hash;
			std::vector<uint8_t> payload;
			if (NetProtocol::EncodeChecksumReportPayload(report, payload)) {
				m_Impl->ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ChecksumReport), payload);
			}
		}
	}
	m_Impl->TickInProgress = false;
	m_Impl->NextSimTick = completedTick;
	m_Impl->CompletedSimTicks = completedTick;
	if (m_Impl->SessionMode == Mode::Host) {
		m_Impl->TryBuildHostBundles();
	} else if (m_Impl->SessionMode == Mode::Client && m_Impl->MatchRunning) {
		// The host has all frames up to any bundle we already received; resend pruning happens in Poll.
	}
}

MultiplayerMan::Status MultiplayerMan::GetStatus() const {
	const Impl& impl = *m_Impl;
	Status status;
	status.NetEnabled = impl.Configured;
	status.SessionMode = impl.SessionMode;
	status.SessionState = static_cast<uint8_t>(impl.SessionState);
	status.LocalSlot = impl.LocalSlot;
	status.TotalSlots = impl.TotalSlots;
	status.HumanCount = impl.DesiredHumans;
	status.DelayTicks = impl.DelayTicks;
	status.MatchRunning = impl.MatchRunning;
	status.TickReady = impl.ReadyForNextTick();
	status.TickInProgress = impl.TickInProgress;
	status.Waiting = impl.Waiting;
	status.WaitingSlotMask = impl.WaitingSlotMask;
	status.WaitingTick = impl.WaitingTick;
	status.CompletedSimTicks = impl.CompletedSimTicks;
	status.DesyncPaused = impl.DesyncPaused;
	status.DesyncTick = impl.DesyncPaused ? impl.DesyncInfo.Tick : 0;
	status.DesyncReporterSlot = impl.DesyncPaused ? impl.DesyncInfo.ReporterSlot : 0;
	status.DesyncOffendingSlot = impl.DesyncPaused ? impl.DesyncInfo.OffendingSlot : 0;
	status.DesyncHostHash = impl.DesyncPaused ? impl.DesyncInfo.HostHash : 0;
	status.DesyncPeerHash = impl.DesyncPaused ? impl.DesyncInfo.PeerHash : 0;
	status.HostLost = impl.HostLost;
	status.FatalError = impl.FatalError;
	status.ErrorDetail = impl.ErrorDetail;
	status.BundlesSent = impl.BundlesSent;
	status.BundlesReceived = impl.BundlesReceived;
	status.BundlesRejected = impl.BundlesRejected;
	status.ChecksumsCompared = impl.ChecksumsCompared;
	status.ChecksumMismatches = impl.ChecksumMismatches;
	status.ChecksumTick = impl.LastChecksumTick;
	status.LastChecksumHash = impl.LastChecksumHash;
	if (impl.Waiting && impl.WaitStartUs != 0) {
		const uint64_t nowUs = NowUs();
		if (nowUs >= impl.WaitStartUs) {
			const uint64_t elapsedMs = (nowUs - impl.WaitStartUs) / 1000ULL;
			status.WaitElapsedMs = elapsedMs > 0xFFFFFFFFULL ? 0xFFFFFFFFU : static_cast<uint32_t>(elapsedMs);
		}
	}
	status.StallDeadlineExceeded = impl.StallDeadlineExceeded;
	if (impl.SessionMode == Mode::Host) {
		for (const Impl::HostPeer& peer: impl.Clients) {
			if (peer.Conn && peer.Conn->HasRttSample()) {
				status.RttMicroseconds = std::max(status.RttMicroseconds, peer.Conn->GetRttMicroseconds());
				status.JitterMicroseconds = std::max(status.JitterMicroseconds, peer.Conn->GetJitterMicroseconds());
			}
		}
	} else if (impl.ClientConnection && impl.ClientConnection->HasRttSample()) {
		status.RttMicroseconds = impl.ClientConnection->GetRttMicroseconds();
		status.JitterMicroseconds = impl.ClientConnection->GetJitterMicroseconds();
	}
	return status;
}

std::string MultiplayerMan::GetOverlayMessage() const {
	const Status status = GetStatus();
	if (!status.NetEnabled) {
		return std::string();
	}
	if (status.HostLost) {
		return "Host lost - match ended";
	}
	if (status.DesyncPaused) {
		return "DESYNC at tick " + std::to_string(status.DesyncTick) + " slot " + std::to_string(static_cast<int>(status.DesyncOffendingSlot)) + " host=" + std::to_string(status.DesyncHostHash) + " peer=" + std::to_string(status.DesyncPeerHash) + " - match paused";
	}
	if (status.FatalError) {
		return "Network error: " + status.ErrorDetail;
	}
	if (!status.MatchRunning) {
		if (status.SessionMode == Mode::Host) {
			return "Waiting for players... (" + std::to_string(status.HumanCount) + " humans, " + std::to_string(status.TotalSlots) + " slots)";
		}
		return "Joining host... (slot " + std::to_string(static_cast<int>(status.LocalSlot) + 1) + ")";
	}
	if (status.Waiting) {
		if (status.WaitingSlotMask != 0) {
			std::string slots;
			for (uint8_t slot = 0; slot < NetProtocol::c_MaxPlayers; ++slot) {
				if ((status.WaitingSlotMask & static_cast<uint16_t>(1U << slot)) != 0) {
					if (!slots.empty()) {
						slots += ",";
					}
					slots += FormatSlot(slot);
				}
			}
			std::string message = "Waiting for slot " + slots + " (tick " + std::to_string(status.WaitingTick) + ")";
			if (status.StallDeadlineExceeded) {
				message += " [stalled]";
			}
			return message;
		}
		return "Waiting for host bundle (tick " + std::to_string(status.WaitingTick) + ")";
	}
	return std::string();
}

bool MultiplayerMan::HasFatalError() const {
	return m_Impl->FatalError;
}

bool MultiplayerMan::IsDesyncPaused() const {
	return m_Impl->DesyncPaused;
}

bool MultiplayerMan::IsHostLost() const {
	return m_Impl->HostLost;
}

uint8_t MultiplayerMan::GetLocalSlot() const {
	return m_Impl->LocalSlot;
}

bool MultiplayerMan::HasRoster() const {
	return m_Impl->HasStartConfig;
}

bool MultiplayerMan::GetRoster(std::array<NetRosterEntry, Players::MaxPlayerCount>& outRoster, uint8_t& outTotalSlots, uint8_t& outLocalSlot) const {
	if (!m_Impl->HasStartConfig) {
		return false;
	}
	outRoster = m_Impl->Roster;
	outTotalSlots = m_Impl->TotalSlots;
	outLocalSlot = m_Impl->LocalSlot;
	return true;
}

void MultiplayerMan::Destroy() {
	if (!m_Impl) {
		return;
	}
	m_Impl->ShuttingDown = true;
	m_Impl->LeaveLockstepIfActive();
	// Best-effort shutdown notice only when the match is not running (pre-match/fatal/desync). Normal
	// completion leaves MatchRunning true until both peers exit at the same tick count, so no Disconnect
	// is sent there (it could otherwise be classified as host loss before the final tick).
	if (!m_Impl->MatchRunning) {
		const uint64_t nowUs = NowUs();
		const std::string detail = m_Impl->SessionMode == Mode::Host ? "host shutting down" : "client shutting down";
		if (m_Impl->SessionMode == Mode::Host) {
			for (Impl::HostPeer& peer: m_Impl->Clients) {
				if (peer.Conn) {
					peer.Conn->RequestDisconnect(0, detail);
					peer.Conn->UpdateAt(nowUs);
				}
			}
		} else if (m_Impl->SessionMode == Mode::Client && m_Impl->ClientConnection) {
			m_Impl->ClientConnection->RequestDisconnect(0, detail);
			m_Impl->ClientConnection->UpdateAt(nowUs);
		}
	}
	// Bounded graceful host wait: poll peers until clients close TCP after finishing, or the deadline expires.
	if (m_Impl->Started && m_Impl->SessionMode == Mode::Host && !m_Impl->Clients.empty()) {
		const uint64_t deadlineUs = NowUs() + 3000000ULL;
		for (;;) {
			bool anyPeerOpen = false;
			const uint64_t nowUs = NowUs();
			for (Impl::HostPeer& peer: m_Impl->Clients) {
				if (peer.Conn) {
					peer.Conn->UpdateAt(nowUs);
					if (peer.Conn->IsEstablished() || peer.Conn->GetState() == NetConnection::State::Closing) {
						anyPeerOpen = true;
					}
				}
			}
			if (!anyPeerOpen || nowUs >= deadlineUs) {
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
	}
	m_Impl->CloseAll();
	m_Impl->Started = false;
}
