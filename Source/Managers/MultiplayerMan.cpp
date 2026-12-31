#include "MultiplayerMan.h"

#include "AndroidStorage.h"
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

	constexpr uint64_t c_DiscoveryNonceTtlUs = 10000000ULL; //!< Issued discovery query nonce validity window (10 s).
	constexpr uint64_t c_DiscoveryHostTtlUs = 10000000ULL; //!< Discovered host entry expiry without a fresh response (10 s).
	constexpr size_t c_MaxDiscoveredHosts = 32;
	constexpr size_t c_MaxIssuedDiscoveryNonces = 8;
	constexpr size_t c_MaxTrackedHostPeers = NetProtocol::c_MaxPlayers + 4; //!< Roster humans/pending peers bound.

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

	LobbyFailureReason MapRejectReason(NetProtocol::HandshakeRejectReason reason) {
		switch (reason) {
			case NetProtocol::HandshakeRejectReason::VersionMismatch:
				return LobbyFailureReason::VersionMismatch;
			case NetProtocol::HandshakeRejectReason::GameVersionMismatch:
				return LobbyFailureReason::GameVersionMismatch;
			case NetProtocol::HandshakeRejectReason::ActivityMismatch:
				return LobbyFailureReason::ActivityMismatch;
			case NetProtocol::HandshakeRejectReason::ScenarioMismatch:
				return LobbyFailureReason::ScenarioMismatch;
			case NetProtocol::HandshakeRejectReason::ModMismatch:
				return LobbyFailureReason::ModMismatch;
			case NetProtocol::HandshakeRejectReason::Full:
				return LobbyFailureReason::Full;
			case NetProtocol::HandshakeRejectReason::PasswordRequired:
				return LobbyFailureReason::PasswordRequired;
			case NetProtocol::HandshakeRejectReason::AuthFailed:
				return LobbyFailureReason::AuthFailed;
			case NetProtocol::HandshakeRejectReason::Timeout:
				return LobbyFailureReason::Timeout;
			case NetProtocol::HandshakeRejectReason::ShuttingDown:
				return LobbyFailureReason::ShuttingDown;
			default:
				return LobbyFailureReason::ProtocolError;
		}
	}

	LobbyFailureReason MapLobbyErrorReason(NetProtocol::LobbyErrorReason reason) {
		switch (reason) {
			case NetProtocol::LobbyErrorReason::AlreadyStarted:
			case NetProtocol::LobbyErrorReason::ShuttingDown:
				return LobbyFailureReason::ShuttingDown;
			case NetProtocol::LobbyErrorReason::StartFailed:
				return LobbyFailureReason::StartFailed;
			default:
				return LobbyFailureReason::Refused;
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
			bool LobbyRejectedAdmission = false; //!< Peer accepted only to emit a typed handshake reject (Full/ShuttingDown).
			bool RemoveRequested = false; //!< Per-peer protocol violation/close requested; erased after the PollHost message loop.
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

		// Phase 6 lobby/discovery/chat state.
		LobbyState LobbyUiState = LobbyState::Idle;
		LobbyFailureReason LobbyFailure = LobbyFailureReason::None;
		std::string LobbyErrorDetail;
		bool HostStartRolledBack = false; //!< Host rolled back a sent StartConfig; late StartReady from the aborted attempt is consumed.
		bool ReceivedLobbyError = false; //!< Client received a typed LobbyError; a following connection close keeps that failure instead of HostLost.
		std::string LobbyPassword; //!< In-memory host password only; never logged or persisted.
		NetProtocol::LobbyRosterStateMessage LobbyStateMessage;
		bool LobbyStartRequested = false;
		uint32_t RejectedJoins = 0;
		bool HostDiscoveryLockRequested = false; //!< Host lobby wants the multicast lock held.
		bool BrowserDiscoveryLockRequested = false; //!< LAN browser wants the multicast lock held.
		bool MulticastLockHeld = false; //!< Whether MultiplayerMan currently holds the Android multicast lock.
		std::array<NetProtocol::TokenBucketRateLimiter, NetProtocol::c_MaxPlayers> ChatLimiters;
		std::array<NetProtocol::TokenBucketRateLimiter, NetProtocol::c_MaxPlayers> LobbyUpdateLimiters;
		std::vector<NetChatEntry> ChatLog;
		uint32_t NextChatId = 1;
		uint32_t ChatRevision = 0;
		bool DiscoveryActive = false;
		NetSocket DiscoverySocket;
		uint16_t DiscoveryTargetPort = 0;
		uint64_t LastDiscoveryQueryUs = 0;
		uint32_t DiscoveryQueryNonce = 1;
		struct IssuedDiscoveryNonce {
			uint32_t Nonce = 0;
			uint64_t IssuedUs = 0;
		};
		std::array<IssuedDiscoveryNonce, c_MaxIssuedDiscoveryNonces> IssuedDiscoveryNonces{};
		std::vector<DiscoveredHost> DiscoveredHosts;
		NetProtocol::TokenBucketRateLimiter DiscoveryResponseLimiter{32, 16};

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

		void ZeroPassword() {
			for (char& character: LobbyPassword) {
				character = '\0';
			}
			LobbyPassword.clear();
		}

		void ResetLobbyState() {
			LobbyUiState = LobbyState::Idle;
			LobbyFailure = LobbyFailureReason::None;
			LobbyErrorDetail.clear();
			HostStartRolledBack = false;
			ReceivedLobbyError = false;
			LobbyStateMessage = NetProtocol::LobbyRosterStateMessage();
			LobbyStateMessage.ActivityType = "NetGameActivity";
			LobbyStateMessage.ActivityName = "Net Test";
			LobbyStateMessage.ScenarioName = "Net Test Arena";
			LobbyStartRequested = false;
			RejectedJoins = 0;
			ChatLog.clear();
			NextChatId = 1;
			ChatRevision = 0;
			for (auto& limiter: ChatLimiters) {
				limiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_ChatRateBurst, NetProtocol::c_ChatRatePerSecond);
			}
			for (auto& limiter: LobbyUpdateLimiters) {
				limiter = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_LobbyUpdateRateBurst, NetProtocol::c_LobbyUpdateRatePerSecond);
			}
			DiscoveryResponseLimiter = NetProtocol::TokenBucketRateLimiter(32, 16);
		}

		void StopLobbyAndReset() {
			if (Started) {
				const uint64_t nowUs = NowUs();
				const std::string detail = SessionMode == Mode::Host ? "host left lobby" : "client left lobby";
				if (SessionMode == Mode::Host) {
					for (HostPeer& peer: Clients) {
						if (peer.Conn && peer.Conn->IsEstablished()) {
							peer.Conn->RequestDisconnect(0, detail);
							peer.Conn->UpdateAt(nowUs);
						}
					}
				} else if (SessionMode == Mode::Client && ClientConnection && (ClientConnection->IsEstablished() || ClientConnection->GetState() == NetConnection::State::Closing)) {
					ClientConnection->RequestDisconnect(0, detail);
					ClientConnection->UpdateAt(nowUs);
				}
			}
			CloseAll();
			LeaveLockstepIfActive();
			Started = false;
			Configured = false;
			ShuttingDown = false;
			Config.Enabled = false;
			Config.LobbyMode = false;
			SessionMode = Mode::Offline;
			HostTcpPort = 0;
			HostUdpPort = 0;
			ResetForStart();
			ResetLobbyState();
			ZeroPassword();
			HostDiscoveryLockRequested = false;
			StopDiscoveryInternal();
			UpdateMulticastLock();
		}

		void UpdateMulticastLock() {
			const bool wantLock = HostDiscoveryLockRequested || BrowserDiscoveryLockRequested;
			if (wantLock && !MulticastLockHeld) {
				if (AcquireMulticastLock()) {
					MulticastLockHeld = true;
				}
			} else if (!wantLock && MulticastLockHeld) {
				ReleaseMulticastLock();
				MulticastLockHeld = false;
			}
		}

		void ClearIssuedDiscoveryNonces() {
			for (IssuedDiscoveryNonce& entry: IssuedDiscoveryNonces) {
				entry = IssuedDiscoveryNonce();
			}
		}

		void RecordIssuedDiscoveryNonce(uint32_t nonce, uint64_t nowUs) {
			if (nonce == 0) {
				return;
			}
			size_t replaceIndex = 0;
			for (size_t index = 0; index < IssuedDiscoveryNonces.size(); ++index) {
				if (IssuedDiscoveryNonces[index].Nonce == 0) {
					replaceIndex = index;
					break;
				}
				if (IssuedDiscoveryNonces[index].IssuedUs < IssuedDiscoveryNonces[replaceIndex].IssuedUs) {
					replaceIndex = index;
				}
			}
			IssuedDiscoveryNonces[replaceIndex].Nonce = nonce;
			IssuedDiscoveryNonces[replaceIndex].IssuedUs = nowUs;
		}

		bool IsIssuedDiscoveryNonce(uint32_t nonce, uint64_t nowUs) const {
			if (nonce == 0) {
				return false;
			}
			for (const IssuedDiscoveryNonce& entry: IssuedDiscoveryNonces) {
				if (entry.Nonce == nonce && nowUs >= entry.IssuedUs && nowUs - entry.IssuedUs <= c_DiscoveryNonceTtlUs) {
					return true;
				}
			}
			return false;
		}

		bool IsLobbyMode() const {
			return Config.LobbyMode;
		}

		NetProtocol::LobbyRosterEntry* FindLobbyEntry(uint8_t slot) {
			for (NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
				if (entry.Slot == slot) {
					return &entry;
				}
			}
			return nullptr;
		}

		const NetProtocol::LobbyRosterEntry* FindLobbyEntry(uint8_t slot) const {
			for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
				if (entry.Slot == slot) {
					return &entry;
				}
			}
			return nullptr;
		}

		uint16_t GetHumanColorMask(int excludeSlot) const {
			uint16_t mask = 0;
			for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
				if (entry.Slot != excludeSlot && entry.Active && entry.Human) {
					mask |= static_cast<uint16_t>(1U << entry.ColorIndex);
				}
			}
			return mask;
		}

		void BuildLobbyFlags() {
			LobbyStateMessage.Started = HostConfigSent || LobbyStateMessage.Started;
			LobbyStateMessage.MatchRunning = MatchRunning;
			if (SessionMode == Mode::Host) {
				LobbyStateMessage.PasswordRequired = !LobbyPassword.empty();
			}
		}

		bool BroadcastLobbyRoster() {
			if (SessionMode != Mode::Host || !Config.LobbyMode) {
				return false;
			}
			BuildLobbyFlags();
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeLobbyRosterPayload(LobbyStateMessage, payload)) {
				return false;
			}
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
					peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::LobbyRoster), payload);
				}
			}
			return true;
		}

		void InitHostLobbyRoster() {
			LobbyStateMessage = NetProtocol::LobbyRosterStateMessage();
			LobbyStateMessage.Revision = 1;
			LobbyStateMessage.MaxPlayers = std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
			LobbyStateMessage.TotalSlots = LobbyStateMessage.MaxPlayers;
			LobbyStateMessage.ActivityType = Config.ActivityType.empty() ? "NetGameActivity" : Config.ActivityType;
			LobbyStateMessage.ActivityName = Config.ActivityName.empty() ? "Net Test" : Config.ActivityName;
			LobbyStateMessage.ScenarioName = Config.ScenarioName.empty() ? "Net Test Arena" : Config.ScenarioName;
			std::string normalized;
			if (!NetProtocol::NormalizeUtf8Text(LobbyStateMessage.ActivityType, NetProtocol::c_MaxActivityNameBytes, normalized) || normalized.empty()) {
				LobbyStateMessage.ActivityType = "NetGameActivity";
			} else {
				LobbyStateMessage.ActivityType = normalized;
			}
			if (!NetProtocol::NormalizeUtf8Text(LobbyStateMessage.ActivityName, NetProtocol::c_MaxActivityNameBytes, normalized) || normalized.empty()) {
				LobbyStateMessage.ActivityName = "Net Test";
			} else {
				LobbyStateMessage.ActivityName = normalized;
			}
			if (!NetProtocol::NormalizeUtf8Text(LobbyStateMessage.ScenarioName, NetProtocol::c_MaxScenarioNameBytes, normalized) || normalized.empty()) {
				LobbyStateMessage.ScenarioName = "Net Test Arena";
			} else {
				LobbyStateMessage.ScenarioName = normalized;
			}
			const std::string hostNameSource = Config.PlayerName.empty() ? "Host" : Config.PlayerName;
			std::string hostName;
			if (!NetProtocol::NormalizePlayerName(hostNameSource, hostName) || hostName.empty()) {
				hostName = "Host";
			}
			LobbyStateMessage.Roster.clear();
			for (uint8_t slot = 0; slot < LobbyStateMessage.TotalSlots; ++slot) {
				NetProtocol::LobbyRosterEntry entry;
				entry.Slot = slot;
				entry.Active = true;
				entry.Human = slot == 0;
				entry.Remote = false;
				entry.Ready = false;
				entry.Spectator = false;
				entry.Team = slot;
				entry.ColorIndex = slot;
				if (slot == 0) {
					entry.PlayerName = hostName;
				} else {
					std::string aiName;
					if (!NetProtocol::NormalizePlayerName("AI " + std::to_string(slot + 1), aiName) || aiName.empty()) {
						aiName = "AI";
					}
					entry.PlayerName = aiName;
				}
				LobbyStateMessage.Roster.push_back(std::move(entry));
			}
			BuildLobbyFlags();
		}

		void OnLobbyPeerJoined(HostPeer& peer) {
			// Never mutate the roster after the host requested a start (or already started): late handshakes are
			// rejected by PollHost before reaching here; this guard is defense in depth.
			if (!Config.LobbyMode || peer.LobbyRejectedAdmission || HostConfigSent || LobbyStateMessage.Started) {
				return;
			}
			NetProtocol::LobbyRosterEntry* entry = FindLobbyEntry(peer.Slot);
			if (!entry) {
				return;
			}
			if (peer.Slot < NetProtocol::c_MaxPlayers) {
				ChatLimiters[peer.Slot] = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_ChatRateBurst, NetProtocol::c_ChatRatePerSecond);
				LobbyUpdateLimiters[peer.Slot] = NetProtocol::TokenBucketRateLimiter(NetProtocol::c_LobbyUpdateRateBurst, NetProtocol::c_LobbyUpdateRatePerSecond);
			}
			std::string normalized;
			if (!NetProtocol::NormalizePlayerName(peer.Name, normalized) || normalized.empty()) {
				const std::string fallbackSource = "Client " + std::to_string(static_cast<int>(peer.Slot) + 1);
				if (!NetProtocol::NormalizePlayerName(fallbackSource, normalized) || normalized.empty()) {
					normalized = "Client";
				}
			}
			entry->Active = true;
			entry->Human = true;
			entry->Remote = true;
			entry->Ready = false;
			entry->Spectator = false;
			entry->Team = peer.Slot;
			const int resolvedColor = NetProtocol::ResolveLobbyColorIndex(GetHumanColorMask(peer.Slot), -1);
			entry->ColorIndex = static_cast<uint8_t>(resolvedColor >= 0 ? resolvedColor : peer.Slot % NetProtocol::c_MaxPlayers);
			entry->PlayerName = normalized;
			++LobbyStateMessage.Revision;
			BuildLobbyFlags();
			BroadcastLobbyRoster();
		}

		void OnLobbyPeerLeft(uint8_t slot) {
			if (!Config.LobbyMode) {
				return;
			}
			NetProtocol::LobbyRosterEntry* entry = FindLobbyEntry(slot);
			if (!entry || !entry->Remote || !entry->Human) {
				// Slot never held a joined remote human (e.g. rejected late handshake); nothing to reset.
				return;
			}
			entry->Active = true;
			entry->Human = false;
			entry->Remote = false;
			entry->Ready = false;
			entry->Spectator = false;
			entry->Team = slot;
			entry->ColorIndex = slot % NetProtocol::c_MaxPlayers;
			std::string aiName;
			if (!NetProtocol::NormalizePlayerName("AI " + std::to_string(static_cast<int>(slot) + 1), aiName) || aiName.empty()) {
				aiName = "AI";
			}
			entry->PlayerName = aiName;
			++LobbyStateMessage.Revision;
			BuildLobbyFlags();
			BroadcastLobbyRoster();
		}

		bool SendLobbyErrorToPeer(HostPeer& peer, NetProtocol::LobbyErrorReason reason, const std::string& detail) {
			if (!peer.Conn || !peer.Conn->IsEstablished()) {
				return false;
			}
			NetProtocol::LobbyErrorMessage message;
			message.Reason = reason;
			message.Detail = detail;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeLobbyErrorPayload(message, payload)) {
				return false;
			}
			return peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::LobbyError), payload);
		}

		/// Flags a client-controlled protocol violation for removal after the PollHost message loop.
		/// Never raises a host-wide fatal error; lobby mode sends best-effort LobbyError + Disconnect.
		void RequestHostPeerRemoval(HostPeer& peer, NetProtocol::LobbyErrorReason reason, const std::string& detail) {
			if (peer.RemoveRequested) {
				return;
			}
			peer.RemoveRequested = true;
			if (!peer.Conn) {
				return;
			}
			const bool established = peer.Conn->IsEstablished();
			if (established && Config.LobbyMode && !peer.LobbyRejectedAdmission) {
				SendLobbyErrorToPeer(peer, reason, detail);
			}
			if (established) {
				peer.Conn->RequestDisconnect(0, detail);
			}
		}

		bool IsLobbyRosterStartParticipantSlot(uint8_t slot) const {
			if (!Config.LobbyMode) {
				return true;
			}
			const NetProtocol::LobbyRosterEntry* entry = FindLobbyEntry(slot);
			return entry != nullptr && entry->Active && entry->Human && entry->Remote && !entry->Spectator;
		}

		bool IsPeerStartParticipant(const HostPeer& peer) const {
			if (!peer.Established || peer.LobbyRejectedAdmission || !peer.Conn || !peer.Conn->IsEstablished()) {
				return false;
			}
			return IsLobbyRosterStartParticipantSlot(peer.Slot);
		}

		/// Collects established peers that participate in the start barrier. Lobby mode requires exactly one
		/// established peer per remote non-spectator human roster slot; non-participants never block or fail start.
		bool CollectStartParticipants(std::vector<HostPeer*>& outParticipants, std::string& outError) {
			outParticipants.clear();
			outError.clear();
			if (Config.LobbyMode) {
				for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
					if (!entry.Active || !entry.Human || !entry.Remote || entry.Spectator) {
						continue;
					}
					HostPeer* matched = nullptr;
					for (HostPeer& peer: Clients) {
						if (peer.Slot == entry.Slot && IsPeerStartParticipant(peer)) {
							matched = &peer;
							break;
						}
					}
					if (!matched) {
						outError = "remote human slot " + FormatSlot(entry.Slot) + " has no established connection";
						return false;
					}
					outParticipants.push_back(matched);
				}
				return true;
			}
			for (HostPeer& peer: Clients) {
				if (IsPeerStartParticipant(peer)) {
					outParticipants.push_back(&peer);
				}
			}
			return true;
		}

		void FailLobbyStart(const std::string& detail) {
			if (!Config.LobbyMode) {
				SetFatal(detail);
				return;
			}
			LobbyFailure = LobbyFailureReason::StartFailed;
			LobbyErrorDetail = detail;
			if (LobbyUiState == LobbyState::Starting) {
				LobbyUiState = LobbyState::InLobby;
			}
			if (SessionMode != Mode::Host) {
				return;
			}
			const bool hadStartedFlag = LobbyStateMessage.Started || HostConfigSent;
			// Any StartReady still arriving from this aborted/partial start attempt is consumed, not treated as a violation.
			HostStartRolledBack = true;
			HostConfigSent = false;
			HostStartAckSent = false;
			HasStartConfig = false;
			LobbyStartRequested = false;
			LobbyStateMessage.Started = false;
			LobbyStateMessage.MatchRunning = false;
			SessionState = NetProtocol::SessionState::Idle;
			AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
			for (HostPeer& peer: Clients) {
				peer.Ready = false; // Clear stale StartReady state so the next start attempt re-barriers cleanly.
			}
			bool rosterReadyCleared = false;
			for (NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
				if (entry.Ready) {
					entry.Ready = false;
					rosterReadyCleared = true;
				}
			}
			if (hadStartedFlag || rosterReadyCleared) {
				++LobbyStateMessage.Revision;
			}
			BuildLobbyFlags();
			BroadcastLobbyRoster();
			for (HostPeer& peer: Clients) {
				if (peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
					SendLobbyErrorToPeer(peer, NetProtocol::LobbyErrorReason::StartFailed, detail);
				}
			}
		}

		void AppendChat(uint8_t scope, uint8_t senderSlot, const std::string& senderName, const std::string& text) {
			std::string normalizedText;
			if (!NetProtocol::NormalizeChatText(text, normalizedText)) {
				return;
			}
			std::string normalizedName;
			if (!NetProtocol::NormalizePlayerName(senderName, normalizedName) || normalizedName.empty()) {
				normalizedName = "Player";
			}
			NetChatEntry entry;
			entry.Id = NextChatId++;
			entry.Scope = scope;
			entry.SenderSlot = senderSlot;
			entry.SenderName = normalizedName;
			entry.Text = normalizedText;
			entry.Revision = ++ChatRevision;
			ChatLog.push_back(std::move(entry));
			if (ChatLog.size() > 100) {
				ChatLog.erase(ChatLog.begin(), ChatLog.begin() + static_cast<std::ptrdiff_t>(ChatLog.size() - 100));
			}
		}

		void RelayChatMessage(uint8_t scope, uint8_t senderSlot, const std::string& senderName, const std::string& text) {
			std::string normalizedText;
			if (!NetProtocol::NormalizeChatText(text, normalizedText)) {
				return;
			}
			const NetProtocol::LobbyRosterEntry* senderEntry = FindLobbyEntry(senderSlot);
			const uint8_t senderTeam = senderEntry ? senderEntry->Team : 0;
			const NetProtocol::LobbyRosterEntry* localEntry = FindLobbyEntry(LocalSlot);
			const uint8_t localTeam = localEntry ? localEntry->Team : 0;
			const bool localReceives = scope == static_cast<uint8_t>(NetProtocol::ChatScope::All) || senderTeam == localTeam;
			if (localReceives) {
				AppendChat(scope, senderSlot, senderName, normalizedText);
			}
			if (SessionMode != Mode::Host) {
				return;
			}
			NetProtocol::ChatMessage message;
			message.Scope = scope;
			message.SenderSlot = senderSlot;
			message.SenderName = senderName;
			std::string normalizedName;
			if (!NetProtocol::NormalizePlayerName(message.SenderName, normalizedName) || normalizedName.empty()) {
				normalizedName = "Player";
			}
			message.SenderName = normalizedName;
			message.Text = normalizedText;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeChatMessagePayload(message, payload)) {
				return;
			}
			for (HostPeer& peer: Clients) {
				if (!peer.Conn || !peer.Conn->IsEstablished() || peer.LobbyRejectedAdmission) {
					continue;
				}
				if (scope == static_cast<uint8_t>(NetProtocol::ChatScope::Team)) {
					const NetProtocol::LobbyRosterEntry* targetEntry = FindLobbyEntry(peer.Slot);
					if (!targetEntry || targetEntry->Team != senderTeam) {
						continue;
					}
				}
				peer.Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ChatMessage), payload);
			}
		}

		void HandleDiscoveryQuery(const NetAddress& source, uint32_t nonce) {
			if (!source.IsValid() || !UdpBound) {
				return;
			}
			if (!NetProtocol::IsPrivateOrLoopbackIPv4(source.IPv4NetworkOrder)) {
				return;
			}
			if (!DiscoveryResponseLimiter.Consume(NowUs(), 1)) {
				return;
			}
			NetProtocol::DiscoveryResponse response;
			response.Flags = !LobbyPassword.empty() ? 0x01 : 0x00;
			response.MaxPlayers = Config.LobbyMode ? LobbyStateMessage.MaxPlayers : std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
			uint8_t humanCount = 1;
			for (const HostPeer& peer: Clients) {
				if (peer.Established && !peer.LobbyRejectedAdmission && peer.Conn) {
					++humanCount;
				}
			}
			if (Config.LobbyMode && !LobbyStateMessage.Roster.empty()) {
				uint8_t rosterHumans = 0;
				for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
					if (entry.Active && entry.Human) {
						++rosterHumans;
					}
				}
				if (rosterHumans > 0) {
					humanCount = rosterHumans;
				}
			}
			response.PlayerCount = std::clamp<uint8_t>(humanCount, 1, response.MaxPlayers);
			response.GamePort = HostTcpPort != 0 ? HostTcpPort : static_cast<uint16_t>(Config.Port != 0 ? Config.Port : NetProtocol::c_DefaultPort);
			response.GameVersion = c_VersionString;
			std::string hostNameSource = Config.PlayerName.empty() ? "Host" : Config.PlayerName;
			if (Config.LobbyMode) {
				std::string rosterHostName;
				if (const NetProtocol::LobbyRosterEntry* hostEntry = FindLobbyEntry(0)) {
					rosterHostName = hostEntry->PlayerName;
				}
				if (!rosterHostName.empty()) {
					hostNameSource = rosterHostName;
				}
			}
			std::string normalized;
			if (!NetProtocol::NormalizePlayerName(hostNameSource, normalized) || normalized.empty()) {
				normalized = "Host";
			}
			response.HostName = normalized;
			response.ActivityType = Config.LobbyMode ? LobbyStateMessage.ActivityType : Config.ActivityType;
			response.ActivityName = Config.LobbyMode ? LobbyStateMessage.ActivityName : Config.ActivityName;
			response.ScenarioName = Config.LobbyMode ? LobbyStateMessage.ScenarioName : Config.ScenarioName;
			response.ModManifestDigest = {};
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeDiscoveryResponsePayload(response, payload)) {
				return;
			}
			std::vector<uint8_t> packet;
			if (!NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse), nonce, payload.data(), payload.size(), packet)) {
				return;
			}
			size_t sent = 0;
			UdpSocket.SendTo(packet.data(), packet.size(), source, sent);
		}

		void PollDiscovery(uint64_t nowUs) {
			if (!DiscoveryActive) {
				return;
			}
			for (auto it = DiscoveredHosts.begin(); it != DiscoveredHosts.end();) {
				if (it->LastSeenUs == 0 || (nowUs >= it->LastSeenUs && nowUs - it->LastSeenUs > c_DiscoveryHostTtlUs)) {
					it = DiscoveredHosts.erase(it);
				} else {
					++it;
				}
			}
			if (LastDiscoveryQueryUs == 0 || (nowUs >= LastDiscoveryQueryUs && nowUs - LastDiscoveryQueryUs >= 1000000ULL)) {
				LastDiscoveryQueryUs = nowUs;
				const uint32_t nonce = DiscoveryQueryNonce++;
				if (DiscoveryQueryNonce == 0) {
					DiscoveryQueryNonce = 1;
				}
				std::vector<uint8_t> packet;
				if (NetProtocol::EncodeUdpPacket(static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery), nonce, nullptr, 0, packet)) {
					RecordIssuedDiscoveryNonce(nonce, nowUs);
					const uint16_t port = DiscoveryTargetPort != 0 ? DiscoveryTargetPort : NetProtocol::c_DefaultPort;
					size_t sent = 0;
					DiscoverySocket.SendTo(packet.data(), packet.size(), NetAddress::FromIPv4Bytes(255, 255, 255, 255, port), sent);
					sent = 0;
					DiscoverySocket.SendTo(packet.data(), packet.size(), NetAddress::FromLoopback(port), sent);
				}
			}
			uint8_t buffer[2048];
			for (int receivedPackets = 0; receivedPackets < 32; ++receivedPackets) {
				NetAddress source;
				size_t received = 0;
				const NetSocket::IoStatus status = DiscoverySocket.ReceiveFrom(buffer, sizeof(buffer), source, received);
				if (status == NetSocket::IoStatus::WouldBlock) {
					break;
				}
				if (status != NetSocket::IoStatus::Ok) {
					break;
				}
				if (received == 0 || received > NetProtocol::c_MaxUdpPacketBytes) {
					continue;
				}
				NetProtocol::UdpHeader header;
				const uint8_t* payloadPtr = nullptr;
				size_t payloadSize = 0;
				if (!NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPtr, payloadSize)) {
					continue;
				}
				if (header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse)) {
					continue;
				}
				if (!IsIssuedDiscoveryNonce(header.SessionToken, nowUs)) {
					continue; // Foreign or stale nonce: drop unsolicited/stale discovery responses.
				}
				NetProtocol::DiscoveryResponse response;
				if (!NetProtocol::DecodeDiscoveryResponsePayload(std::span<const uint8_t>(payloadPtr, payloadSize), response)) {
					continue;
				}
				DiscoveredHost host;
				host.Address = FormatIPv4(source.IPv4NetworkOrder);
				host.Port = response.GamePort;
				host.HostName = response.HostName;
				host.GameVersion = response.GameVersion;
				host.ActivityType = response.ActivityType;
				host.ActivityName = response.ActivityName;
				host.ScenarioName = response.ScenarioName;
				host.PlayerCount = response.PlayerCount;
				host.MaxPlayers = response.MaxPlayers;
				host.PasswordRequired = (response.Flags & 0x01) != 0;
				host.LastSeenUs = nowUs;
				bool merged = false;
				for (DiscoveredHost& existing: DiscoveredHosts) {
					if (existing.Address == host.Address && existing.Port == host.Port) {
						existing = host;
						merged = true;
						break;
					}
				}
				if (!merged && DiscoveredHosts.size() < c_MaxDiscoveredHosts) {
					DiscoveredHosts.push_back(std::move(host));
				}
			}
		}

		void StopDiscoveryInternal() {
			DiscoveryActive = false;
			DiscoverySocket.Close();
			LastDiscoveryQueryUs = 0;
			BrowserDiscoveryLockRequested = false;
			ClearIssuedDiscoveryNonces();
			UpdateMulticastLock();
		}

		void ReleaseHostDiscoveryLock() {
			HostDiscoveryLockRequested = false;
			UpdateMulticastLock();
		}

		void HandleHostIncomingChat(HostPeer& peer, const std::vector<uint8_t>& payload) {
			NetProtocol::ChatSendMessage message;
			if (!NetProtocol::DecodeChatSendPayload(AsBytes(payload), message)) {
				return;
			}
			const uint64_t nowUs = NowUs();
			if (peer.Slot >= NetProtocol::c_MaxPlayers || !ChatLimiters[peer.Slot].Consume(nowUs, 1)) {
				return;
			}
			const NetProtocol::LobbyRosterEntry* entry = FindLobbyEntry(peer.Slot);
			std::string senderName = entry ? entry->PlayerName : peer.Name;
			if (senderName.empty()) {
				senderName = "Client " + std::to_string(static_cast<int>(peer.Slot) + 1);
			}
			RelayChatMessage(message.Scope, peer.Slot, senderName, message.Text);
		}

		bool SendLobbyClientUpdate(uint8_t flags, bool ready, uint8_t team, uint8_t colorIndex, bool spectator, const std::string& playerName) {
			if (SessionMode != Mode::Client || !ClientConnection || !ClientConnection->IsEstablished()) {
				return false;
			}
			NetProtocol::LobbyClientUpdateMessage message;
			message.RequestedFlags = flags;
			message.Ready = ready ? 1 : 0;
			message.Team = team;
			message.ColorIndex = colorIndex;
			message.Spectator = spectator ? 1 : 0;
			message.PlayerName = playerName;
			std::vector<uint8_t> payload;
			if (!NetProtocol::EncodeLobbyClientUpdatePayload(message, payload)) {
				return false;
			}
			return ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::LobbyClientUpdate), payload);
		}

		void SetFatal(const std::string& detail) {
			const bool firstFailure = !FatalError;
			HostDiscoveryLockRequested = false;
			BrowserDiscoveryLockRequested = false;
			UpdateMulticastLock();
			if (firstFailure) {
				FatalError = true;
				ErrorDetail = detail;
				if (Config.LobbyMode) {
					LobbyUiState = LobbyState::Error;
					LobbyErrorDetail = detail;
					if (LobbyFailure == LobbyFailureReason::None) {
						LobbyFailure = LobbyFailureReason::ProtocolError;
					}
				}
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
			HostStartRolledBack = false;
			ReceivedLobbyError = false;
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
			if (!NetProtocol::NormalizePlayerName(name, normalized) || normalized.empty()) {
				const std::string fallbackSource = "Player " + std::to_string(static_cast<int>(slot) + 1);
				if (!NetProtocol::NormalizePlayerName(fallbackSource, normalized) || normalized.empty()) {
					normalized = "Player";
				}
			}
			out.PlayerName = normalized;
		}

		bool BuildHostRosterAndConfig() {
			uint8_t totalSlots = std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
			uint8_t humans = std::clamp<uint8_t>(Config.Humans, 2, totalSlots);
			if (Config.LobbyMode) {
				if (!NetProtocol::ValidateLobbyRoster(LobbyStateMessage)) {
					SetFatal("invalid host lobby roster");
					return false;
				}
				totalSlots = LobbyStateMessage.TotalSlots;
				humans = 0;
				for (const NetProtocol::LobbyRosterEntry& entry: LobbyStateMessage.Roster) {
					if (entry.Active && entry.Human && !entry.Spectator) {
						++humans;
					}
				}
				if (humans == 0) {
					SetFatal("lobby has no active human player to start");
					return false;
				}
			}
			TotalSlots = totalSlots;
			DesiredHumans = humans;
			StartConfig = NetProtocol::StartConfigMessage();
			StartConfig.TotalSlots = totalSlots;
			StartConfig.MatchStartTick = 0;
			if (Config.LobbyMode) {
				StartConfig.ActivityType = LobbyStateMessage.ActivityType;
				StartConfig.ActivityName = LobbyStateMessage.ActivityName;
				StartConfig.ScenarioName = LobbyStateMessage.ScenarioName;
			} else {
				StartConfig.ActivityType = Config.ActivityType;
				StartConfig.ActivityName = Config.ActivityName;
				StartConfig.ScenarioName = Config.ScenarioName;
			}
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
			if (Config.LobbyMode) {
				for (const NetProtocol::LobbyRosterEntry& lobbyEntry: LobbyStateMessage.Roster) {
					NetProtocol::RosterEntry entry;
					const bool isHumanParticipant = lobbyEntry.Active && lobbyEntry.Human && !lobbyEntry.Spectator;
					std::string name = lobbyEntry.PlayerName;
					if (!isHumanParticipant) {
						std::string fallback;
						if (!NetProtocol::NormalizePlayerName(lobbyEntry.PlayerName, fallback) || fallback.empty()) {
							const std::string fallbackSource = "AI " + std::to_string(static_cast<int>(lobbyEntry.Slot) + 1);
							if (!NetProtocol::NormalizePlayerName(fallbackSource, fallback) || fallback.empty()) {
								fallback = "AI";
							}
						}
						name = fallback;
					}
					AddRosterEntry(entry, lobbyEntry.Slot, true, isHumanParticipant, isHumanParticipant && lobbyEntry.Remote, lobbyEntry.Team, lobbyEntry.ColorIndex, name);
					StartConfig.Roster.push_back(entry);
				}
			} else {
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
			// A fresh start attempt (re)arms normal StartReady handling after any earlier rollback.
			HostStartRolledBack = false;
			std::vector<HostPeer*> participants;
			std::string participantError;
			if (!CollectStartParticipants(participants, participantError)) {
				FailLobbyStart(participantError);
				return false;
			}
			for (HostPeer* peer: participants) {
				if (!peer->Conn || !peer->Conn->IsEstablished() || !peer->Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::StartConfig), payload)) {
					FailLobbyStart("failed to send StartConfig to slot " + FormatSlot(peer->Slot));
					return false;
				}
			}
			HasStartConfig = true;
			HostConfigSent = true;
			HostConfigSentUs = NowUs();
			AdvanceSessionTo(SessionState, NetProtocol::SessionState::ConfigAck);
			if (Config.LobbyMode) {
				LobbyStateMessage.Started = true;
				++LobbyStateMessage.Revision;
				BuildLobbyFlags();
				BroadcastLobbyRoster();
				LobbyUiState = LobbyState::Starting;
				LobbyFailure = LobbyFailureReason::None;
				LobbyErrorDetail.clear();
			}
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
			std::vector<HostPeer*> participants;
			std::string participantError;
			if (!CollectStartParticipants(participants, participantError)) {
				FailLobbyStart(participantError);
				return false;
			}
			for (HostPeer* peer: participants) {
				if (!peer->Conn || !peer->Conn->IsEstablished() || !peer->Conn->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::StartAck), payload)) {
					FailLobbyStart("failed to send StartAck to slot " + FormatSlot(peer->Slot));
					return false;
				}
			}
			// Flush queued StartAck bytes onto the wire before tick-0 UDP bundles are broadcast.
			const uint64_t flushUs = NowUs();
			for (HostPeer* peer: participants) {
				if (peer->Conn && peer->Conn->IsEstablished()) {
					peer->Conn->UpdateAt(flushUs);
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
			if (Config.LobbyMode) {
				LobbyStateMessage.Started = true;
				LobbyStateMessage.MatchRunning = true;
				if (hostSide) {
					++LobbyStateMessage.Revision;
				}
				BuildLobbyFlags();
				LobbyUiState = LobbyState::InMatch;
				LobbyFailure = LobbyFailureReason::None;
				LobbyErrorDetail.clear();
				if (hostSide) {
					ReleaseHostDiscoveryLock();
				}
				BrowserDiscoveryLockRequested = false;
				UpdateMulticastLock();
				if (hostSide) {
					BroadcastLobbyRoster();
				}
			}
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
			if (peer.RemoveRequested) {
				return;
			}
			const std::span<const uint8_t> bytes = AsBytes(payload);
			switch (static_cast<NetProtocol::MessageType>(type)) {
				case NetProtocol::MessageType::StartReady: {
					NetProtocol::StartReadyMessage ready;
					if (!NetProtocol::DecodeStartReadyPayload(bytes, ready) || ready.Slot != peer.Slot) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid StartReady");
						return;
					}
					if (HostStartRolledBack) {
						// The host rolled the start barrier back (roster Started=false + LobbyError StartFailed sent):
						// consume a late StartReady from that aborted attempt instead of treating it as a violation.
						return;
					}
					if (!HostConfigSent || !IsPeerStartParticipant(peer)) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid StartReady");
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
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid ChecksumReport");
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
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid DesyncReport");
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
				case NetProtocol::MessageType::LobbyClientUpdate: {
					if (!Config.LobbyMode) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "unexpected LobbyClientUpdate");
						return;
					}
					if (peer.LobbyRejectedAdmission || peer.Slot >= NetProtocol::c_MaxPlayers) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidSlot, "invalid lobby sender");
						return;
					}
					if (!LobbyUpdateLimiters[peer.Slot].Consume(NowUs(), 1)) {
						return; // Excess updates are ignored without a roster broadcast or error amplification.
					}
					NetProtocol::LobbyClientUpdateMessage update;
					if (!NetProtocol::DecodeLobbyClientUpdatePayload(bytes, update)) {
						SendLobbyErrorToPeer(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "empty or malformed lobby update");
						return;
					}
					if (HostConfigSent || LobbyStateMessage.Started) {
						SendLobbyErrorToPeer(peer, NetProtocol::LobbyErrorReason::AlreadyStarted, "match start already requested");
						return;
					}
					NetProtocol::LobbyErrorReason error = NetProtocol::LobbyErrorReason::None;
					const uint32_t previousRevision = LobbyStateMessage.Revision;
					if (!NetProtocol::ApplyLobbyClientUpdate(LobbyStateMessage, peer.Slot, update, error)) {
						SendLobbyErrorToPeer(peer, error, NetProtocol::LobbyErrorReasonName(error));
						return;
					}
					if (LobbyStateMessage.Revision == previousRevision) {
						return; // No-op request accepted without a roster broadcast.
					}
					LobbyFailure = LobbyFailureReason::None;
					LobbyErrorDetail.clear();
					BuildLobbyFlags();
					BroadcastLobbyRoster();
					return;
				}
				case NetProtocol::MessageType::ChatSend: {
					if (!Config.LobbyMode) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "unexpected ChatSend");
						return;
					}
					if (peer.LobbyRejectedAdmission) {
						RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "invalid chat sender");
						return;
					}
					HandleHostIncomingChat(peer, payload);
					return;
				}
				case NetProtocol::MessageType::LobbyRoster:
				case NetProtocol::MessageType::LobbyError:
				case NetProtocol::MessageType::ChatMessage:
				case NetProtocol::MessageType::StartConfig:
				case NetProtocol::MessageType::StartAck:
				case NetProtocol::MessageType::DesyncPause:
				case NetProtocol::MessageType::TickWait:
				default:
					RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::InvalidRequest, "unexpected control message from client");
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
					if (Config.LobbyMode) {
						Config.ActivityType = config.ActivityType;
						Config.ActivityName = config.ActivityName;
						Config.ScenarioName = config.ScenarioName;
						LobbyStateMessage.ActivityType = config.ActivityType;
						LobbyStateMessage.ActivityName = config.ActivityName;
						LobbyStateMessage.ScenarioName = config.ScenarioName;
						LobbyStateMessage.TotalSlots = config.TotalSlots;
						LobbyStateMessage.MaxPlayers = std::clamp<uint8_t>(config.TotalSlots, 2, NetProtocol::c_MaxPlayers);
						LobbyStateMessage.Started = true;
						LobbyUiState = LobbyState::Starting;
						LobbyFailure = LobbyFailureReason::None;
						LobbyErrorDetail.clear();
						ReceivedLobbyError = false;
					} else if (config.ActivityType != Config.ActivityType || config.ActivityName != Config.ActivityName || config.ScenarioName != Config.ScenarioName) {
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
				case NetProtocol::MessageType::LobbyRoster: {
					if (!Config.LobbyMode) {
						SetFatal("unexpected control message from host");
						return;
					}
					NetProtocol::LobbyRosterStateMessage roster;
					if (!NetProtocol::DecodeLobbyRosterPayload(bytes, roster)) {
						SetFatal("invalid LobbyRoster from host");
						return;
					}
					LobbyStateMessage = std::move(roster);
					if (!LobbyStateMessage.Started && !LobbyStateMessage.MatchRunning && HasStartConfig && !MatchStarted) {
						// Host aborted the start barrier and restored the lobby; allow a clean retry.
						HasStartConfig = false;
						SessionState = NetProtocol::SessionState::Idle;
						AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
					}
					if (LobbyStateMessage.MatchRunning) {
						LobbyUiState = LobbyState::InMatch;
					} else if (LobbyStateMessage.Started) {
						LobbyUiState = LobbyState::Starting;
					} else {
						LobbyUiState = LobbyState::InLobby;
					}
					LobbyFailure = LobbyFailureReason::None;
					LobbyErrorDetail.clear();
					ReceivedLobbyError = false;
					return;
				}
				case NetProtocol::MessageType::LobbyError: {
					NetProtocol::LobbyErrorMessage error;
					if (!NetProtocol::DecodeLobbyErrorPayload(bytes, error)) {
						SetFatal("invalid LobbyError from host");
						return;
					}
					LobbyFailure = MapLobbyErrorReason(error.Reason);
					LobbyErrorDetail = std::string(NetProtocol::LobbyErrorReasonName(error.Reason)) + (error.Detail.empty() ? std::string() : (" " + error.Detail));
					ReceivedLobbyError = true;
					if (error.Reason == NetProtocol::LobbyErrorReason::StartFailed && !MatchStarted && HasStartConfig) {
						// Host rolled back the start barrier after StartConfig: drop the stale config/ready state so a
						// fresh StartConfig from the next start attempt is accepted.
						HasStartConfig = false;
						SessionState = NetProtocol::SessionState::Idle;
						AdvanceSessionTo(SessionState, NetProtocol::SessionState::WaitingForConfig);
					}
					if (error.Reason == NetProtocol::LobbyErrorReason::StartFailed && MatchStarted) {
						// Host aborted after barrier release: end the client match cleanly instead of running desynced.
						SetFatal("host aborted match start" + (error.Detail.empty() ? std::string() : (": " + error.Detail)));
					}
					return;
				}
				case NetProtocol::MessageType::ChatMessage: {
					if (!Config.LobbyMode) {
						SetFatal("unexpected control message from host");
						return;
					}
					NetProtocol::ChatMessage message;
					if (!NetProtocol::DecodeChatMessagePayload(bytes, message)) {
						SetFatal("invalid ChatMessage from host");
						return;
					}
					AppendChat(message.Scope, message.SenderSlot, message.SenderName, message.Text);
					return;
				}
				case NetProtocol::MessageType::LobbyClientUpdate:
				case NetProtocol::MessageType::ChatSend:
				case NetProtocol::MessageType::StartReady:
				case NetProtocol::MessageType::ChecksumReport:
				case NetProtocol::MessageType::DesyncReport:
				default:
					SetFatal("unexpected control message from host");
					return;
			}
		}

		void PollHost(uint64_t nowUs) {
			// Drop closed non-established and rejected-admission pending connections regardless of match state so
			// bounded peer tracking never retains dead sockets. Established lobby peers are left for the main peer
			// loop below so OnLobbyPeerLeft runs; Phase 5 pre-start closed established peers are dropped here.
			for (auto it = Clients.begin(); it != Clients.end();) {
				const bool closed = !it->Conn || IsClosedConnectionState(it->Conn->GetState());
				const bool eraseEarly = closed && (!it->Established || it->LobbyRejectedAdmission || (!Config.LobbyMode && !HostConfigSent && !MatchStarted));
				if (eraseEarly) {
					if (Config.LobbyMode && it->Conn && it->Conn->HasReject()) {
						++RejectedJoins;
					}
					it = Clients.erase(it);
				} else {
					++it;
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
					if (Clients.size() >= c_MaxTrackedHostPeers) {
						accepted->Close();
						continue;
					}
					HostPeer peer;
					bool rejectAdmission = false;
					uint8_t slot = 0;
					NetProtocol::AdmissionPolicy policy;
					policy.GameVersion = c_VersionString;
					policy.ActivityName = Config.ActivityName;
					policy.ScenarioName = Config.ScenarioName;
					policy.ModManifestDigest = {};
					policy.CurrentPlayerCount = static_cast<uint8_t>(1 + Clients.size());
					policy.MaxPlayers = DesiredHumans;
					if (Config.LobbyMode) {
						uint8_t lobbyClientCount = 0;
						for (const HostPeer& existing: Clients) {
							if (!existing.LobbyRejectedAdmission) {
								++lobbyClientCount;
							}
						}
						policy.MaxPlayers = std::clamp<uint8_t>(Config.Slots, 2, NetProtocol::c_MaxPlayers);
						policy.CurrentPlayerCount = static_cast<uint8_t>(1 + lobbyClientCount);
						policy.DeferActivitySelection = true;
						policy.PasswordRequired = !LobbyPassword.empty();
						if (HostConfigSent || MatchStarted) {
							policy.ForcedReject = NetProtocol::HandshakeRejectReason::ShuttingDown;
							rejectAdmission = true;
						} else {
							for (uint8_t candidate = 1; candidate < policy.MaxPlayers && candidate < NetProtocol::c_MaxPlayers; ++candidate) {
								bool used = false;
								for (const HostPeer& existing: Clients) {
									if (!existing.LobbyRejectedAdmission && existing.Slot == candidate) {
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
								policy.CurrentPlayerCount = policy.MaxPlayers;
								rejectAdmission = true;
							}
						}
					} else {
						if (Clients.size() >= static_cast<size_t>(DesiredHumans - 1)) {
							accepted->Close();
							continue;
						}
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
					}
					peer.Slot = slot;
					peer.TcpPeer = peerAddress;
					peer.LobbyRejectedAdmission = rejectAdmission;
					peer.Conn = std::make_unique<NetConnection>();
					peer.Conn->SetHeartbeatIntervalMs(100);
					peer.Conn->SetHeartbeatTimeoutMs(15000);
					peer.Conn->AttachAcceptedSocket(std::move(accepted), peerAddress);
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
						const bool justEstablished = !peer.Established;
						if (justEstablished) {
							NetLog("host handshake established slot " + FormatSlot(peer.Slot));
						}
						peer.Established = true;
						EverEstablished = true;
						if (peer.Name.empty()) {
							peer.Name = peer.Conn->GetRemotePlayerName();
						}
						if (justEstablished && Config.LobbyMode && !peer.LobbyRejectedAdmission) {
							if (HostConfigSent || LobbyStateMessage.Started) {
								// A pending handshake completed after the host requested the start barrier: never add it to
								// the roster/participants; reject it cleanly with a typed LobbyError and remove it.
								NetLog("host rejecting late lobby join slot " + FormatSlot(peer.Slot) + " after start requested");
								RequestHostPeerRemoval(peer, NetProtocol::LobbyErrorReason::AlreadyStarted, "match start already requested");
								if (peer.Conn) {
									peer.Conn->UpdateAt(nowUs);
								}
							} else {
								OnLobbyPeerJoined(peer);
							}
						}
					}
					uint16_t messageType = 0;
					std::vector<uint8_t> payload;
					while (peer.Conn && peer.Conn->PopMessage(messageType, payload)) {
						if (!FatalError) {
							HandleHostControlMessage(peer, messageType, payload);
						}
						if (peer.RemoveRequested) {
							break;
						}
					}
				}
				if (peer.RemoveRequested) {
					const bool wasEstablished = peer.Established;
					const uint8_t removedSlot = peer.Slot;
					const bool rejectedAdmission = peer.LobbyRejectedAdmission;
					if (peer.Conn) {
						peer.Conn->UpdateAt(nowUs);
						peer.Conn->Close();
					}
					NetLog("host removed peer slot " + FormatSlot(removedSlot) + " after protocol violation/disconnect request");
					if (wasEstablished && Config.LobbyMode && HostConfigSent && !MatchStarted && IsLobbyRosterStartParticipantSlot(removedSlot)) {
						// A removed start participant fails the pending barrier visibly; FailLobbyStart clears
						// HostConfigSent so later closed/removed peers in this loop skip a duplicate failure.
						FailLobbyStart("peer removed before match start (slot " + FormatSlot(removedSlot) + ")");
					}
					Clients.erase(Clients.begin() + static_cast<std::ptrdiff_t>(index));
					if (wasEstablished && Config.LobbyMode && !rejectedAdmission) {
						OnLobbyPeerLeft(removedSlot);
					}
					continue;
				}
				const bool closed = !peer.Conn || IsClosedConnectionState(peer.Conn->GetState());
				if (closed && (!peer.Established || peer.LobbyRejectedAdmission || !MatchStarted)) {
					// Lobby phase (!HostConfigSent): a closed peer (established or not) is simply removed and its slot freed.
					// Once StartConfig has been sent (start barrier begun):
					// - Phase 5 CLI mode keeps the fatal disconnect semantics.
					// - Lobby mode fails the start visibly via FailLobbyStart for a lost start participant, while
					//   non-participants (spectator/non-human/rejected) are removed without failing the start.
					// During a running match, closed established peers are retained so the host stalls visibly (Phase 5/7).
					if (peer.Established && HostConfigSent && !MatchStarted) {
						if (Config.LobbyMode) {
							if (IsLobbyRosterStartParticipantSlot(peer.Slot)) {
								FailLobbyStart("peer disconnected before match start (slot " + FormatSlot(peer.Slot) + ")");
							}
						} else {
							SetFatal("peer disconnected before match start");
							++index;
							continue;
						}
					}
					if (peer.Established && !peer.LobbyRejectedAdmission) {
						NetLog("host removed closed lobby peer slot " + FormatSlot(peer.Slot));
						if (Config.LobbyMode) {
							OnLobbyPeerLeft(peer.Slot);
						}
					} else if (Config.LobbyMode && peer.Conn && peer.Conn->HasReject()) {
						++RejectedJoins;
					}
					Clients.erase(Clients.begin() + static_cast<std::ptrdiff_t>(index));
					continue;
				}
				++index;
			}

			if (FatalError || DesyncPaused) {
				return;
			}

			if (!HostConfigSent) {
				if (Config.LobbyMode) {
					if (LobbyStartRequested) {
						LobbyStartRequested = false;
						if (!BuildHostRosterAndConfig()) {
							LobbyFailure = LobbyFailureReason::StartFailed;
							return;
						}
						if (!SendStartConfigToPeers()) {
							if (LobbyFailure == LobbyFailureReason::None) {
								LobbyFailure = LobbyFailureReason::StartFailed;
							}
							return;
						}
					}
				} else {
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
			}

			if (HostConfigSent && !HostStartAckSent) {
				if (nowUs >= HostConfigSentUs && nowUs - HostConfigSentUs > Config.JoinTimeoutMs * 1000ULL) {
					if (Config.LobbyMode) {
						FailLobbyStart("start ready timeout waiting for peers");
					} else {
						SetFatal("start ready timeout waiting for peers");
					}
					return;
				}
				bool allReady = Config.LobbyMode ? true : !Clients.empty();
				for (const HostPeer& peer: Clients) {
					if (Config.LobbyMode && !IsPeerStartParticipant(peer)) {
						continue; // Non-participants (rejected/pending/spectator/non-human) never block start.
					}
					if (!peer.Ready) {
						allReady = false;
					}
				}
				if (allReady) {
					if (!SimConfig::FreezeForMatch(StartConfig.MatchSimConfig)) {
						if (Config.LobbyMode) {
							FailLobbyStart("failed to freeze host SimConfig");
						} else {
							SetFatal("failed to freeze host SimConfig");
						}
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

			ProcessHostUdp(nowUs);
			if (!MatchRunning) {
				return;
			}

			UpdateHostWaiting(nowUs);
			RebroadcastHostBundles(nowUs);
		}

		void ProcessHostUdp(uint64_t nowUs) {
			(void)nowUs;
			// Receive client single-slot UDP bundles and LAN discovery queries on the shared host UDP socket.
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
				const bool packetDecoded = received <= NetProtocol::c_MaxUdpPacketBytes && NetProtocol::DecodeUdpPacket(std::span<const uint8_t>(buffer, received), header, payloadPtr, payloadSize);
				if (packetDecoded && header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryQuery)) {
					if (payloadSize == 0 && header.SessionToken != 0) {
						HandleDiscoveryQuery(source, header.SessionToken);
					}
					continue;
				}
				if (packetDecoded && header.Type == static_cast<uint16_t>(NetProtocol::UdpMessageType::DiscoveryResponse)) {
					continue;
				}
				if (!MatchRunning) {
					continue;
				}
				if (received > NetProtocol::c_MaxUdpPacketBytes || !packetDecoded || header.Type != static_cast<uint16_t>(NetProtocol::UdpMessageType::InputPacket)) {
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
		}

		void PollClient(uint64_t nowUs) {
			if (!ClientConnection) {
				if (nowUs < NextConnectAttemptUs) {
					return;
				}
				if (nowUs > ConnectDeadlineUs) {
					LobbyFailure = LobbyFailureReason::Timeout;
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
					const NetProtocol::HandshakeRejectReason rejectReason = ClientConnection->GetRejectReason();
					LobbyFailure = MapRejectReason(rejectReason);
					SetFatal(std::string("host rejected connection: ") + NetProtocol::HandshakeRejectReasonName(rejectReason) + " " + ClientConnection->GetRejectDetail());
				} else if (ReceivedLobbyError && LobbyFailure != LobbyFailureReason::None) {
					// A typed LobbyError from the host was followed by connection close: preserve the original
					// failure reason/detail (visible Error state) instead of overwriting it with HostLost.
					const std::string detail = LobbyErrorDetail.empty() ? "connection to host closed" : LobbyErrorDetail;
					SetFatal(detail);
				} else if (EverEstablished && MatchStarted && !ShuttingDown) {
					HostLost = true;
					MatchRunning = false;
					TickInProgress = false;
					LobbyFailure = LobbyFailureReason::HostLost;
					SetFatal("host lost - match ended");
				} else if (!EverEstablished && nowUs <= ConnectDeadlineUs) {
					ClientConnection.reset();
					return;
				} else {
					LobbyFailure = EverEstablished ? LobbyFailureReason::HostLost : LobbyFailureReason::Refused;
					SetFatal("connection to host closed");
				}
				return;
			}

			if (FatalError || DesyncPaused) {
				return;
			}

			if (!HasStartConfig) {
				if (Config.LobbyMode) {
					if (LobbyStateMessage.Roster.empty() && nowUs > ConnectDeadlineUs) {
						LobbyFailure = LobbyFailureReason::Timeout;
						SetFatal("lobby roster timeout");
					}
					return;
				}
				if (nowUs > ConnectDeadlineUs) {
					LobbyFailure = LobbyFailureReason::Timeout;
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
				if (decoded && NetProtocol::IsDiscoveryUdpMessageType(header.Type)) {
					continue;
				}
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
	const uint64_t nowUs = NowUs();
	if (m_Impl->DiscoveryActive) {
		m_Impl->PollDiscovery(nowUs);
	}
	if (!m_Impl->Configured || !m_Impl->Started || m_Impl->ShuttingDown) {
		return;
	}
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

bool MultiplayerMan::StartHostingLobby(const LobbyHostConfig& config) {
	Impl& impl = *m_Impl;
	if (impl.Started || impl.Configured) {
		impl.StopLobbyAndReset();
	}
	impl.StopDiscoveryInternal();
	NetLaunchConfig launch;
	launch.Enabled = true;
	launch.Mode = static_cast<uint8_t>(Mode::Host);
	launch.LobbyMode = true;
	launch.Port = (config.Port >= 1) ? config.Port : NetProtocol::c_DefaultPort;
	launch.Slots = std::clamp<uint8_t>(config.MaxPlayers, 2, NetProtocol::c_MaxPlayers);
	launch.Humans = launch.Slots;
	launch.PlayerName = config.HostName;
	launch.ActivityType = config.ActivityType.empty() ? "NetGameActivity" : config.ActivityType;
	launch.ActivityName = config.ActivityName.empty() ? "Net Test" : config.ActivityName;
	launch.ScenarioName = config.ScenarioName.empty() ? "Net Test Arena" : config.ScenarioName;
	Configure(launch);
	impl.ResetLobbyState();
	impl.LobbyPassword = config.Password;
	impl.InitHostLobbyRoster();
	if (!NetProtocol::ValidateLobbyRoster(impl.LobbyStateMessage)) {
		impl.LobbyFailure = LobbyFailureReason::StartFailed;
		impl.LobbyErrorDetail = "invalid lobby configuration";
		impl.LobbyUiState = LobbyState::Error;
		impl.ZeroPassword();
		return false;
	}
	impl.LobbyUiState = LobbyState::Hosting;
	Start();
	if (!impl.Started) {
		const std::string detail = impl.ErrorDetail;
		impl.StopLobbyAndReset();
		impl.LobbyUiState = LobbyState::Error;
		impl.LobbyFailure = LobbyFailureReason::StartFailed;
		impl.LobbyErrorDetail = detail.empty() ? "failed to start host lobby" : detail;
		return false;
	}
	impl.LobbyUiState = LobbyState::InLobby;
	impl.HostDiscoveryLockRequested = true;
	impl.UpdateMulticastLock();
	return true;
}

bool MultiplayerMan::StartJoiningLobby(const LobbyJoinConfig& config) {
	Impl& impl = *m_Impl;
	if (impl.Started || impl.Configured) {
		impl.StopLobbyAndReset();
	}
	impl.StopDiscoveryInternal();
	if (config.Address.empty()) {
		impl.LobbyFailure = LobbyFailureReason::Refused;
		impl.LobbyErrorDetail = "empty join address";
		impl.LobbyUiState = LobbyState::Error;
		return false;
	}
	NetLaunchConfig launch;
	launch.Enabled = true;
	launch.Mode = static_cast<uint8_t>(Mode::Client);
	launch.LobbyMode = true;
	launch.Port = (config.DefaultPort >= 1) ? config.DefaultPort : NetProtocol::c_DefaultPort;
	launch.JoinHostPort = config.Address;
	launch.Slots = NetProtocol::c_MaxPlayers;
	launch.Humans = 2;
	launch.PlayerName = config.PlayerName;
	launch.ActivityType = config.ActivityType.empty() ? "NetGameActivity" : config.ActivityType;
	launch.ActivityName = config.ActivityName.empty() ? "Net Test" : config.ActivityName;
	launch.ScenarioName = config.ScenarioName.empty() ? "Net Test Arena" : config.ScenarioName;
	launch.JoinTimeoutMs = config.TimeoutMs >= 100 ? config.TimeoutMs : 15000;
	Configure(launch);
	impl.ResetLobbyState();
	impl.LobbyUiState = LobbyState::Joining;
	Start();
	if (!impl.Started) {
		const std::string detail = impl.ErrorDetail;
		impl.StopLobbyAndReset();
		impl.LobbyUiState = LobbyState::Error;
		impl.LobbyFailure = LobbyFailureReason::Refused;
		impl.LobbyErrorDetail = detail.empty() ? "failed to start join" : detail;
		return false;
	}
	return true;
}

void MultiplayerMan::LeaveLobby() {
	if (!m_Impl) {
		return;
	}
	m_Impl->StopLobbyAndReset();
}

void MultiplayerMan::AbortLobbyStart(const std::string& detail) {
	Impl& impl = *m_Impl;
	const std::string detailText = detail.empty() ? "failed to start match activity" : detail;
	if (!impl.Config.LobbyMode) {
		impl.SetFatal(detailText);
		return;
	}
	const bool wasHost = impl.SessionMode == Mode::Host;
	const bool hadStartedFlag = impl.LobbyStateMessage.Started || impl.HostConfigSent;
	impl.LobbyFailure = LobbyFailureReason::StartFailed;
	impl.LobbyErrorDetail = detailText;
	impl.LobbyUiState = LobbyState::Error;
	impl.MatchRunning = false;
	impl.MatchStarted = false;
	impl.TickInProgress = false;
	impl.StartActivityPending = false;
	impl.Waiting = false;
	impl.WaitingSlotMask = 0;
	impl.StallDeadlineExceeded = false;
	impl.LeaveLockstepIfActive();
	if (hadStartedFlag) {
		impl.HostStartRolledBack = true;
	}
	impl.HasStartConfig = false;
	impl.HostConfigSent = false;
	impl.HostStartAckSent = false;
	impl.LobbyStartRequested = false;
	impl.SessionState = NetProtocol::SessionState::Idle;
	AdvanceSessionTo(impl.SessionState, NetProtocol::SessionState::WaitingForConfig);
	impl.LobbyStateMessage.Started = false;
	impl.LobbyStateMessage.MatchRunning = false;
	for (Impl::HostPeer& peer: impl.Clients) {
		peer.Ready = false; // Clear stale StartReady state so the next start attempt re-barriers cleanly.
	}
	bool rosterReadyCleared = false;
	for (NetProtocol::LobbyRosterEntry& entry: impl.LobbyStateMessage.Roster) {
		if (entry.Ready) {
			entry.Ready = false;
			rosterReadyCleared = true;
		}
	}
	impl.HostDiscoveryLockRequested = false;
	impl.BrowserDiscoveryLockRequested = false;
	impl.UpdateMulticastLock();
	if (wasHost && impl.Started) {
		if (hadStartedFlag || rosterReadyCleared) {
			++impl.LobbyStateMessage.Revision;
		}
		impl.BuildLobbyFlags();
		impl.BroadcastLobbyRoster();
		for (Impl::HostPeer& peer: impl.Clients) {
			if (peer.Conn && peer.Conn->IsEstablished() && !peer.LobbyRejectedAdmission) {
				impl.SendLobbyErrorToPeer(peer, NetProtocol::LobbyErrorReason::StartFailed, detailText);
				peer.Conn->UpdateAt(NowUs());
			}
		}
	}
}

bool MultiplayerMan::IsLobbyActive() const {
	if (!m_Impl) {
		return false;
	}
	return m_Impl->LobbyUiState == LobbyState::Hosting || m_Impl->LobbyUiState == LobbyState::Joining || m_Impl->LobbyUiState == LobbyState::InLobby || m_Impl->LobbyUiState == LobbyState::Starting || m_Impl->LobbyUiState == LobbyState::InMatch;
}

bool MultiplayerMan::NormalizeLobbyPlayerName(std::string_view input, std::string& outValue) {
	if (!NetProtocol::NormalizePlayerName(input, outValue) || outValue.empty()) {
		outValue.clear();
		return false;
	}
	return true;
}

void MultiplayerMan::StartDiscovery(uint16_t port) {
	Impl& impl = *m_Impl;
	if (impl.DiscoveryActive) {
		if (impl.DiscoveryTargetPort == port) {
			return;
		}
		impl.StopDiscoveryInternal();
	}
	NetSocket::InitializeSockets();
	if (!impl.DiscoverySocket.BindUdp(0, true, true)) {
		return;
	}
	impl.DiscoveryActive = true;
	impl.DiscoveryTargetPort = (port >= 1) ? port : NetProtocol::c_DefaultPort;
	impl.DiscoveredHosts.clear();
	impl.ClearIssuedDiscoveryNonces();
	impl.LastDiscoveryQueryUs = 0;
	impl.BrowserDiscoveryLockRequested = true;
	impl.UpdateMulticastLock();
}

void MultiplayerMan::StopDiscovery() {
	if (!m_Impl) {
		return;
	}
	m_Impl->StopDiscoveryInternal();
}

std::vector<DiscoveredHost> MultiplayerMan::GetDiscoveredHosts() const {
	if (!m_Impl) {
		return {};
	}
	return m_Impl->DiscoveredHosts;
}

void MultiplayerMan::ClearDiscoveredHosts() {
	if (!m_Impl) {
		return;
	}
	m_Impl->DiscoveredHosts.clear();
}

LobbySnapshot MultiplayerMan::GetLobbySnapshot() const {
	const Impl& impl = *m_Impl;
	LobbySnapshot snapshot;
	snapshot.State = impl.LobbyUiState;
	snapshot.IsHost = impl.Config.LobbyMode && impl.SessionMode == Mode::Host;
	snapshot.LocalSlot = impl.LocalSlot;
	snapshot.MaxPlayers = impl.LobbyStateMessage.MaxPlayers;
	snapshot.TotalSlots = impl.LobbyStateMessage.TotalSlots;
	snapshot.Revision = impl.LobbyStateMessage.Revision;
	snapshot.RejectedJoins = impl.RejectedJoins;
	snapshot.Started = impl.LobbyStateMessage.Started;
	snapshot.MatchRunning = impl.LobbyStateMessage.MatchRunning || impl.MatchRunning;
	snapshot.PasswordRequired = impl.LobbyStateMessage.PasswordRequired || !impl.LobbyPassword.empty();
	snapshot.ActivityType = impl.LobbyStateMessage.ActivityType;
	snapshot.ActivityName = impl.LobbyStateMessage.ActivityName;
	snapshot.ScenarioName = impl.LobbyStateMessage.ScenarioName;
	snapshot.Failure = impl.LobbyFailure;
	snapshot.ErrorDetail = !impl.LobbyErrorDetail.empty() ? impl.LobbyErrorDetail : impl.ErrorDetail;
	for (uint8_t slot = 0; slot < Players::MaxPlayerCount; ++slot) {
		LobbySlotInfo& out = snapshot.Slots[slot];
		out.Slot = slot;
		out.IsLocal = slot == impl.LocalSlot;
		out.IsHost = slot == 0;
	}
	for (const NetProtocol::LobbyRosterEntry& entry: impl.LobbyStateMessage.Roster) {
		if (entry.Slot >= Players::MaxPlayerCount) {
			continue;
		}
		LobbySlotInfo& out = snapshot.Slots[entry.Slot];
		out.Active = entry.Active;
		out.Human = entry.Human;
		out.Remote = entry.Remote;
		out.Ready = entry.Ready;
		out.Spectator = entry.Spectator;
		out.Team = entry.Team;
		out.ColorIndex = entry.ColorIndex;
		out.PlayerName = entry.PlayerName;
		out.IsLocal = entry.Slot == impl.LocalSlot;
		out.IsHost = entry.Slot == 0;
	}
	return snapshot;
}

bool MultiplayerMan::HostUpdateLobbySlot(uint8_t slot, uint8_t team, uint8_t colorIndex, bool ready, bool spectator, const std::string& playerName) {
	Impl& impl = *m_Impl;
	if (impl.SessionMode != Mode::Host || !impl.Config.LobbyMode || impl.HostConfigSent || impl.LobbyStateMessage.Started || team >= NetProtocol::c_MaxPlayers || colorIndex >= NetProtocol::c_MaxPlayers) {
		return false;
	}
	if (slot >= impl.LobbyStateMessage.TotalSlots) {
		return false;
	}
	std::string normalizedName;
	if (!NetProtocol::NormalizePlayerName(playerName, normalizedName) || normalizedName.empty()) {
		return false;
	}
	NetProtocol::LobbyRosterStateMessage updated = impl.LobbyStateMessage;
	NetProtocol::LobbyRosterEntry* entry = nullptr;
	for (NetProtocol::LobbyRosterEntry& candidate: updated.Roster) {
		if (candidate.Slot == slot) {
			entry = &candidate;
			break;
		}
	}
	if (!entry) {
		return false;
	}
	const NetProtocol::LobbyRosterEntry before = *entry;
	if (slot == 0) {
		if (spectator) {
			return false;
		}
		entry->Active = true;
		entry->Human = true;
		entry->Remote = false;
	} else if (entry->Human) {
		entry->Spectator = spectator;
	} else {
		entry->Spectator = false;
		entry->Ready = false;
	}
	const int resolvedColor = NetProtocol::ResolveLobbyColorIndex(impl.GetHumanColorMask(slot), static_cast<int>(colorIndex));
	if (resolvedColor < 0) {
		return false;
	}
	entry->ColorIndex = static_cast<uint8_t>(resolvedColor);
	if (entry->Human) {
		entry->Ready = ready;
	} else {
		entry->Ready = false;
	}
	entry->Team = team;
	entry->PlayerName = normalizedName;
	if (!NetProtocol::ValidateLobbyRoster(updated)) {
		return false;
	}
	if (entry->Active == before.Active && entry->Human == before.Human && entry->Remote == before.Remote && entry->Ready == before.Ready && entry->Spectator == before.Spectator && entry->Team == before.Team && entry->ColorIndex == before.ColorIndex && entry->PlayerName == before.PlayerName) {
		impl.LobbyFailure = LobbyFailureReason::None;
		impl.LobbyErrorDetail.clear();
		return true;
	}
	++updated.Revision;
	impl.LobbyStateMessage = std::move(updated);
	if (slot == 0) {
		impl.Config.PlayerName = normalizedName;
	}
	impl.LobbyFailure = LobbyFailureReason::None;
	impl.LobbyErrorDetail.clear();
	impl.BuildLobbyFlags();
	impl.BroadcastLobbyRoster();
	return true;
}

bool MultiplayerMan::HostSetLobbySlotIsAI(uint8_t slot, bool isAI) {
	Impl& impl = *m_Impl;
	if (impl.SessionMode != Mode::Host || !impl.Config.LobbyMode || impl.HostConfigSent || impl.LobbyStateMessage.Started || slot == 0 || slot >= impl.LobbyStateMessage.TotalSlots) {
		return false;
	}
	NetProtocol::LobbyRosterStateMessage updated = impl.LobbyStateMessage;
	NetProtocol::LobbyRosterEntry* entry = nullptr;
	for (NetProtocol::LobbyRosterEntry& candidate: updated.Roster) {
		if (candidate.Slot == slot) {
			entry = &candidate;
			break;
		}
	}
	if (!entry) {
		return false;
	}
	const NetProtocol::LobbyRosterEntry before = *entry;
	if (isAI) {
		if (entry->Human && entry->Remote) {
			return false; // Connected remote players cannot be converted to AI in Phase 6.
		}
		entry->Active = true;
		entry->Human = false;
		entry->Remote = false;
		entry->Ready = false;
		entry->Spectator = false;
		entry->Team = slot;
		entry->ColorIndex = slot % NetProtocol::c_MaxPlayers;
		std::string aiName;
		if (!NetProtocol::NormalizePlayerName("AI " + std::to_string(static_cast<int>(slot) + 1), aiName) || aiName.empty()) {
			aiName = "AI";
		}
		entry->PlayerName = aiName;
	} else {
		if (!entry->Human) {
			impl.LobbyFailure = LobbyFailureReason::Refused;
			impl.LobbyErrorDetail = "AI to human conversion is unsupported (Phase 6)";
			return false;
		}
		impl.LobbyFailure = LobbyFailureReason::None;
		impl.LobbyErrorDetail.clear();
		return true; // Already human; no state change.
	}
	if (!NetProtocol::ValidateLobbyRoster(updated)) {
		return false;
	}
	if (entry->Active == before.Active && entry->Human == before.Human && entry->Remote == before.Remote && entry->Ready == before.Ready && entry->Spectator == before.Spectator && entry->Team == before.Team && entry->ColorIndex == before.ColorIndex && entry->PlayerName == before.PlayerName) {
		impl.LobbyFailure = LobbyFailureReason::None;
		impl.LobbyErrorDetail.clear();
		return true;
	}
	++updated.Revision;
	impl.LobbyStateMessage = std::move(updated);
	impl.LobbyFailure = LobbyFailureReason::None;
	impl.LobbyErrorDetail.clear();
	impl.BuildLobbyFlags();
	impl.BroadcastLobbyRoster();
	return true;
}

bool MultiplayerMan::SetLobbyScenario(const std::string& activityType, const std::string& activityName, const std::string& scenarioName) {
	Impl& impl = *m_Impl;
	if (impl.SessionMode != Mode::Host || !impl.Config.LobbyMode || impl.HostConfigSent || impl.LobbyStateMessage.Started) {
		return false;
	}
	std::string normalizedType;
	std::string normalizedName;
	std::string normalizedScenario;
	if (!NetProtocol::NormalizeUtf8Text(activityType, NetProtocol::c_MaxActivityNameBytes, normalizedType) || normalizedType.empty()) {
		return false;
	}
	if (!NetProtocol::NormalizeUtf8Text(activityName, NetProtocol::c_MaxActivityNameBytes, normalizedName) || normalizedName.empty()) {
		return false;
	}
	if (!NetProtocol::NormalizeUtf8Text(scenarioName, NetProtocol::c_MaxScenarioNameBytes, normalizedScenario) || normalizedScenario.empty()) {
		return false;
	}
	impl.LobbyStateMessage.ActivityType = normalizedType;
	impl.LobbyStateMessage.ActivityName = normalizedName;
	impl.LobbyStateMessage.ScenarioName = normalizedScenario;
	impl.Config.ActivityType = normalizedType;
	impl.Config.ActivityName = normalizedName;
	impl.Config.ScenarioName = normalizedScenario;
	impl.LobbyFailure = LobbyFailureReason::None;
	impl.LobbyErrorDetail.clear();
	++impl.LobbyStateMessage.Revision;
	impl.BuildLobbyFlags();
	impl.BroadcastLobbyRoster();
	return true;
}

bool MultiplayerMan::StartMatchFromLobby() {
	Impl& impl = *m_Impl;
	if (impl.SessionMode != Mode::Host || !impl.Config.LobbyMode || impl.HostConfigSent || impl.LobbyStateMessage.Started) {
		return false;
	}
	for (const NetProtocol::LobbyRosterEntry& entry: impl.LobbyStateMessage.Roster) {
		if (entry.Human && entry.Remote && entry.Spectator) {
			impl.LobbyFailure = LobbyFailureReason::StartFailed;
			impl.LobbyErrorDetail = "spectators cannot join the match (Phase 10); clear spectator flag first";
			return false;
		}
	}
	impl.LobbyStartRequested = true;
	return true;
}

bool MultiplayerMan::RequestLobbyUpdate(bool ready, uint8_t team, uint8_t colorIndex, bool spectator, const std::string& playerName) {
	Impl& impl = *m_Impl;
	if (!impl.Config.LobbyMode || !impl.Started || team >= NetProtocol::c_MaxPlayers || colorIndex >= NetProtocol::c_MaxPlayers) {
		return false;
	}
	std::string normalizedName;
	if (!NetProtocol::NormalizePlayerName(playerName, normalizedName) || normalizedName.empty()) {
		return false;
	}
	const uint8_t allFlags = static_cast<uint8_t>(NetProtocol::c_LobbyUpdateReady | NetProtocol::c_LobbyUpdateTeam | NetProtocol::c_LobbyUpdateColor | NetProtocol::c_LobbyUpdateSpectator | NetProtocol::c_LobbyUpdateName);
	if (impl.SessionMode == Mode::Host) {
		if (impl.HostConfigSent || impl.LobbyStateMessage.Started || spectator) {
			return false;
		}
		NetProtocol::LobbyClientUpdateMessage update;
		update.RequestedFlags = allFlags;
		update.Ready = ready ? 1 : 0;
		update.Team = team;
		update.ColorIndex = colorIndex;
		update.Spectator = 0;
		update.PlayerName = normalizedName;
		NetProtocol::LobbyErrorReason error = NetProtocol::LobbyErrorReason::None;
		const uint32_t previousRevision = impl.LobbyStateMessage.Revision;
		if (!NetProtocol::ApplyLobbyClientUpdate(impl.LobbyStateMessage, 0, update, error, true)) {
			impl.LobbyFailure = LobbyFailureReason::Refused;
			impl.LobbyErrorDetail = NetProtocol::LobbyErrorReasonName(error);
			return false;
		}
		if (impl.LobbyStateMessage.Revision == previousRevision) {
			impl.LobbyFailure = LobbyFailureReason::None;
			impl.LobbyErrorDetail.clear();
			return true; // No-op update: do not bump revision or rebroadcast.
		}
		impl.Config.PlayerName = normalizedName;
		impl.LobbyFailure = LobbyFailureReason::None;
		impl.LobbyErrorDetail.clear();
		impl.BuildLobbyFlags();
		impl.BroadcastLobbyRoster();
		return true;
	}
	return impl.SendLobbyClientUpdate(allFlags, ready, team, colorIndex, spectator, normalizedName);
}

bool MultiplayerMan::SetLobbyReady(bool ready) {
	const LobbySnapshot snapshot = GetLobbySnapshot();
	if (!m_Impl->Config.LobbyMode || snapshot.LocalSlot >= Players::MaxPlayerCount) {
		return false;
	}
	const LobbySlotInfo& local = snapshot.Slots[snapshot.LocalSlot];
	return RequestLobbyUpdate(ready, local.Team, local.ColorIndex, local.Spectator, local.PlayerName);
}

bool MultiplayerMan::SendChat(uint8_t scope, const std::string& text) {
	Impl& impl = *m_Impl;
	if (!impl.Config.LobbyMode || !NetProtocol::IsValidChatScope(scope)) {
		return false;
	}
	std::string normalizedText;
	if (!NetProtocol::NormalizeChatText(text, normalizedText)) {
		return false;
	}
	const uint8_t localSlot = impl.LocalSlot < NetProtocol::c_MaxPlayers ? impl.LocalSlot : 0;
	if (!impl.ChatLimiters[localSlot].Consume(NowUs(), 1)) {
		return false;
	}
	if (impl.SessionMode == Mode::Host) {
		const NetProtocol::LobbyRosterEntry* entry = impl.FindLobbyEntry(localSlot);
		std::string senderName = entry ? entry->PlayerName : (impl.Config.PlayerName.empty() ? "Host" : impl.Config.PlayerName);
		impl.RelayChatMessage(scope, localSlot, senderName, normalizedText);
		return true;
	}
	if (impl.SessionMode != Mode::Client || !impl.ClientConnection || !impl.ClientConnection->IsEstablished()) {
		return false;
	}
	NetProtocol::ChatSendMessage message;
	message.Scope = scope;
	message.Text = normalizedText;
	std::vector<uint8_t> payload;
	if (!NetProtocol::EncodeChatSendPayload(message, payload)) {
		return false;
	}
	return impl.ClientConnection->SendControlMessage(static_cast<uint16_t>(NetProtocol::MessageType::ChatSend), payload);
}

const std::vector<NetChatEntry>& MultiplayerMan::GetChatLog() const {
	return m_Impl->ChatLog;
}

uint32_t MultiplayerMan::GetChatRevision() const {
	return m_Impl->ChatRevision;
}

const char* MultiplayerMan::LobbyFailureReasonText(LobbyFailureReason reason) {
	switch (reason) {
		case LobbyFailureReason::None:
			return "";
		case LobbyFailureReason::Timeout:
			return "Connection timed out";
		case LobbyFailureReason::VersionMismatch:
			return "Protocol version mismatch";
		case LobbyFailureReason::GameVersionMismatch:
			return "Game version mismatch";
		case LobbyFailureReason::ActivityMismatch:
			return "Activity mismatch";
		case LobbyFailureReason::ScenarioMismatch:
			return "Scenario mismatch";
		case LobbyFailureReason::ModMismatch:
			return "Mod mismatch";
		case LobbyFailureReason::Full:
			return "Lobby is full";
		case LobbyFailureReason::PasswordRequired:
			return "Password required (authentication arrives in Phase 9)";
		case LobbyFailureReason::AuthFailed:
			return "Authentication failed";
		case LobbyFailureReason::Refused:
			return "Connection refused by host";
		case LobbyFailureReason::ProtocolError:
			return "Protocol error";
		case LobbyFailureReason::ShuttingDown:
			return "Host is starting or shutting down";
		case LobbyFailureReason::HostLost:
			return "Host closed the lobby";
		case LobbyFailureReason::StartFailed:
			return "Match start failed";
		default:
			return "Connection failed";
	}
}

void MultiplayerMan::Destroy() {
	if (!m_Impl) {
		return;
	}
	m_Impl->HostDiscoveryLockRequested = false;
	m_Impl->StopDiscoveryInternal();
	m_Impl->UpdateMulticastLock();
	m_Impl->ZeroPassword();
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
